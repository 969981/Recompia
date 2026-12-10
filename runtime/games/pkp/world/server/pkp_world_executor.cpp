// SPDX-License-Identifier: GPL-3.0-or-later
// Server ActingScope Command Executor (pkp_world_executor.h).
#include "world/server/pkp_world_executor.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/server/pkp_world_acting.h"
#include "world/server/pkp_world_actions.h"
#include "world/server/pkp_world_followers.h"
#include "world/server/pkp_world_screens.h"
#include "world/server/pkp_world_talks.h"
#include "world/shared/pkp_world_bag.h"
#include "world/shared/pkp_world_cells.h"
#include "world/shared/pkp_world_drops.h"
#include "world/shared/pkp_world_placing.h"
#include "world/shared/pkp_world_players.h"
#include "world/shared/pkp_world_residents.h"

namespace nxrt::games::pkp::world::server::executor {
namespace {

namespace L = layout;
using proto::kTag;

constexpr float kCellUnits = 100.0f;
constexpr float kCellOriginXZ = 100000.0f;
constexpr float kDropRadius = 220.0f;
constexpr float kResidentRadius = 280.0f;
constexpr float kRayMaxDist = 450.0f;
constexpr float kRayStep = 25.0f;

struct InputReq {
    int slot = -1;
    proto::RawInput in;
};

struct SlotView {
    bool valid = false;
    float pos[3] = {};
    float heading = 0;
    bool has_ray = false;
    float ray_origin[3] = {};
    float ray_dir[3] = {};
    uint8_t bar_slot = 0;
    proto::Prompt last_prompt;
    int32_t adj_cell[3] = {};
    bool have_adj = false;
    uint32_t cabinet_idx = 0;
    uint8_t cabinet_type = 0;
};

struct State {
    uint64_t base = 0;
    SlotView slots[4];
    std::mutex mu;
    std::vector<InputReq> inputs;
    std::vector<PromptOut> prompts;
    std::vector<CueOut> cues;
};

State& st() {
    static State s;
    return s;
}

bool prompt_eq(const proto::Prompt& a, const proto::Prompt& b) {
    return a.target == b.target && a.button == b.button && a.target_id == b.target_id &&
           a.cell[0] == b.cell[0] && a.cell[1] == b.cell[1] && a.cell[2] == b.cell[2] && a.label == b.label;
}

void world_to_cell(const float p[3], int32_t out[3]) {
    out[0] = static_cast<int32_t>(std::floor((p[0] + kCellOriginXZ) / kCellUnits));
    out[1] = static_cast<int32_t>(std::floor(p[1] / kCellUnits));
    out[2] = static_cast<int32_t>(std::floor((p[2] + kCellOriginXZ) / kCellUnits));
}

bool find_cabinet_at(uint64_t base, const int32_t cell[3], uint32_t* out_idx, uint8_t* out_type) {
    const uint64_t root = guest::deref(base + L::kSaveRoot);
    if (!root) return false;
    const uint64_t tbl = root + L::kCabinetRecords;
    for (uint32_t i = 0; i < L::kCabinetRecordCount; ++i) {
        const uint64_t rec = tbl + uint64_t{i} * L::kCabinetRecordSize;
        const uint8_t flags = guest::rd<uint8_t>(rec + 0xe);
        if (flags == 0) continue;
        const int16_t cx = static_cast<int16_t>(guest::rd<uint16_t>(rec + 0x8));
        const int16_t cy = static_cast<int16_t>(guest::rd<uint16_t>(rec + 0xa));
        const int16_t cz = static_cast<int16_t>(guest::rd<uint16_t>(rec + 0xc));
        if (cx == cell[0] && cy == cell[1] && cz == cell[2]) {
            *out_idx = i;
            *out_type = guest::rd<uint8_t>(rec + 0xf);
            return true;
        }
    }
    return false;
}

// Resolves a player's 20 Hz pose/ray into an authoritative server Prompt (zero client target-picking logic).
proto::Prompt resolve_target(uint64_t base, SlotView& sv) {
    proto::Prompt pr;
    sv.have_adj = false;
    if (!sv.valid) return pr;

    // 1. Nearest ground drop within pickup radius
    float best_d2 = kDropRadius * kDropRadius;
    int best_net = -1;
    for (const drops::Ground& g : drops::list(base)) {
        const float dx = g.pos[0] - sv.pos[0], dy = g.pos[1] - sv.pos[1], dz = g.pos[2] - sv.pos[2];
        const float d2 = dx * dx + dy * dy + dz * dz;
        if (d2 < best_d2) {
            best_d2 = d2;
            best_net = g.net;
        }
    }
    if (best_net >= 0) {
        pr.target = proto::PromptTarget::Drop;
        pr.button = static_cast<uint8_t>(proto::RawButton::Interact);
        pr.target_id = static_cast<uint16_t>(best_net);
        pr.label = "A: Pick up";
        return pr;
    }

    // 2. Nearest alive kind-2 resident within talk radius
    const uint64_t pm = guest::deref(base + L::kPlayerManager);
    if (pm && guest::ok(pm + L::kManagerKind2 + L::kManagerKind2Count * 8, 8)) {
        float best_r2 = kResidentRadius * kResidentRadius;
        uint32_t best_chara = L::kCharaCount;
        for (unsigned i = 0; i < L::kManagerKind2Count; ++i) {
            const uint64_t actor = guest::rd<uint64_t>(pm + L::kManagerKind2 + uint64_t{i} * 8);
            if (!actor) continue;
            const uint32_t chara = residents::chara_of(base, actor);
            if (chara >= L::kCharaCount) continue;
            float rp[4] = {};
            players::position(actor, rp);
            const float dx = rp[0] - sv.pos[0], dy = rp[1] - sv.pos[1], dz = rp[2] - sv.pos[2];
            const float d2 = dx * dx + dy * dy + dz * dz;
            if (d2 < best_r2) {
                best_r2 = d2;
                best_chara = chara;
            }
        }
        if (best_chara < L::kCharaCount) {
            pr.target = proto::PromptTarget::Resident;
            pr.button = static_cast<uint8_t>(proto::RawButton::Interact);
            pr.target_id = static_cast<uint16_t>(best_chara);
            pr.label = "A: Talk";
            return pr;
        }
    }

    // 3. Ray DDA over cells & placed parts
    float orig[3] = {sv.pos[0], sv.pos[1] + 90.0f, sv.pos[2]};
    float dir[3] = {std::sin(sv.heading), -0.25f, std::cos(sv.heading)};
    if (sv.has_ray) {
        const float len = std::sqrt(sv.ray_dir[0] * sv.ray_dir[0] + sv.ray_dir[1] * sv.ray_dir[1] + sv.ray_dir[2] * sv.ray_dir[2]);
        if (len > 0.01f) {
            orig[0] = sv.ray_origin[0];
            orig[1] = sv.ray_origin[1];
            orig[2] = sv.ray_origin[2];
            dir[0] = sv.ray_dir[0] / len;
            dir[1] = sv.ray_dir[1] / len;
            dir[2] = sv.ray_dir[2] / len;
        }
    }
    const uint64_t w = cells::world(base);
    if (!w) return pr;

    int32_t prev_cell[3] = {};
    bool have_prev = false;
    for (float dist = 50.0f; dist <= kRayMaxDist; dist += kRayStep) {
        const float pt[3] = {orig[0] + dir[0] * dist, orig[1] + dir[1] * dist, orig[2] + dir[2] * dist};
        int32_t cell[3] = {};
        world_to_cell(pt, cell);
        if (have_prev && cell[0] == prev_cell[0] && cell[1] == prev_cell[1] && cell[2] == prev_cell[2]) continue;

        uint32_t cidx = 0;
        uint8_t ctype = 0;
        if (find_cabinet_at(base, cell, &cidx, &ctype)) {
            sv.cabinet_idx = cidx;
            sv.cabinet_type = ctype;
            pr.target = proto::PromptTarget::Container;
            pr.button = static_cast<uint8_t>(proto::RawButton::Interact);
            pr.target_id = static_cast<uint16_t>(cidx);
            std::memcpy(pr.cell, cell, sizeof pr.cell);
            pr.label = "A: Open Container";
            return pr;
        }

        const uint64_t prec = placing::part_at(base, cell[0], cell[1], cell[2], false);
        if (prec) {
            const uint16_t pid = guest::rd<uint16_t>(prec + 2);
            pr.target = proto::PromptTarget::Part;
            pr.button = static_cast<uint8_t>(proto::RawButton::Interact);
            pr.target_id = pid;
            std::memcpy(pr.cell, cell, sizeof pr.cell);
            if (have_prev) {
                std::memcpy(sv.adj_cell, prev_cell, sizeof sv.adj_cell);
                sv.have_adj = true;
            }
            pr.label = "A: Pick up / Break";
            return pr;
        }

        uint16_t blk = 0;
        uint8_t b2 = 0;
        if (cells::read(w, cell[0], cell[1], cell[2], &blk, &b2) && (blk & 0x7ff) != 0) {
            pr.target = proto::PromptTarget::Block;
            pr.button = static_cast<uint8_t>(proto::RawButton::Primary);
            pr.target_id = static_cast<uint16_t>(blk & 0x7ff);
            std::memcpy(pr.cell, cell, sizeof pr.cell);
            if (have_prev) {
                std::memcpy(sv.adj_cell, prev_cell, sizeof sv.adj_cell);
                sv.have_adj = true;
            }
            pr.label = "ZR: Break / Place";
            return pr;
        }
        std::memcpy(prev_cell, cell, sizeof prev_cell);
        have_prev = true;
    }
    return pr;
}

void emit_cue(int slot, proto::Cue c) {
    std::lock_guard<std::mutex> lk(st().mu);
    st().cues.push_back({slot, std::move(c)});
}

void run_input(::Ctx* c, uint64_t base, const InputReq& req) {
    if (req.slot < 0 || req.slot >= 4) return;
    SlotView& sv = st().slots[req.slot];
    if (req.in.button == proto::RawButton::HotbarSlot) {
        sv.bar_slot = static_cast<uint8_t>(req.in.arg % 10);
        return;
    }
    if (req.in.button == proto::RawButton::OpenBag) {
        screens::open(req.slot, proto::ScreenKind::Bag);
        return;
    }
    if (req.in.button == proto::RawButton::OpenCraft) {
        screens::open(req.slot, proto::ScreenKind::Craft);
        return;
    }
    if (req.in.button == proto::RawButton::OpenShop) {
        screens::open(req.slot, proto::ScreenKind::Shop);
        return;
    }
    if (req.in.button == proto::RawButton::OpenClaims) {
        screens::open(req.slot, proto::ScreenKind::Challenges);
        return;
    }

    sv.bar_slot = req.in.bar_slot < 10 ? req.in.bar_slot : sv.bar_slot;
    const proto::Prompt target = resolve_target(base, sv);

    if (req.in.button == proto::RawButton::DPadUp) {
        if (target.target == proto::PromptTarget::Resident) {
            followers::call(req.slot, target.target_id, 0);
            NXLOG_I(kTag, "executor: slot %d DPadUp -> follow_call resident %u", req.slot, target.target_id);
        }
        return;
    }

    if (req.in.button == proto::RawButton::Interact && target.target == proto::PromptTarget::Container) {
        screens::open(req.slot, proto::ScreenKind::Container, 0, sv.cabinet_type, sv.cabinet_idx);
        return;
    }

    if (req.in.button == proto::RawButton::Interact && target.target == proto::PromptTarget::Resident) {
        proto::Intent talk_in;
        talk_in.type = proto::IntentType::Talk;
        talk_in.seq = req.in.seq;
        talk_in.chara = target.target_id;
        talks::push(req.slot, talk_in);
        NXLOG_I(kTag, "executor: slot %d Interact -> talk resident %u", req.slot, target.target_id);
        return;
    }

    bag::Contents b;
    if (!actions::bag_of(static_cast<unsigned>(req.slot), &b)) return;
    acting::Scope sc;
    std::string why;
    if (!acting::enter(base, req.slot, b, &sc, &why)) return;

    bool bag_changed = false;

    if (req.in.button == proto::RawButton::DPadDown) {
        const uint64_t root = guest::deref(base + L::kSaveRoot);
        if (root) {
            const uint8_t prev = guest::rd<uint8_t>(root + L::kSelectedSlot);
            guest::wr<uint8_t>(root + L::kSelectedSlot, sv.bar_slot);
            guest::call(c, base + L::kBagDrop, sc.body, 1);
            guest::wr<uint8_t>(root + L::kSelectedSlot, prev);
            bag::read(base, &b);
            bag_changed = true;
        }
    } else if (req.in.button == proto::RawButton::Interact && target.target == proto::PromptTarget::Drop) {
        const uint64_t entry = drops::entry_of(base, target.target_id);
        const uint64_t mgr = drops::manager(base);
        if (entry && mgr) {
            guest::call(c, base + L::kDropPickup, mgr, sc.body, entry, 1);
            bag::read(base, &b);
            bag_changed = true;
        }
    } else if ((req.in.button == proto::RawButton::Interact || req.in.button == proto::RawButton::Primary) &&
               target.target == proto::PromptTarget::Part) {
        const uint64_t prec = placing::part_at(base, target.cell[0], target.cell[1], target.cell[2], false);
        if (prec) {
            guest::call(c, base + L::kPartPickUp, prec, 0);
            bag::read(base, &b);
            bag_changed = true;
            proto::Cue cue;
            cue.kind = proto::CueKind::Effect;
            cue.id = 1;
            cue.at[0] = target.cell[0] * kCellUnits - kCellOriginXZ;
            cue.at[1] = target.cell[1] * kCellUnits;
            cue.at[2] = target.cell[2] * kCellUnits - kCellOriginXZ;
            emit_cue(-1, cue);
        }
    } else if (req.in.button == proto::RawButton::Primary && target.target == proto::PromptTarget::Block) {
        const uint64_t w = cells::world(base);
        if (w) {
            uint8_t desc[0x16] = {};
            const uint64_t sp = c->x[31] - 0x40;
            std::memcpy(reinterpret_cast<void*>(sp), desc, sizeof desc);
            guest::call(c, base + L::kCellWriter, w,
                        static_cast<uint64_t>(target.cell[0]) | (static_cast<uint64_t>(target.cell[1]) << 16) | (static_cast<uint64_t>(target.cell[2]) << 32),
                        0, 0, 1, sp);
            proto::Cue cue;
            cue.kind = proto::CueKind::Effect;
            cue.id = 2;
            cue.at[0] = target.cell[0] * kCellUnits - kCellOriginXZ;
            cue.at[1] = target.cell[1] * kCellUnits;
            cue.at[2] = target.cell[2] * kCellUnits - kCellOriginXZ;
            emit_cue(-1, cue);
        }
    } else if (req.in.button == proto::RawButton::Secondary && sv.have_adj && sv.bar_slot < b.slots.size()) {
        const proto::BagSlot& held = b.slots[sv.bar_slot];
        if (held.item != 0 && held.count > 0) {
            const placing::ItemPlaces pl = placing::item_places(c, base, held.item);
            if (pl.kind == L::kItemKindBlock && pl.block != 0) {
                const uint64_t w = cells::world(base);
                if (w) {
                    uint8_t desc[0x16] = {};
                    const uint64_t sp = c->x[31] - 0x40;
                    std::memcpy(reinterpret_cast<void*>(sp), desc, sizeof desc);
                    guest::call(c, base + L::kCellWriter, w,
                                static_cast<uint64_t>(sv.adj_cell[0]) | (static_cast<uint64_t>(sv.adj_cell[1]) << 16) | (static_cast<uint64_t>(sv.adj_cell[2]) << 32),
                                pl.block, 0, 1, sp);
                    if (--b.slots[sv.bar_slot].count == 0) b.slots[sv.bar_slot].item = 0;
                    bag::write(base, b);
                    bag_changed = true;
                }
            }
        }
    }

    acting::leave(base, sc, &b);
    if (bag_changed) actions::commit_bag(static_cast<unsigned>(req.slot), b, "executor action");
}

}  // namespace

void start(uint64_t base) {
    State& s = st();
    s.base = base;
    for (SlotView& sv : s.slots) sv = {};
    std::lock_guard<std::mutex> lk(s.mu);
    s.inputs.clear();
    s.prompts.clear();
    s.cues.clear();
    NXLOG_I(kTag, "executor: ActingScope command executor up (ray Prompt + RawInput dispatch)");
}

void stop() {
    State& s = st();
    s.base = 0;
    for (SlotView& sv : s.slots) sv = {};
    std::lock_guard<std::mutex> lk(s.mu);
    s.inputs.clear();
    s.prompts.clear();
    s.cues.clear();
}

void on_leave(int slot) {
    if (slot >= 0 && slot < 4) st().slots[slot] = {};
}

void on_position(int slot, const proto::Position& p) {
    if (slot < 0 || slot >= 4) return;
    std::lock_guard<std::mutex> lk(st().mu);
    SlotView& sv = st().slots[slot];
    sv.valid = true;
    std::memcpy(sv.pos, p.pos, sizeof sv.pos);
    sv.heading = p.heading;
    sv.has_ray = (p.flags & proto::kPosHasRay) != 0;
    if (sv.has_ray) {
        std::memcpy(sv.ray_origin, p.cam_pos, sizeof sv.ray_origin);
        std::memcpy(sv.ray_dir, p.cam_dir, sizeof sv.ray_dir);
    }
}

void on_raw_input(int slot, proto::RawInput in) {
    if (slot < 0 || slot >= 4) return;
    std::lock_guard<std::mutex> lk(st().mu);
    st().inputs.push_back({slot, std::move(in)});
}

void game_frame(::Ctx* c, bool stage_up) {
    State& s = st();
    if (!s.base || !stage_up) return;
    std::vector<InputReq> inputs;
    {
        std::lock_guard<std::mutex> lk(s.mu);
        inputs.swap(s.inputs);
    }
    for (const InputReq& req : inputs) run_input(c, s.base, req);

    // Push authoritative Prompts on change (one RTT, zero client eligibility logic).
    for (int i = 0; i < 4; ++i) {
        SlotView& sv = s.slots[i];
        if (!sv.valid) continue;
        proto::Prompt p = resolve_target(s.base, sv);
        if (!prompt_eq(p, sv.last_prompt)) {
            sv.last_prompt = p;
            std::lock_guard<std::mutex> lk(s.mu);
            s.prompts.push_back({i, std::move(p)});
        }
    }
}

std::vector<PromptOut> take_prompts() {
    std::lock_guard<std::mutex> lk(st().mu);
    std::vector<PromptOut> out;
    out.swap(st().prompts);
    return out;
}

std::vector<CueOut> take_cues() {
    std::lock_guard<std::mutex> lk(st().mu);
    std::vector<CueOut> out;
    out.swap(st().cues);
    return out;
}

}  // namespace nxrt::games::pkp::world::server::executor
