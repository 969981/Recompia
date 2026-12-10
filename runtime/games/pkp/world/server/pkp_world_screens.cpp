// SPDX-License-Identifier: GPL-3.0-or-later
// Server-authoritative terminal_ui screen manager (pkp_world_screens.h).
#include "world/server/pkp_world_screens.h"

#include <algorithm>
#include <cstdio>
#include <mutex>
#include <vector>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/server/pkp_world_acting.h"
#include "world/server/pkp_world_actions.h"
#include "world/server/pkp_world_player_data.h"
#include "world/server/pkp_world_records.h"
#include "world/shared/pkp_world_bag.h"
#include "world/shared/pkp_world_container.h"

namespace nxrt::games::pkp::world::server::screens {
namespace {

namespace L = layout;
using proto::kTag;

struct OpenReq {
    int slot = -1;
    proto::ScreenKind kind = proto::ScreenKind::Bag;
    uint32_t a0 = 0, a1 = 0, a2 = 0;
};
struct ActionReq {
    int slot = -1;
    proto::ScreenAction action;
};

struct Window {
    bool open = false;
    uint32_t window_id = 0;
    uint32_t rev = 0;
    proto::ScreenKind kind = proto::ScreenKind::Bag;
    uint32_t a0 = 0, a1 = 0, a2 = 0;   // container: (kind, type, id)
};

struct State {
    uint64_t base = 0;
    uint32_t next_id = 1;
    Window wins[4];
    std::mutex mu;
    bool leave_in[4] = {};
    std::vector<OpenReq> opens;
    std::vector<ActionReq> actions;
    std::vector<Outgoing> out;
};

State& st() {
    static State s;
    return s;
}

void push_out(Outgoing o) {
    std::lock_guard<std::mutex> lk(st().mu);
    st().out.push_back(std::move(o));
}

proto::ScreenState build_state(::Ctx* c, uint64_t base, int slot, const Window& w) {
    proto::ScreenState s;
    s.window_id = w.window_id;
    s.rev = w.rev;
    s.kind = w.kind;
    s.title = proto::screen_kind_name(w.kind);

    bag::Contents b;
    if (actions::bag_of(static_cast<unsigned>(slot), &b)) {
        s.money = b.money;
        for (size_t i = 0; i < b.slots.size() && i < proto::kBagSlots; ++i) {
            if (b.slots[i].item == 0 || b.slots[i].count == 0) continue;
            proto::ScreenEntry e;
            e.index = static_cast<uint16_t>(i);
            e.item_id = b.slots[i].item;
            e.count = static_cast<uint16_t>(b.slots[i].count);
            char lbl[48];
            std::snprintf(lbl, sizeof lbl, "Item 0x%x x%u", e.item_id, e.count);
            e.label = lbl;
            s.primary.push_back(std::move(e));
        }
    }

    if (w.kind == proto::ScreenKind::Container || w.kind == proto::ScreenKind::Storage) {
        container::Slice sl;
        if (container::slice(c, base, w.a0, w.a1, w.a2, &sl)) {
            const std::vector<proto::BagSlot> cslots = container::read(sl);
            char title[64];
            std::snprintf(title, sizeof title, "%s #%u", proto::screen_kind_name(w.kind), w.a2);
            s.title = title;
            for (size_t i = 0; i < cslots.size(); ++i) {
                if (cslots[i].item == 0 || cslots[i].count == 0) continue;
                proto::ScreenEntry e;
                e.index = static_cast<uint16_t>(i);
                e.item_id = cslots[i].item;
                e.count = static_cast<uint16_t>(cslots[i].count);
                char lbl[48];
                std::snprintf(lbl, sizeof lbl, "Box 0x%x x%u", e.item_id, e.count);
                e.label = lbl;
                s.secondary.push_back(std::move(e));
            }
        }
    } else if (w.kind == proto::ScreenKind::Challenges) {
        const uint64_t root = guest::deref(base + L::kSaveRoot);
        if (root) {
            for (uint32_t id = 1; id <= L::kChallengeMax && s.secondary.size() < 64; ++id) {
                const uint8_t cs = guest::rd<uint8_t>(root + L::kSaveChallenges + uint64_t{id} * L::kChallengeSize);
                if (cs < L::kChallengeDone) continue;
                proto::ScreenEntry e;
                e.index = static_cast<uint16_t>(id);
                e.extra = cs;
                char lbl[48];
                std::snprintf(lbl, sizeof lbl, "Challenge #%u (%s)", id, cs == L::kChallengeClaimed ? "claimed" : "ready");
                e.label = lbl;
                s.secondary.push_back(std::move(e));
            }
        }
    }
    return s;
}

void send_screen(::Ctx* c, uint64_t base, int slot, proto::Kind kind) {
    State& s = st();
    if (slot < 0 || slot >= 4 || !s.wins[slot].open) return;
    Outgoing o;
    o.slot = slot;
    o.kind = kind;
    o.state = build_state(c, base, slot, s.wins[slot]);
    push_out(std::move(o));
}

void refresh_container_viewers(::Ctx* c, uint64_t base, uint32_t ckind, uint32_t ctype, uint32_t cid) {
    State& s = st();
    for (int i = 0; i < 4; ++i) {
        Window& w = s.wins[i];
        if (!w.open) continue;
        if ((w.kind == proto::ScreenKind::Container || w.kind == proto::ScreenKind::Storage) &&
            w.a0 == ckind && w.a1 == ctype && w.a2 == cid) {
            ++w.rev;
            send_screen(c, base, i, proto::Kind::ScreenUpdate);
        }
    }
}

void run_open(::Ctx* c, uint64_t base, const OpenReq& req) {
    if (req.slot < 0 || req.slot >= 4) return;
    State& s = st();
    Window& w = s.wins[req.slot];
    w.open = true;
    w.window_id = s.next_id++;
    w.rev = 1;
    w.kind = req.kind;
    w.a0 = req.a0;
    w.a1 = req.a1;
    w.a2 = req.a2;
    NXLOG_I(kTag, "screens: opened %s (window %u rev %u) for slot %d", proto::screen_kind_name(w.kind), w.window_id, w.rev, req.slot);
    send_screen(c, base, req.slot, proto::Kind::ScreenOpen);
}

void run_action(::Ctx* c, uint64_t base, const ActionReq& req) {
    if (req.slot < 0 || req.slot >= 4) return;
    State& s = st();
    Window& w = s.wins[req.slot];
    if (req.action.op == proto::ScreenOp::Close) {
        if (w.open && w.window_id == req.action.window_id) w.open = false;
        Outgoing o;
        o.slot = req.slot;
        o.kind = proto::Kind::ScreenClose;
        o.close.window_id = req.action.window_id;
        o.close.reason = "closed";
        push_out(std::move(o));
        return;
    }
    if (!w.open || w.window_id != req.action.window_id) return;

    // Optimistic concurrency: stale rev -> ignore op and resend latest rev.
    if (req.action.rev != w.rev) {
        NXLOG_I(kTag, "screens: slot %d stale rev %u (current %u) on window %u: resending latest",
                req.slot, req.action.rev, w.rev, w.window_id);
        send_screen(c, base, req.slot, proto::Kind::ScreenUpdate);
        return;
    }

    bag::Contents b;
    if (!actions::bag_of(static_cast<unsigned>(req.slot), &b)) return;
    acting::Scope sc;
    std::string why;
    if (!acting::enter(base, req.slot, b, &sc, &why)) {
        NXLOG_W(kTag, "screens: slot %d acting scope failed (%s)", req.slot, why.c_str());
        return;
    }

    bool bag_changed = false;
    bool container_changed = false;

    switch (req.action.op) {
        case proto::ScreenOp::Swap: {
            if (req.action.slot_a < b.slots.size() && req.action.slot_b < b.slots.size()) {
                std::swap(b.slots[req.action.slot_a], b.slots[req.action.slot_b]);
                bag::write(base, b);
                bag_changed = true;
            }
            break;
        }
        case proto::ScreenOp::MoveToSecondary:
        case proto::ScreenOp::MoveToPrimary: {
            container::Slice sl;
            if ((w.kind == proto::ScreenKind::Container || w.kind == proto::ScreenKind::Storage) &&
                container::slice(c, base, w.a0, w.a1, w.a2, &sl)) {
                std::vector<proto::BagSlot> cslots = container::read(sl);
                auto find_empty = [](const std::vector<proto::BagSlot>& v) -> int {
                    for (size_t i = 0; i < v.size(); ++i)
                        if (v[i].item == 0 || v[i].count == 0) return static_cast<int>(i);
                    return -1;
                };
                if (req.action.op == proto::ScreenOp::MoveToSecondary && req.action.slot_a < b.slots.size()) {
                    const int dst = req.action.slot_b > 0 && req.action.slot_b < cslots.size()
                                        ? static_cast<int>(req.action.slot_b)
                                        : find_empty(cslots);
                    if (dst >= 0) {
                        std::swap(b.slots[req.action.slot_a], cslots[static_cast<size_t>(dst)]);
                        bag::write(base, b);
                        container::write(sl, cslots);
                        bag_changed = true;
                        container_changed = true;
                    }
                } else if (req.action.op == proto::ScreenOp::MoveToPrimary && req.action.slot_a < cslots.size()) {
                    const int dst = req.action.slot_b > 0 && req.action.slot_b < b.slots.size()
                                        ? static_cast<int>(req.action.slot_b)
                                        : find_empty(b.slots);
                    if (dst >= 0) {
                        std::swap(cslots[req.action.slot_a], b.slots[static_cast<size_t>(dst)]);
                        bag::write(base, b);
                        container::write(sl, cslots);
                        bag_changed = true;
                        container_changed = true;
                    }
                }
            }
            break;
        }
        case proto::ScreenOp::Drop: {
            if (req.action.slot_a < b.slots.size() && b.slots[req.action.slot_a].item != 0 && b.slots[req.action.slot_a].count > 0) {
                const uint8_t cnt = static_cast<uint8_t>(req.action.count ? req.action.count : 1);
                actions::drop_held(c, static_cast<unsigned>(req.slot), static_cast<uint8_t>(req.action.slot_a), cnt);
            }
            break;
        }
        case proto::ScreenOp::Buy: {
            if (w.kind == proto::ScreenKind::Shop) {
                proto::Intent in;
                in.type = proto::IntentType::Buy;
                in.menu[0] = 0;
                in.menu[1] = req.action.slot_a;
                in.menu[2] = req.action.count ? req.action.count : 1;
                in.menu[3] = 0;
                actions::push(static_cast<unsigned>(req.slot), in);
            }
            break;
        }
        case proto::ScreenOp::Claim: {
            if (w.kind == proto::ScreenKind::Challenges && req.action.slot_a >= 1 && req.action.slot_a <= L::kChallengeMax) {
                proto::Intent in;
                in.type = proto::IntentType::Claim;
                in.menu[0] = req.action.slot_a;
                actions::push(static_cast<unsigned>(req.slot), in);
            }
            break;
        }
        default: break;
    }

    acting::leave(base, sc, &b);
    if (bag_changed) actions::commit_bag(static_cast<unsigned>(req.slot), b, "screen action");

    if (container_changed) {
        refresh_container_viewers(c, base, w.a0, w.a1, w.a2);
    } else {
        ++w.rev;
        send_screen(c, base, req.slot, proto::Kind::ScreenUpdate);
    }
}

}  // namespace

void start(uint64_t base) {
    State& s = st();
    s.base = base;
    for (Window& w : s.wins) w = {};
    std::lock_guard<std::mutex> lk(s.mu);
    s.opens.clear();
    s.actions.clear();
    s.out.clear();
    NXLOG_I(kTag, "screens: authoritative terminal_ui screen manager up (window_id + rev)");
}

void stop() {
    State& s = st();
    s.base = 0;
    for (Window& w : s.wins) w = {};
    std::lock_guard<std::mutex> lk(s.mu);
    s.opens.clear();
    s.actions.clear();
    s.out.clear();
}

void on_leave(int slot) {
    if (slot < 0 || slot >= 4) return;
    std::lock_guard<std::mutex> lk(st().mu);
    st().leave_in[slot] = true;
}

void open(int slot, proto::ScreenKind kind, uint32_t arg0, uint32_t arg1, uint32_t arg2) {
    if (kind == proto::ScreenKind::Bag || kind == proto::ScreenKind::Shop || kind == proto::ScreenKind::Challenges ||
        kind == proto::ScreenKind::Container || kind == proto::ScreenKind::Storage ||
        kind == proto::ScreenKind::Craft || kind == proto::ScreenKind::StampRally)
        return;
    std::lock_guard<std::mutex> lk(st().mu);
    st().opens.push_back({slot, kind, arg0, arg1, arg2});
}

void on_action(int slot, proto::ScreenAction action) {
    std::lock_guard<std::mutex> lk(st().mu);
    st().actions.push_back({slot, std::move(action)});
}

void game_frame(::Ctx* c, bool stage_up) {
    State& s = st();
    if (!s.base || !stage_up) return;
    std::vector<OpenReq> opens;
    std::vector<ActionReq> actions;
    bool leaves[4];
    {
        std::lock_guard<std::mutex> lk(s.mu);
        opens.swap(s.opens);
        actions.swap(s.actions);
        for (int i = 0; i < 4; ++i) {
            leaves[i] = s.leave_in[i];
            s.leave_in[i] = false;
        }
    }
    for (int i = 0; i < 4; ++i)
        if (leaves[i]) s.wins[i] = {};
    for (const OpenReq& o : opens) run_open(c, s.base, o);
    for (const ActionReq& a : actions) run_action(c, s.base, a);
}

std::vector<Outgoing> take_outgoing() {
    std::lock_guard<std::mutex> lk(st().mu);
    std::vector<Outgoing> out;
    out.swap(st().out);
    return out;
}

}  // namespace nxrt::games::pkp::world::server::screens
