// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the session layer's world deltas (pkp_world_server.h): what the game thread changed, to the players. world_deltas: the
// talks' presents, the dirty cells, the actions' refusals, bags and ground items (P4, P5a). game_deltas: the shared regions' field
// deltas and each player's own data (P6a).
#include "world/server/pkp_world_server.h"

#include "nxrt/log.h"
#include "world/server/pkp_world_actions.h"
#include "world/server/pkp_world_digest.h"
#include "world/server/pkp_world_dirty.h"
#include "world/server/pkp_world_player_data.h"
#include "world/server/pkp_world_records.h"
#include "world/server/pkp_world_regions.h"
#include "world/server/pkp_world_talks.h"

namespace nxrt::games::pkp::world::server {

using proto::kTag;

void Server::world_deltas() {
    for (const talks::Out& o : talks::take()) {   // P5a: what the talks show, to the causer and the watchers
        if (o.slot >= slots_.size() || slots_[o.slot].state != Slot::Connected || !slots_[o.slot].streaming) continue;
        send_reliable(slots_[o.slot], proto::Kind::Present, proto::encode(o.present));
        if (o.present.type != proto::PresentType::Cue)
            NXLOG_I(kTag, "server: present %s of talk %u (seq %u%s) to %s", proto::present_name(o.present.type), o.present.talk, o.present.seq,
                    o.present.flags & proto::kPresentWatcher ? ", as a watcher" : "", slots_[o.slot].name.c_str());
    }
    proto::CellDelta cells;
    if (dirty::take(&cells)) {
        for (Slot& s : slots_) {
            if (s.state != Slot::Connected || !s.streaming) continue;
            send_cells(s, cells);
            digest::record_flight(static_cast<unsigned>(&s - slots_.data()), "cell", std::to_string(cells.rows.size()) + " cells");
            NXLOG_I(kTag, "server: cell delta of %zu cells to %s", cells.rows.size(), s.name.c_str());
        }
    }
    actions::Out a;
    if (!actions::take(&a)) return;
    for (const actions::Refused& r : a.refusals) {
        if (r.slot >= slots_.size() || slots_[r.slot].state != Slot::Connected) continue;
        send_reliable(slots_[r.slot], proto::Kind::Refusal, proto::encode(r.refusal));
    }
    for (const actions::BagChange& b : a.bags) {
        if (b.slot >= slots_.size() || slots_[b.slot].state == Slot::Free) continue;
        Slot& s = slots_[b.slot];
        records::set_bag(s.uuid, b.bag, b.why);
        if (s.state == Slot::Connected && s.streaming) send_record(s, b.bag, b.version, b.why.c_str());
    }
    if (!a.bags.empty()) records::flush(now_s_, true, "a bag changed");
    for (Slot& s : slots_) {
        if (s.state != Slot::Connected || !s.streaming) continue;
        for (const proto::EntityDespawn& d : a.item_despawns) send_reliable(s, proto::Kind::EntityDespawn, proto::encode(d));
        for (const proto::EntitySpawn& e : a.item_spawns) send_reliable(s, proto::Kind::EntitySpawn, proto::encode(e));
        if (!a.item_spawns.empty() || !a.item_despawns.empty())
            NXLOG_I(kTag, "server: %zu ground item spawns and %zu despawns to %s", a.item_spawns.size(), a.item_despawns.size(), s.name.c_str());
    }
}

void Server::game_deltas() {
    for (const regions::Out& o : regions::take()) {
        const std::vector<uint8_t> body = proto::encode(o.delta);
        size_t bytes = 0;
        for (const proto::FieldRun& r : o.delta.runs) bytes += r.bytes.size();
        int sent = 0;
        for (Slot& s : slots_) {
            const int slot = static_cast<int>(&s - slots_.data());
            if (s.state != Slot::Connected || !s.streaming || (o.slot >= 0 && o.slot != slot)) continue;
            if (send_reliable(s, proto::Kind::FieldDelta, body)) {
                ++sent;
                digest::record_flight(static_cast<unsigned>(slot), "field", "seq=" + std::to_string(o.delta.seq) + " bytes=" + std::to_string(bytes));
            }
            if (o.slot >= 0)
                NXLOG_I(kTag, "server: field catch-up %u (%zu runs, %zu bytes) to %s", o.delta.seq, o.delta.runs.size(), bytes, s.name.c_str());
        }
        static uint64_t live = 0;   // main thread; a live delta goes out every scan with changes: the first 20 and then every 100th logged
        if (o.slot < 0 && (++live <= 20 || live % 100 == 0))
            NXLOG_I(kTag, "server: field delta %u (%zu runs, %zu bytes) to %d players (%llu live deltas so far)", o.delta.seq, o.delta.runs.size(), bytes,
                    sent, static_cast<unsigned long long>(live));
        else if (!sent)
            NXLOG_I(kTag, "server: field catch-up %u for slot %d not sent: the player is no longer streaming", o.delta.seq, o.slot);
    }
    for (const player_data::Send& p : player_data::take()) {
        if (p.slot >= slots_.size()) continue;
        Slot& s = slots_[p.slot];
        if (s.state != Slot::Connected || !s.streaming) {   // sent when its stream starts (resend)
            NXLOG_D(kTag, "server: player data of slot %u waits for its stream", p.slot);
            continue;
        }
        send_reliable(s, proto::Kind::PlayerData, proto::encode(p.data));
        digest::record_flight(p.slot, "pdata", "claims=" + std::to_string(p.data.claimed.size()) + " friends=" + std::to_string(p.data.friends.size()));
        NXLOG_I(kTag, "server: player data to %s: %zu claimed challenges, %zu friendship rows", s.name.c_str(), p.data.claimed.size(),
                p.data.friends.size());
    }
    // H13: outgoing drift-detection digests and single-domain resync snapshots.
    std::vector<digest::OutCheck> checks;
    std::vector<digest::OutResync> resyncs;
    if (digest::take(&checks, &resyncs)) {
        for (const digest::OutCheck& oc : checks) {
            if (oc.slot >= slots_.size() || slots_[oc.slot].state != Slot::Connected || !slots_[oc.slot].streaming) continue;
            const std::vector<uint8_t> body = proto::encode(oc.check);
            if (send_reliable(slots_[oc.slot], proto::Kind::DigestCheck, body))
                digest::note_sent_bytes(body.size() + proto::kFrameHead);
        }
        for (const digest::OutResync& or_ : resyncs) {
            if (or_.slot >= slots_.size() || slots_[or_.slot].state != Slot::Connected || !slots_[or_.slot].streaming) continue;
            const std::vector<uint8_t> body = proto::encode(or_.resync);
            if (send_reliable(slots_[or_.slot], proto::Kind::DigestResync, body)) {
                digest::note_sent_bytes(body.size() + proto::kFrameHead);
                NXLOG_I(kTag, "server: sent %s resync snapshot (%zu bytes) to %s", proto::domain_name(or_.resync.domain),
                        body.size(), slots_[or_.slot].name.c_str());
            }
        }
    }
}

}  // namespace nxrt::games::pkp::world::server
