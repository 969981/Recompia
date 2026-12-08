// SPDX-License-Identifier: GPL-3.0-or-later
// World server bot client (modding-docs world-server/P3-NOTES.md): a small headless program, no game and no GPU, that speaks the world
// protocol (world/proto) as a player would. It joins with its own UUID, name and look, takes the snapshot and the streams (counted and
// thrown away; other players' positions are kept for the log), and sends its own position kHz times a second along a scripted path
// near its start (a circle or a back-and-forth line at walking speed). It answers the server's Place like a client: its path continues
// from the place its record holds. Commands (one per line, from a file it follows, like the server rig's console): join, leave (a clean
// quit), drop (the connection ends without the player's goodbye: the server holds the slot), rejoin (leave + join), still, walk, quit.
// P4 intents (sent to the server, which acts them out; the bot applies nothing itself): break x y z [k=v ...] and breakrel dx dy dz
// [k=v ...] (relative to the bot's own cell; k = w0 x4 w5 w6 w7 s0..s6, the break leaf's other arguments, hex or decimal), place x y z
// block [item] and placerel dx dy dz block [item] (item 0 or none: the first stack of the bot's bag record), pickup [net] (none: the
// nearest ground item), drop bar count (a bar slot of the bag). P4b: placepart x y z part dir and placepartrel dx dy dz part dir (the
// game's default descriptor; a trailing `rm`: the part at the anchor cell is removed first, as the placement removes a replaceable
// part, P4c), pickuppart x y z part and pickuppartrel dx dy dz part (the part anchored there). P5a: talk chara (a talk intent for that
// resident); the server's Presents are logged and answered after `answerdelay s` (default 1): a message with an advance, a choice list
// with the next index of `choose i [i ...]` (none left: 0); `answers off` stops answering (the server's deadlines answer), `answers on`.
// For person-run and scripted tests only (the person-run test kit, PLAN 11 P8); in no release.
//
//   pkp_world_bot --server 127.0.0.1:47620 --name Bot1 --builds <server log> [--uuid <32 hex>] [--look <24 hex>] [--center x,y,z]
//                 [--path circle|line] [--radius 200] [--speed 300] [--cmds <file>] [--log <file>] [--no-join]
//
// The builds (runtime, main, sites) must be the server's exactly (PLAN 3.1); --builds reads them from the server's log line
// "server: build runtime R, main M, sites S", or --runtime / --main / --sites give them.
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "nxrt/log.h"
#include "nxrt/world_link.h"
#include "world/proto/pkp_world_proto.h"

namespace wl = nxrt::world_link;
namespace proto = nxrt::games::pkp::world::proto;

namespace {

constexpr const char* kTag = "bot";
constexpr double kHz = 20.0;
// Looks seen in the rig's save (m_CharacterCreate records): one is picked by the name when --look is not given.
constexpr const char* kLooks[] = {"01081c141e1e003e15000000", "010800140606052d15000000", "00051203040a0b1e0d000000", "01091a01021e012d16000000"};

double now_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

uint64_t fnv(const std::string& s) {
    uint64_t h = 1469598103934665603ull;
    for (unsigned char c : s) h = (h ^ c) * 1099511628211ull;
    return h;
}

std::vector<uint8_t> unhex(const std::string& s) {
    std::vector<uint8_t> b;
    for (size_t i = 0; i + 1 < s.size(); i += 2) b.push_back(static_cast<uint8_t>(std::strtoul(s.substr(i, 2).c_str(), nullptr, 16)));
    return b;
}

struct Args {
    std::string server = "127.0.0.1:47620", name = "Bot", uuid, look, builds, runtime, main, sites, path = "circle", cmds, log = "bot.log";
    float center[3] = {-1850.f, 3800.f, 8250.f};
    float radius = 200.f, speed = 300.f;
    bool join = true;
};

bool read_builds(const std::string& log, Args* a) {
    std::ifstream f(log);
    std::string line;
    const std::string key = "server: build runtime ";
    while (std::getline(f, line)) {
        const size_t at = line.find(key);
        if (at == std::string::npos) continue;
        char r[160] = {}, m[160] = {}, s[64] = {};
        if (std::sscanf(line.c_str() + at + key.size(), "%159[^,], main %159[^,], sites %63s", r, m, s) == 3) {
            a->runtime = r;
            a->main = m;
            a->sites = s;
        }
    }
    return !a->runtime.empty();
}

class Bot {
public:
    explicit Bot(const Args& a) : a_(a) {}

    void join() {
        if (link_) return;
        proto::Hello h;
        h.runtime_build = a_.runtime;
        h.main_build = a_.main;
        h.sites = a_.sites;
        h.uuid = a_.uuid;
        h.name = a_.name;
        h.look = unhex(a_.look);
        wl::Options o;
        o.log_tag = "wlink";
        o.port = 47620;
        o.max_queued_bytes = size_t{1} << 20;   // a bot sends only positions
        std::string err;
        link_ = wl::Endpoint::connect(a_.server, proto::encode(h), o, &err);
        if (!link_) {
            NXLOG_E(kTag, "%s: cannot connect to %s: %s", a_.name.c_str(), a_.server.c_str(), err.c_str());
            return;
        }
        const auto c = link_->conns();
        conn_ = c.empty() ? 0 : c.front();
        joined_ = placed_ = false;
        have_place_ = false;
        seq_ = 0;
        join_s_ = now_s();
        ++joins_;
        NXLOG_I(kTag, "%s (UUID %s, look %s): join %u to %s", a_.name.c_str(), a_.uuid.c_str(), a_.look.c_str(), joins_, a_.server.c_str());
    }

    // clean: the player's goodbye (the server frees the slot); else the transport's own (the server holds the slot for a rejoin)
    void leave(bool clean) {
        if (!link_) return;
        NXLOG_I(kTag, "%s: %s at %.1f %.1f %.1f", a_.name.c_str(), clean ? "leaves (clean quit)" : "drops (no goodbye of the player)", pos_[0], pos_[1],
                pos_[2]);
        if (clean) link_->stop(proto::kByeClientQuit, "the bot left");
        else link_->stop(wl::kByeShutdown, "the bot dropped");
        link_.reset();
        conn_ = 0;
        joined_ = false;
    }

    void walking(bool on) {
        walk_ = on;
        NXLOG_I(kTag, "%s: %s", a_.name.c_str(), on ? "walks" : "stands still");
    }

    // P4 intents (the test tool's direct intents; a real client captures them at the game's cut points).
    // The cell the bot stands in (x/z: position + 102400 over 100; y: position over 100).
    void own_cell(int* x, int* y, int* z) const {
        *x = static_cast<int>(std::floor((pos_[0] + 102400.f) / 100.f));
        *y = static_cast<int>(std::floor((pos_[1] + 0.2f) / 100.f));
        *z = static_cast<int>(std::floor((pos_[2] + 102400.f) / 100.f));
    }
    // break: the break leaf's arguments for (x, y, z); w0 = this bot's member index, the rest as given ("k=v" pairs from the command:
    // x4, w5, w6, w7, s0..s6 = the stack words; a real client's values are in its "cuts: break leaf" log line).
    void intent_break(int x, int y, int z, const std::map<std::string, uint64_t>& kv) {
        proto::Intent in;
        in.type = proto::IntentType::Break;
        in.regs[0] = kv.count("w0") ? kv.at("w0") : static_cast<uint64_t>(slot_ < 0 ? 0 : slot_);
        in.regs[1] = static_cast<uint32_t>(x);
        in.regs[2] = static_cast<uint32_t>(y);
        in.regs[3] = static_cast<uint32_t>(z);
        const char* rk[] = {"x4", "w5", "w6", "w7"};
        for (int k = 0; k < 4; ++k) in.regs[4 + k] = kv.count(rk[k]) ? kv.at(rk[k]) : 0;
        for (int k = 0; k < 7; ++k) {
            const std::string sk = "s" + std::to_string(k);
            in.stack[k] = kv.count(sk) ? kv.at(sk) : 0;
        }
        send_intent(in, "break at (" + std::to_string(x) + "," + std::to_string(y) + "," + std::to_string(z) + ")");
    }
    // place: block id at (x, y, z) from the bag item (0: the first stack in the bag record), the placement's own record (-1.0, the
    // bot's actor id 0x1000 | member + 1, flags 0x1029 = the offline kind 9 | 0x1020, rotation 0, 0xff000000).
    void intent_place(int x, int y, int z, uint16_t block, uint32_t item) {
        if (!item)
            for (const proto::BagSlot& s : bag_)
                if ((s.item & 0x1fff) && s.count) {
                    item = s.item;
                    break;
                }
        proto::Intent in;
        in.type = proto::IntentType::Place;
        in.cell[0] = static_cast<int16_t>(x);
        in.cell[1] = static_cast<int16_t>(y);
        in.cell[2] = static_cast<int16_t>(z);
        in.block = block;
        in.item = item;
        const uint32_t minus_one = 0xbf800000;
        std::memcpy(in.desc, &minus_one, 4);
        const uint16_t actor = static_cast<uint16_t>(0x1000 | (slot_ + 1)), flags = 0x1029;
        std::memcpy(in.desc + 0xc, &actor, 2);
        std::memcpy(in.desc + 0xe, &flags, 2);
        const uint32_t tail = 0xff000000;
        std::memcpy(in.desc + 0x11, &tail, 4);
        char b[96];
        std::snprintf(b, sizeof b, "place block 0x%x at (%d,%d,%d) from item 0x%x", block, x, y, z, item);
        send_intent(in, b);
    }
    // pickup: the ground item in net slot `net`, or (net < 0) the nearest one the server sent.
    void intent_pickup(int net) {
        if (net < 0) {
            float best = 1e30f;
            for (const auto& [k, l] : items_) {
                const float dx = l.pos[0] - pos_[0], dy = l.pos[1] - pos_[1], dz = l.pos[2] - pos_[2], d = dx * dx + dy * dy + dz * dz;
                if (d < best) {
                    best = d;
                    net = k;
                }
            }
        }
        auto it = items_.find(static_cast<uint16_t>(net < 0 ? 0 : net));
        if (net < 0 || it == items_.end()) {
            NXLOG_I(kTag, "%s: pickup: no ground item %d known", a_.name.c_str(), net);
            return;
        }
        proto::Intent in;
        in.type = proto::IntentType::Pickup;
        in.net = static_cast<uint16_t>(net);
        in.item = it->second.item;
        send_intent(in, "pickup of ground item " + std::to_string(net));
    }
    // placepart: part id at (x, y, z) facing dir, the game's default descriptor (the server's part add takes null for it).
    // remove_first: the part remove the player's placement runs on a replaceable part in the footprint, at the anchor cell first (its
    // arguments as the placement passes them: w4 1, the stack byte +0x70 0xff).
    void intent_add_part(int x, int y, int z, uint16_t part, uint8_t dir, bool remove_first) {
        proto::Intent in;
        in.type = proto::IntentType::AddPart;
        const uint16_t v[4] = {part, static_cast<uint16_t>(x), static_cast<uint16_t>(y), static_cast<uint16_t>(z)};
        std::memcpy(in.part_rec, v, sizeof v);
        in.part_rec[0xa] = dir;
        if (remove_first) {
            proto::PartRemove m;
            m.cell[0] = static_cast<int16_t>(x);
            m.cell[1] = static_cast<int16_t>(y);
            m.cell[2] = static_cast<int16_t>(z);
            m.regs[0] = 1;
            m.stack[0x70] = 0xff;
            in.removes.push_back(m);
        }
        char b[112];
        std::snprintf(b, sizeof b, "add part 0x%x at (%d,%d,%d) dir %u%s", part, x, y, z, dir, remove_first ? ", the part there removed first" : "");
        send_intent(in, b);
    }
    // pickuppart: the part anchored at (x, y, z), id `part`.
    void intent_pick_up_part(int x, int y, int z, uint16_t part) {
        proto::Intent in;
        in.type = proto::IntentType::PickUpPart;
        in.cell[0] = static_cast<int16_t>(x);
        in.cell[1] = static_cast<int16_t>(y);
        in.cell[2] = static_cast<int16_t>(z);
        in.block = part;
        char b[96];
        std::snprintf(b, sizeof b, "pick up part 0x%x at (%d,%d,%d)", part, x, y, z);
        send_intent(in, b);
    }
    void intent_drop(uint8_t bar, uint8_t count) {
        proto::Intent in;
        in.type = proto::IntentType::Drop;
        in.bar = bar;
        in.count = count;
        send_intent(in, "drop of bar slot " + std::to_string(bar));
    }
    void intent_talk(uint16_t chara) {
        proto::Intent in;
        in.type = proto::IntentType::Talk;
        in.chara = chara;
        send_intent(in, "talk with resident " + std::to_string(chara));
    }
    // P6a: the menu operations.
    void intent_menu(proto::IntentType t, std::array<uint32_t, 4> args) {
        proto::Intent in;
        in.type = t;
        for (int k = 0; k < 4; ++k) in.menu[k] = args[k];
        char b[96];
        std::snprintf(b, sizeof b, "%s %u %u %u %u", proto::intent_name(t), args[0], args[1], args[2], args[3]);
        send_intent(in, b);
    }
    void intent_container(uint32_t kind, uint32_t type, uint32_t id, size_t bag_slot, uint8_t count) {
        if (bag_.size() != proto::kBagSlots || bag_slot >= bag_.size() || !bag_[bag_slot].count || count > bag_[bag_slot].count) {
            NXLOG_W(kTag, "%s: container move not sent: bag slot %zu does not hold %u (no bag record yet, or another stack)", a_.name.c_str(), bag_slot, count);
            return;
        }
        proto::Intent in;
        in.type = proto::IntentType::Container;
        in.menu[0] = kind;
        in.menu[1] = type;
        in.menu[2] = id;
        in.menu[3] = 0;
        in.bag = bag_;
        proto::BagSlot moved = in.bag[bag_slot];
        moved.count = count;
        in.bag[bag_slot].count = static_cast<uint8_t>(in.bag[bag_slot].count - count);
        if (!in.bag[bag_slot].count) in.bag[bag_slot].item &= 0x80000000u;
        in.slots.push_back(moved);
        char b[128];
        std::snprintf(b, sizeof b, "container move of 0x%x x%u from bag slot %zu into container kind %u type %u id %u", moved.item, count, bag_slot, kind,
                      type, id);
        send_intent(in, b);
    }
    // The bytes the field deltas brought for save root + at (the bot keeps only what came in deltas; '..' = never sent).
    void peek(uint32_t at, size_t n) {
        std::string s;
        char b[4];
        for (size_t i = 0; i < n && i < 256; ++i) {
            auto it = view_.find(at + static_cast<uint32_t>(i));
            if (it == view_.end()) s += "..";
            else {
                std::snprintf(b, sizeof b, "%02x", it->second);
                s += b;
            }
        }
        NXLOG_I(kTag, "%s: peek save root + 0x%x (%zu bytes, from the field deltas): %s", a_.name.c_str(), at, n, s.c_str());
    }
    void choose(const std::vector<uint8_t>& picks) {
        picks_.insert(picks_.end(), picks.begin(), picks.end());
        NXLOG_I(kTag, "%s: %zu choice picks queued", a_.name.c_str(), picks_.size());
    }
    void answer_delay(double s) { answer_delay_ = s; }
    void answers(bool on) {
        answers_on_ = on;
        NXLOG_I(kTag, "%s: answers %s", a_.name.c_str(), on ? "on" : "off (the server's deadlines answer)");
    }

private:
    // P5a: a Present logged; a message or a choice list of its own talk answered after answer_delay_.
    void on_present(const proto::Present& p, double t) {
        const bool watcher = p.flags & proto::kPresentWatcher;
        if (p.type != proto::PresentType::Cue)
            NXLOG_I(kTag, "%s: present %s of talk %u (seq %u, lane %u, resident %u, causer %u%s)%s%s", a_.name.c_str(), proto::present_name(p.type),
                    p.talk, p.seq, p.lane, p.chara, p.causer, watcher ? ", as a watcher" : "", p.why.empty() ? "" : ": ", p.why.c_str());
        if (watcher || !answers_on_) return;
        proto::Answer a;
        a.talk = p.talk;
        a.seq = p.seq;
        if (p.type == proto::PresentType::Message) {
            a.type = proto::AnswerType::Advance;
        } else if (p.type == proto::PresentType::Choices) {
            a.type = proto::AnswerType::Choice;
            if (!picks_.empty()) {
                a.index = picks_.front();
                picks_.erase(picks_.begin());
            }
            if (a.index < p.choice_ids.size()) a.text_id = p.choice_ids[a.index];
            std::string ids;
            for (uint16_t id : p.choice_ids) ids += (ids.empty() ? "" : ", ") + std::to_string(id);
            NXLOG_I(kTag, "%s: choices %u: [%s]; picks %u", a_.name.c_str(), p.seq, ids.c_str(), a.index);
        } else if (p.type == proto::PresentType::Ui) {
            // A bot has no screen: the command ends with result 0 and no change (P5b).
            a.type = proto::AnswerType::UiDone;
            a.text_id = static_cast<uint16_t>(p.value);
            NXLOG_I(kTag, "%s: ui wait %u: command 0x%x (%u args, %zu image bytes): done with no change", a_.name.c_str(), p.seq, p.value, p.ui_argc,
                    p.ui_image.size());
        } else return;
        for (const proto::TextPair& tp : p.texts)
            if (tp.raw != tp.expanded) NXLOG_I(kTag, "%s: text \"%s\" -> \"%s\"", a_.name.c_str(), tp.raw.c_str(), tp.expanded.c_str());
        due_.push_back({t + answer_delay_, a});
    }
    void send_answers(double t) {
        while (!due_.empty() && due_.front().first <= t && link_ && joined_) {
            const proto::Answer& a = due_.front().second;
            const std::vector<uint8_t> b = proto::encode(a);
            const bool ok = link_->send(conn_, wl::Channel::Reliable, proto::frame(proto::Kind::Answer, b.data(), b.size()));
            NXLOG_I(kTag, "%s: answer to talk %u seq %u: %s %u %s", a_.name.c_str(), a.talk, a.seq,
                    a.type == proto::AnswerType::Choice ? "pick" : a.type == proto::AnswerType::UiDone ? "ui done" : "advance", a.index,
                    ok ? "sent" : "COULD NOT be queued");
            due_.erase(due_.begin());
        }
    }

    void send_intent(proto::Intent& in, const std::string& what) {
        if (!link_ || !joined_) {
            NXLOG_W(kTag, "%s: %s not sent: not joined", a_.name.c_str(), what.c_str());
            return;
        }
        in.seq = ++intent_seq_;
        const std::vector<uint8_t> b = proto::encode(in);
        const bool ok = link_->send(conn_, wl::Channel::Reliable, proto::frame(proto::Kind::Intent, b.data(), b.size()));
        NXLOG_I(kTag, "%s: intent %u %s %s", a_.name.c_str(), in.seq, what.c_str(), ok ? "sent" : "COULD NOT be queued");
    }

public:

    void frame(double t) {
        if (!link_) return;
        for (const wl::Event& e : link_->poll()) {
            if (e.kind == wl::Event::Connected) {
                proto::Welcome w;
                std::string why;
                if (!proto::decode(e.data, &w, &why)) {
                    NXLOG_E(kTag, "%s: welcome does not parse: %s", a_.name.c_str(), why.c_str());
                    continue;
                }
                joined_ = true;
                slot_ = w.slot;
                NXLOG_I(kTag, "%s: joined session %08x as slot %u (%u/%u players) after %.2f s", a_.name.c_str(), w.session, w.slot, w.players,
                        w.max_players, t - join_s_);
            } else if (e.kind == wl::Event::Disconnected) {
                NXLOG_I(kTag, "%s: connection over: %s (code 0x%x %s): %s", a_.name.c_str(), wl::reason_name(e.reason), static_cast<unsigned>(e.code),
                        proto::code_name(e.code), e.text.c_str());
                ended_ = true;
            } else if (e.kind == wl::Event::Message) {
                on_message(e, t);
            }
        }
        if (ended_) {
            ended_ = false;
            link_.reset();
            joined_ = false;
            return;
        }
        send_answers(t);
        if (joined_ && have_place_ && t - last_tx_ >= 1.0 / kHz) {
            last_tx_ = t;
            step(t);
            send(t);
        }
        if (t - log_s_ >= 5.0) {
            log_s_ = t;
            report(t);
        }
    }

private:
    void on_message(const wl::Event& e, double t) {
        const proto::KindInfo* k = nullptr;
        const uint8_t* body = nullptr;
        size_t n = 0;
        std::string why;
        if (!proto::parse(e.data, e.channel, &k, &body, &n, &why)) {
            NXLOG_W(kTag, "%s: message refused: %s", a_.name.c_str(), why.c_str());
            return;
        }
        ++rx_[k->name];
        rx_bytes_ += n;
        switch (k->kind) {
            case proto::Kind::Snapshot:
                NXLOG_I(kTag, "%s: snapshot of %zu bytes %.2f s after the join (thrown away)", a_.name.c_str(), n, t - join_s_);
                break;
            case proto::Kind::Place: {
                proto::Place p;
                if (!proto::decode(body, n, &p, &why)) break;
                place(p);
                break;
            }
            case proto::Kind::EntitySpawn: {
                proto::EntitySpawn s;
                if (!proto::decode(body, n, &s, &why)) break;
                if (s.kind == proto::EntityKind::Player)
                    NXLOG_I(kTag, "%s: player member %u spawned (server actor 0x%04x, look %zu bytes)%s", a_.name.c_str(), s.key, s.actor_id, s.look.size(),
                            s.key == slot_ ? " = this bot's own body" : "");
                proto::ItemLook l;
                if (s.kind == proto::EntityKind::Item && proto::decode_look(s.look, &l)) {
                    items_[s.key] = l;
                    if (t - join_s_ > 15.0 || items_.size() <= 3)
                        NXLOG_I(kTag, "%s: ground item %u: item 0x%x x%u at %.0f %.0f %.0f", a_.name.c_str(), s.key, l.item, l.count, l.pos[0], l.pos[1], l.pos[2]);
                }
                break;
            }
            case proto::Kind::EntityDespawn: {
                proto::EntityDespawn d;
                if (proto::decode(body, n, &d, &why) && d.kind == proto::EntityKind::Player) {
                    NXLOG_I(kTag, "%s: player member %u despawned", a_.name.c_str(), d.key);
                    others_.erase(d.key);
                }
                if (d.kind == proto::EntityKind::Item && items_.erase(d.key)) NXLOG_I(kTag, "%s: ground item %u gone", a_.name.c_str(), d.key);
                break;
            }
            case proto::Kind::CellDelta: {
                proto::CellDelta d;
                if (!proto::decode(body, n, &d, &why)) break;
                for (const proto::CellRow& r : d.rows) {
                    // the cell record (flags bit 0): +8 u16 block, +0xa u16 the anchored part
                    const unsigned blk = r.bytes.size() >= 0xc ? (r.bytes[8] | (r.bytes[9] << 8)) : 0;
                    const unsigned part = r.bytes.size() >= 0xc ? (r.bytes[0xa] | (r.bytes[0xb] << 8)) : 0;
                    NXLOG_I(kTag, "%s: cell (%d,%d,%d) is now block 0x%x, anchored part 0x%x (flags %u, %zu bytes)", a_.name.c_str(), r.x(), r.y(),
                            r.z(), blk & 0x7ff, part, r.flags, r.bytes.size());
                }
                break;
            }
            case proto::Kind::Present: {
                proto::Present p;
                if (proto::decode(body, n, &p, &why)) on_present(p, t);
                else NXLOG_W(kTag, "%s: present does not decode: %s", a_.name.c_str(), why.c_str());
                break;
            }
            case proto::Kind::Refusal: {
                proto::Refusal f;
                if (proto::decode(body, n, &f, &why))
                    NXLOG_I(kTag, "%s: the server refused intent %u (%s): %s", a_.name.c_str(), f.seq, proto::intent_name(f.type), f.why.c_str());
                break;
            }
            case proto::Kind::PlayerRecord: {
                proto::PlayerRecord r;
                if (!proto::decode(body, n, &r, &why)) break;
                bag_ = r.bag;
                int used = 0;
                std::string first;
                for (const proto::BagSlot& s : r.bag)
                    if ((s.item & 0x1fff) && s.count && ++used <= 6) {
                        char b[40];
                        std::snprintf(b, sizeof b, "%s0x%x x%u", first.empty() ? "" : ", ", s.item, s.count);
                        first += b;
                    }
                NXLOG_I(kTag, "%s: bag record: %d stacks, money %u (first: %s)", a_.name.c_str(), used, r.money, first.c_str());
                break;
            }
            case proto::Kind::FieldDelta: {   // P6a: logged per run; store slots decoded (a container move shows here)
                proto::FieldDelta d;
                if (!proto::decode(body, n, &d, &why)) break;
                size_t bytes = 0;
                for (const proto::FieldRun& r : d.runs) {
                    bytes += r.bytes.size();
                    for (size_t i = 0; i < r.bytes.size(); ++i) view_[r.at + static_cast<uint32_t>(i)] = r.bytes[i];
                    const bool store = (r.at >= 0x13d5970 && r.at < 0x13db7c0) || (r.at >= 0x13ea9a8 && r.at < 0x1462438);
                    std::string slots;
                    if (store) {
                        const uint32_t base = r.at >= 0x13ea9a8 ? 0x13ea9a8 : 0x13d5970;
                        for (uint32_t s = (r.at - base) / 16; s * 16 + base < r.at + r.bytes.size(); ++s) {
                            const uint32_t o = base + s * 16;
                            auto byte = [&](uint32_t a) { auto it = view_.find(a); return it == view_.end() ? 0u : static_cast<unsigned>(it->second); };
                            const unsigned item = byte(o + 8) | (byte(o + 9) << 8) | (byte(o + 10) << 16) | (byte(o + 11) << 24), cnt = byte(o + 12);
                            char b[64];
                            std::snprintf(b, sizeof b, " [%s slot %u: 0x%x x%u]", base == 0x13d5970 ? "common" : "stage", s, item, cnt);
                            slots += b;
                        }
                    }
                    if (d.runs.size() <= 24 || store)
                        NXLOG_I(kTag, "%s: field %s %u: run save root + 0x%x, %zu bytes%s", a_.name.c_str(), (d.flags & proto::kFieldCatchUp) ? "catch-up" : "delta",
                                d.seq, r.at, r.bytes.size(), slots.c_str());
                }
                NXLOG_I(kTag, "%s: field %s %u: %zu runs, %zu bytes", a_.name.c_str(), (d.flags & proto::kFieldCatchUp) ? "catch-up" : "delta", d.seq,
                        d.runs.size(), bytes);
                break;
            }
            case proto::Kind::PlayerData: {
                proto::PlayerData p;
                if (!proto::decode(body, n, &p, &why)) break;
                std::string ids, rows;
                for (uint16_t id : p.claimed) ids += (ids.empty() ? "" : ",") + std::to_string(id);
                for (const proto::FriendRow& f : p.friends) {
                    char b[48];
                    std::snprintf(b, sizeof b, "%s%u: points %u", rows.empty() ? "" : ", ", f.chara, f.bytes[0] | (f.bytes[1] << 8));
                    rows += b;
                }
                NXLOG_I(kTag, "%s: player data: claims [%s], %zu friendship rows [%s]", a_.name.c_str(), ids.c_str(), p.friends.size(), rows.c_str());
                break;
            }
            case proto::Kind::EntityState: {
                proto::EntityState s;
                if (!proto::decode(body, n, &s, &why)) break;
                for (const proto::EntityRow& r : s.rows)
                    if (r.kind == proto::EntityKind::Player) others_[r.key] = {r.pos[0], r.pos[1], r.pos[2]};
                break;
            }
            default: break;
        }
    }

    // The path continues from the record's place (a rejoin) or starts at --center.
    void place(const proto::Place& p) {
        float at[3] = {a_.center[0], a_.center[1], a_.center[2]};
        if (p.has) std::memcpy(at, p.pos, sizeof at);
        // the path's phase 0 is `at`: circle centre one radius to -x of it; line from it along +x
        origin_[0] = a_.path == "circle" ? at[0] - a_.radius : at[0];
        origin_[1] = at[1];
        origin_[2] = at[2];
        dist_ = 0;
        std::memcpy(pos_, at, sizeof pos_);
        have_place_ = true;
        placed_ = true;
        NXLOG_I(kTag, "%s: Place %s: starts at %.1f %.1f %.1f (%s path, radius %.0f, %.0f units/s)", a_.name.c_str(),
                p.has ? "from its record" : "none (first join)", at[0], at[1], at[2], a_.path.c_str(), a_.radius, a_.speed);
    }

    void step(double t) {
        const double dt = last_step_ > 0 ? std::min(t - last_step_, 0.2) : 0;
        last_step_ = t;
        if (!walk_) return;
        dist_ += static_cast<float>(a_.speed * dt);
        float nx, nz;
        if (a_.path == "circle") {
            const float ang = dist_ / a_.radius;
            nx = origin_[0] + a_.radius * std::cos(ang);
            nz = origin_[2] + a_.radius * std::sin(ang);
        } else {   // back and forth over 2 * radius
            const float span = 2 * a_.radius, d = std::fmod(dist_, 2 * span);
            nx = origin_[0] + (d < span ? d : 2 * span - d);
            nz = origin_[2];
        }
        const float dx = nx - pos_[0], dz = nz - pos_[2];
        if (dx * dx + dz * dz > 1e-4f) heading_ = std::atan2(dx, dz);   // the game's heading: 0 = +z, pi = -z (G0.6)
        pos_[0] = nx;
        pos_[2] = nz;
    }

    void send(double t) {
        proto::Position p;
        p.seq = ++seq_;
        std::memcpy(p.pos, pos_, sizeof p.pos);
        p.heading = heading_;
        p.flags = placed_ ? proto::kPosPlaced : 0;
        const std::vector<uint8_t> b = proto::encode(p);
        if (link_->send(conn_, wl::Channel::Unreliable, proto::frame(proto::Kind::Position, b.data(), b.size()))) ++tx_;
        if (p.seq == 1) NXLOG_I(kTag, "%s: first position %.1f %.1f %.1f, %.1f s after the join", a_.name.c_str(), pos_[0], pos_[1], pos_[2], t - join_s_);
    }

    void report(double t) {
        if (!link_) return;
        std::string kinds, others;
        for (const auto& [k, v] : rx_) kinds += std::string(kinds.empty() ? "" : ", ") + k + " " + std::to_string(v);
        char b[96];
        for (const auto& [k, p] : others_) {
            std::snprintf(b, sizeof b, "%s%u at %.0f %.0f %.0f", others.empty() ? "" : "; ", k, p[0], p[1], p[2]);
            others += b;
        }
        wl::Stats st;
        const bool have = link_->stats(conn_, &st);
        NXLOG_I(kTag, "%s: slot %d, %s, at %.1f %.1f %.1f heading %.2f; %llu positions sent; in: %s (%llu bytes); players seen: %s; rtt %.1f ms, "
                      "%.0f s in",
                a_.name.c_str(), joined_ ? slot_ : -1, joined_ ? (have_place_ ? "walking its path" : "waiting for its place") : "joining",
                pos_[0], pos_[1], pos_[2], heading_, static_cast<unsigned long long>(tx_), kinds.c_str(),
                static_cast<unsigned long long>(rx_bytes_), others.empty() ? "none" : others.c_str(), have ? st.rtt_ms : -1.0, t - join_s_);
    }

    Args a_;
    std::unique_ptr<wl::Endpoint> link_;
    wl::ConnId conn_ = 0;
    bool joined_ = false, placed_ = false, have_place_ = false, ended_ = false, walk_ = true;
    int slot_ = -1;
    unsigned joins_ = 0;
    uint32_t seq_ = 0;
    double join_s_ = 0, last_tx_ = 0, last_step_ = 0, log_s_ = 0;
    float origin_[3] = {}, pos_[3] = {}, heading_ = 0, dist_ = 0;
    uint64_t tx_ = 0, rx_bytes_ = 0;
    std::map<std::string, uint64_t> rx_;
    std::map<unsigned, std::array<float, 3>> others_;
    std::map<uint16_t, proto::ItemLook> items_;   // ground items the server sent (P4)
    std::vector<proto::BagSlot> bag_;             // this bot's bag record (P4)
    std::map<uint32_t, uint8_t> view_;            // the save root bytes the field deltas brought (P6a)
    uint32_t intent_seq_ = 0;
    std::vector<uint8_t> picks_;                             // P5a: the next choice indexes
    std::vector<std::pair<double, proto::Answer>> due_;     // P5a: answers waiting for their time
    double answer_delay_ = 1.0;
    bool answers_on_ = true;
};

// The commands file, followed like `tail -f`: each new full line is one command.
struct Commands {
    std::string path;
    std::streamoff at = 0;
    std::string partial;
    std::vector<std::string> take() {
        std::vector<std::string> out;
        if (path.empty()) return out;
        std::ifstream f(path, std::ios::binary);
        if (!f) return out;
        f.seekg(at);
        std::string chunk((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        at += static_cast<std::streamoff>(chunk.size());
        partial += chunk;
        size_t nl;
        while ((nl = partial.find('\n')) != std::string::npos) {
            std::string l = partial.substr(0, nl);
            partial.erase(0, nl + 1);
            while (!l.empty() && (l.back() == '\r' || l.back() == ' ')) l.pop_back();
            if (!l.empty()) out.push_back(l);
        }
        return out;
    }
};

// The P4 intent commands (head of the file). False: not an intent command.
bool intent_command(Bot& bot, const std::string& line) {
    std::istringstream is(line);
    std::string verb;
    is >> verb;
    std::vector<std::string> w;
    for (std::string s; is >> s;) w.push_back(s);
    auto num = [](const std::string& s) { return std::strtoll(s.c_str(), nullptr, 0); };
    auto at = [&](size_t i) { return i < w.size() ? static_cast<int>(num(w[i])) : 0; };
    const bool rel = verb == "breakrel" || verb == "placerel" || verb == "placepartrel" || verb == "pickuppartrel";
    int x = at(0), y = at(1), z = at(2);
    if (rel) {
        int ox, oy, oz;
        bot.own_cell(&ox, &oy, &oz);
        x += ox;
        y += oy;
        z += oz;
    }
    if (verb == "break" || verb == "breakrel") {
        std::map<std::string, uint64_t> kv;
        for (size_t i = 3; i < w.size(); ++i) {
            const size_t eq = w[i].find('=');
            if (eq != std::string::npos) kv[w[i].substr(0, eq)] = static_cast<uint64_t>(num(w[i].substr(eq + 1)));
        }
        bot.intent_break(x, y, z, kv);
        return true;
    }
    if (verb == "place" || verb == "placerel") {
        bot.intent_place(x, y, z, static_cast<uint16_t>(at(3)), static_cast<uint32_t>(w.size() > 4 ? num(w[4]) : 0));
        return true;
    }
    if (verb == "placepart" || verb == "placepartrel") {
        bot.intent_add_part(x, y, z, static_cast<uint16_t>(at(3)), static_cast<uint8_t>(at(4)), w.size() > 5 && w[5] == "rm");
        return true;
    }
    if (verb == "pickuppart" || verb == "pickuppartrel") {
        bot.intent_pick_up_part(x, y, z, static_cast<uint16_t>(at(3)));
        return true;
    }
    if (verb == "pickup") {
        bot.intent_pickup(w.empty() ? -1 : at(0));
        return true;
    }
    if (verb == "talk" && !w.empty()) {
        bot.intent_talk(static_cast<uint16_t>(at(0)));
        return true;
    }
    if (verb == "choose") {
        std::vector<uint8_t> picks;
        for (size_t i = 0; i < w.size(); ++i) picks.push_back(static_cast<uint8_t>(at(i)));
        bot.choose(picks);
        return true;
    }
    if (verb == "answerdelay" && !w.empty()) {
        bot.answer_delay(std::strtod(w[0].c_str(), nullptr));
        return true;
    }
    if (verb == "answers" && !w.empty()) {
        bot.answers(w[0] != "off");
        return true;
    }
    // P6a: buy <entry> <count> [flag]; claim <id>; container <kind> <type> <id> <bag slot> <count>: that many of the bag slot's stack into
    // the container's first slot (a move into an empty container; the server checks the totals); peek <save root offset> <bytes>.
    if (verb == "buy" && !w.empty()) {
        bot.intent_menu(proto::IntentType::Buy, {0, static_cast<uint32_t>(at(0)), static_cast<uint32_t>(w.size() > 1 ? at(1) : 1),
                                                  static_cast<uint32_t>(at(2))});
        return true;
    }
    if (verb == "claim" && !w.empty()) {
        bot.intent_menu(proto::IntentType::Claim, {static_cast<uint32_t>(at(0)), 0, 0, 0});
        return true;
    }
    if (verb == "container" && w.size() >= 5) {
        bot.intent_container(static_cast<uint32_t>(at(0)), static_cast<uint32_t>(at(1)), static_cast<uint32_t>(at(2)), static_cast<size_t>(at(3)),
                             static_cast<uint8_t>(at(4)));
        return true;
    }
    if (verb == "peek" && w.size() >= 2) {
        bot.peek(static_cast<uint32_t>(num(w[0])), static_cast<size_t>(at(1)));
        return true;
    }
    if (verb == "drop" && !w.empty()) {   // a bare "drop" is the connection drop
        bot.intent_drop(static_cast<uint8_t>(at(0)), static_cast<uint8_t>(w.size() > 1 ? at(1) : 1));
        return true;
    }
    return false;
}

}  // namespace

int main(int argc, char** argv) {
    Args a;
    for (int i = 1; i < argc; ++i) {
        const std::string k = argv[i];
        auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : std::string(); };
        if (k == "--server") a.server = next();
        else if (k == "--name") a.name = next();
        else if (k == "--uuid") a.uuid = next();
        else if (k == "--look") a.look = next();
        else if (k == "--builds") a.builds = next();
        else if (k == "--runtime") a.runtime = next();
        else if (k == "--main") a.main = next();
        else if (k == "--sites") a.sites = next();
        else if (k == "--path") a.path = next();
        else if (k == "--radius") a.radius = std::strtof(next().c_str(), nullptr);
        else if (k == "--speed") a.speed = std::strtof(next().c_str(), nullptr);
        else if (k == "--cmds") a.cmds = next();
        else if (k == "--log") a.log = next();
        else if (k == "--no-join") a.join = false;
        else if (k == "--center") {
            const std::string v = next();
            std::sscanf(v.c_str(), "%f,%f,%f", &a.center[0], &a.center[1], &a.center[2]);
        } else {
            std::fprintf(stderr, "unknown argument %s (see the head of pkp_world_bot.cpp)\n", k.c_str());
            return 2;
        }
    }
    nxrt::LogOptions lo;
    lo.path = a.log.c_str();
    lo.stderr_all = true;
    lo.keep_launches = 1;
    nxrt::log_init(lo);
    if (a.uuid.empty()) {   // the same name gives the same UUID, so a restarted bot is the same player
        char u[33];
        std::snprintf(u, sizeof u, "%016llx%016llx", static_cast<unsigned long long>(fnv("bot-a:" + a.name)),
                      static_cast<unsigned long long>(fnv("bot-b:" + a.name)));
        a.uuid = u;
    }
    if (a.look.empty()) a.look = kLooks[fnv(a.name) % (sizeof kLooks / sizeof kLooks[0])];
    if (!a.builds.empty()) {
        // the server writes its build line once its main is loaded: wait for it
        for (int i = 0; i < 600 && !read_builds(a.builds, &a); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(500));
        if (a.runtime.empty()) {
            NXLOG_E(kTag, "no build line in %s", a.builds.c_str());
            return 2;
        }
    }
    NXLOG_I(kTag, "%s: builds runtime %s, main %s, sites %s", a.name.c_str(), a.runtime.c_str(), a.main.c_str(), a.sites.c_str());
    Bot bot(a);
    if (a.join) bot.join();
    Commands cmds{a.cmds};
    for (;;) {
        const double t = now_s();
        for (const std::string& c : cmds.take()) {
            NXLOG_I(kTag, "%s: command '%s'", a.name.c_str(), c.c_str());
            if (c == "join") bot.join();
            else if (c == "leave") bot.leave(true);
            else if (c == "drop") bot.leave(false);
            else if (c == "rejoin") {
                bot.leave(true);
                bot.join();
            } else if (c == "still") bot.walking(false);
            else if (c == "walk") bot.walking(true);
            else if (intent_command(bot, c)) {
            } else if (c == "quit") {
                bot.leave(true);
                nxrt::log_shutdown();
                return 0;
            } else NXLOG_W(kTag, "%s: unknown command '%s'", a.name.c_str(), c.c_str());
        }
        bot.frame(t);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
}
