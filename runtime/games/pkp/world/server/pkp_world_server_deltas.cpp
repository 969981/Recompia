// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the session layer's world deltas (pkp_world_server.h): what the game thread changed, to the players. world_deltas: the
// talks' presents, the dirty cells, the actions' refusals, bags and ground items (P4, P5a). game_deltas: the shared regions' field
// deltas and each player's ability points (P6a).
#include "world/server/pkp_world_server.h"

#include <algorithm>
#include <optional>

#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/shared/pkp_world_trace.h"
#include "world/server/pkp_world_actions.h"
#include "world/server/pkp_world_dirty.h"
#include "world/server/pkp_world_habitat_sync.h"
#include "world/server/pkp_world_items_sync.h"
#include "world/server/pkp_world_party_sync.h"
#include "world/server/pkp_world_pause.h"
#include "world/server/pkp_world_stand_sync.h"
#include "world/server/pkp_world_bubble_sync.h"
#include "world/server/pkp_world_menu_ops.h"
#include "world/server/pkp_world_player_data.h"
#include "world/server/pkp_world_records.h"
#include "world/server/pkp_world_scene_limits.h"
#include "world/server/pkp_world_snapshot.h"
#include "world/server/pkp_world_state_check.h"
#include "world/server/pkp_world_regions.h"
#include "world/server/pkp_world_tunnel.h"
#include "world/shared/pkp_world_ledger.h"

namespace nxrt::games::pkp::world::server {

using proto::kTag;

void Server::log_unsaved_cells(const char* when) {
    if (!cell_rows_unsaved_) return;
    NXLOG_I(kTag, "server: %s: %llu changed cell rows are not in a world save yet (last world save %.0f s ago, timed autosave every %d min): "
                  "a crash now loses them, and the bags go back to the same save", when, static_cast<unsigned long long>(cell_rows_unsaved_),
            last_save_ok_s_ > 0 ? now_s_ - last_save_ok_s_ : -1.0, cfg_.autosave_minutes);
}

void Server::arm_empty_save(const char* why) {
    if ((!cell_rows_unsaved_ && !unsaved_play() && !records::has_unsaved_bags()) || stop_saving_ || save_when_empty_) return;
    save_when_empty_ = true;
    save_when_empty_s_ = now_s_;
    save_when_empty_why_ = why;
    NXLOG_I(kTag, "server: %s: %llu changed cell rows and %.0f s of play are unsaved; a world save is asked", why,
            static_cast<unsigned long long>(cell_rows_unsaved_), played_s_ - kept_s_);
}

void Server::empty_save_frame() {
    if (!save_when_empty_) return;
    if ((!cell_rows_unsaved_ && !unsaved_play() && !records::has_unsaved_bags()) || stop_saving_) {   // a save (arrival, console, timed) took everything meanwhile, or the stop saves it
        NXLOG_I(kTag, "server: after %s everything is saved already (%llu unsaved rows, stop %d): no extra world save",
                save_when_empty_why_.c_str(), static_cast<unsigned long long>(cell_rows_unsaved_), stop_saving_ ? 1 : 0);
        save_when_empty_ = false;
        return;
    }
    if (scene_limits::holds_save()) return;   // a leaver's talk or a scene: the game does not save meanwhile. Both have limits
    if (snapshot::busy() || backups_.busy() || travel_holds_joins() || !(have_local_ && ticks_ > 60)) {
        if (now_s_ - save_when_empty_s_ > kEmptySaveWaitSeconds) {
            NXLOG_W(kTag, "server: after %s a world save could not start within %.0f s (save busy %d, backup busy %d): given up, "
                          "%llu cell rows stay unsaved until the timed autosave", save_when_empty_why_.c_str(), kEmptySaveWaitSeconds,
                    snapshot::busy() ? 1 : 0, backups_.busy() ? 1 : 0,
                    static_cast<unsigned long long>(cell_rows_unsaved_));
            save_when_empty_ = false;
        }
        return;
    }
    NXLOG_I(kTag, "server: after %s (%.1f s): world save asked for %llu unsaved cell rows (last save %.0f s ago)",
            save_when_empty_why_.c_str(), now_s_ - save_when_empty_s_, static_cast<unsigned long long>(cell_rows_unsaved_),
            last_save_ok_s_ > 0 ? now_s_ - last_save_ok_s_ : -1.0);
    save_when_empty_ = false;
    empty_save_inflight_ = true;
    records::flush(now_s_, true, "a player left");
    player_data::flush(now_s_, true, "a player left");
    ask_world_save("a player left");
}

void Server::ask_world_save(const std::string& why) {
    const bool join = std::any_of(slots_.begin(), slots_.end(), [](const Slot& s) { return s.state == Slot::Connected && s.awaiting; });
    if (join) pause::set_players(1);   // before the ask: a paused world takes over the time it was empty first
    snapshot::ask(why, cell_rows_counted_, join);
}

void Server::on_world_saved(uint64_t mark) {
    const uint64_t before = cell_rows_unsaved_;
    cell_rows_covered_ = std::max(cell_rows_covered_, std::min(mark, cell_rows_counted_));
    cell_rows_unsaved_ = cell_rows_counted_ - cell_rows_covered_;
    if (before)
        NXLOG_I(kTag, "server: world save finished: %llu of the %llu cell rows changed since the last one were in it (asked at row %llu of %llu), "
                      "%llu changed after the ask stay unsaved",
                static_cast<unsigned long long>(before - cell_rows_unsaved_), static_cast<unsigned long long>(before),
                static_cast<unsigned long long>(mark), static_cast<unsigned long long>(cell_rows_counted_),
                static_cast<unsigned long long>(cell_rows_unsaved_));
    last_save_ok_s_ = now_s_;
    saves_failed_ = 0;
    save_wait_s_ = 0;
    if (!save_alarm_) return;
    save_alarm_ = false;
    NXLOG_I(kTag, "server: the world is saved again");   // the launcher looks for this text (world_server.rs)
    notes_.push_back("the world is saved again");
}

void Server::save_alarm_frame() {
    const bool stuck = scene_limits::stuck();
    const bool asked = snapshot::busy();
    if (asked && save_wait_s_ == 0) save_wait_s_ = now_s_;
    const bool waits = asked && now_s_ - save_wait_s_ > kAlarmWaitSeconds;
    if (stop_saving_ || (!stuck && !waits && saves_failed_ < kAlarmFailures) || (save_alarm_ && now_s_ - save_alarm_s_ < kAlarmAgainSeconds)) return;
    save_alarm_ = true;
    save_alarm_s_ = now_s_;
    proto::Cue cue;
    cue.kind = proto::CueKind::Banner;
    cue.id = layout::kLineSaveFailed;
    cue.text = "the server cannot save its world";
    const std::vector<uint8_t> body = proto::encode(cue);
    int told = 0;
    for (Slot& s : slots_)
        if (s.state == Slot::Connected && s.streaming && send_reliable(s, proto::Kind::Cue, body)) ++told;
    // The launcher looks for the start of this line (world_server.rs).
    NXLOG_E(kTag, "server: the world CANNOT be saved (%s; last save %.0f s ago, %d failed since); %d players told",
            stuck ? "a scene is stuck" : saves_failed_ >= kAlarmFailures ? "the saves fail"
                  : scene_limits::holds_save() ? "talks or scenes leave no moment for it" : "a save does not get done",
            last_save_ok_s_ > 0 ? now_s_ - last_save_ok_s_ : -1.0, saves_failed_, told);
    notes_.push_back(stuck ? "WARNING: the world can no longer be saved. Stop the server now and start it again: it goes on from the last save."
                     : saves_failed_ < kAlarmFailures ? "WARNING: a save has waited for minutes. If this goes on, stop the server and start it again: "
                                                          "it ends talks and scenes and saves the world first."
                           : "WARNING: the last saves failed. If this goes on, stop the server and start it again: it goes on from the last save.");
}

void Server::world_deltas() {
    // Take cells BEFORE draining tunnel+actions, then SEND tunnel replies BEFORE cells and actions:
    // if the game thread publishes (ResponseResourceUse, CellDelta) concurrently between the two takes,
    // either both arrive in this tick (reply sent first) or the reply goes out this tick and the cell
    // delta goes out next tick — a cell change can never overtake its own native tunnel response.
    // The fruit is taken first and sent last for the same reason.
    std::vector<items_sync::Outgoing> events = items_sync::take();
    habitat_sync::take(&events);
    proto::CellDelta cells;
    dirty::Corrections corrections;
    const bool has_cells = dirty::take(&cells, &corrections);
    actions::Out a;
    bool has_actions = false;
    std::vector<tunnel::Outgoing> tout;
    tunnel::drain_with_actions(&a, &has_actions, &tout);
    for (const tunnel::Outgoing& o : tout) {
        auto send_to = [&](int idx) {
            if (idx < 0 || idx >= static_cast<int>(slots_.size())) return;
            Slot& dst = slots_[idx];
            if (dst.state != Slot::Connected) return;
            ledger::Event le;
            le.slot = static_cast<unsigned>(idx);
            le.c2s = false;
            le.type = o.type_hash;
            le.epoch = o.epoch ? o.epoch : dst.ability.epoch;
            le.reply_to = o.reply_slot == idx ? o.reply_to : 0;
            le.bytes = static_cast<int>(o.payload.size());
            le.outcome = ledger::Outcome::Lost;
            if (!dst.streaming || !dst.ability.epoch || (o.epoch && o.epoch != dst.ability.epoch)) {
                le.why = o.epoch && dst.ability.epoch && o.epoch != dst.ability.epoch ? "the player's stream was renewed" : "the player's stream is not open";
                ledger::record(le);
                return;
            }
            proto::NativeTunnel pkt;
            pkt.session = session_;
            pkt.snapshot_id = dst.ability.snapshot_id;
            pkt.epoch = dst.ability.epoch;
            pkt.seq = ++dst.ability.tunnel_tx_seq;
            pkt.type_hash = o.type_hash;
            pkt.mode = o.mode;
            pkt.target = o.target;
            pkt.reply_to = le.reply_to;
            pkt.payload = o.payload;
            const std::vector<uint8_t> body = proto::encode(pkt);
            const bool sent = !body.empty() && send_reliable(dst, proto::Kind::NativeTunnel, body);
            le.seq = pkt.seq;
            if (!sent) {
                le.why = body.empty() ? "too large for the tunnel" : "the link refused it";
                ledger::record(le);
                return;
            }
            le.outcome = ledger::Outcome::Sent;
            ledger::answered(le, o.accepted < 0 ? std::nullopt : std::optional<bool>(o.accepted != 0));
        };
        if (o.target_slot == 0xff) {
            for (int idx = 0; idx < static_cast<int>(slots_.size()); ++idx) send_to(idx);
        } else {
            send_to(static_cast<int>(o.target_slot));
        }
    }
    if (has_cells) {
        cell_rows_counted_ += cells.rows.size();
        cell_rows_unsaved_ = cell_rows_counted_ - cell_rows_covered_;
        for (Slot& s : slots_) {
            if (s.state != Slot::Connected || !s.streaming) continue;
            send_cells(s, cells);
            NXLOG_I(kTag, "server: cell delta of %zu cells to %s", cells.rows.size(), s.name.c_str());
        }
    }
    // Corrections never count as unsaved world changes or enter replay.
    for (const auto& [seat, batch] : corrections) {
        const auto [idx, epoch] = seat;
        if (idx >= slots_.size()) continue;
        Slot& dst = slots_[idx];
        if (dst.state != Slot::Connected || !dst.streaming || dst.awaiting || dst.absent ||
            !dst.placed || !epoch || dst.ability.epoch != epoch) continue;
        send_cells(dst, batch);
        NXLOG_I(kTag, "server: corrected %zu native terrain targets for slot=%u", batch.rows.size(), idx);
    }
    auto send_event = [&](int slot, const proto::GameEvent& ev) {
        const std::vector<uint8_t> body = proto::encode(ev);
        for (int idx = 0; idx < static_cast<int>(slots_.size()); ++idx) {
            Slot& dst = slots_[idx];
            if ((slot >= 0 && slot != idx) || dst.state != Slot::Connected || !dst.streaming) continue;
            if (!send_reliable(dst, proto::Kind::GameEvent, body))
                NXLOG_W(kTag, "server: game event 0x%x row %u not sent to %s, the link refused it", ev.event, ev.row, dst.name.c_str());
        }
    };
    for (const items_sync::Outgoing& f : events) send_event(f.slot, f.msg);
    for (const party_sync::Outgoing& p : party_sync::take()) send_event(p.slot, p.msg);
    for (const stand_sync::Outgoing& t : stand_sync::take()) send_event(t.slot, t.msg);
    for (const bubble_sync::Outgoing& b : bubble_sync::take()) send_event(b.slot, b.msg);
    if (!has_actions) return;
    for (const actions::Refused& r : a.refusals) {
        if (r.slot >= slots_.size() || slots_[r.slot].state != Slot::Connected) continue;
        send_reliable(slots_[r.slot], proto::Kind::Refusal, proto::encode(r.refusal));
    }
    // Coalesce bag changes per slot to the latest authoritative commit in this drain so rapid back-to-back
    // pickups never transmit an intermediate bag record after a later tunnel response.
    std::vector<const actions::BagChange*> latest_bag(a.bags.empty() ? 0 : slots_.size());
    size_t away = 0, bags = 0;
    for (const actions::SaveMark& m : a.saves) {   // the bags as they were when the game took its copy, before later changes
        for (; away < m.away; ++away) records::set_bag(a.away[away].uuid, a.away[away].bag, a.away[away].why);
        for (; bags < m.bags; ++bags) {
            const actions::BagChange& b = a.bags[bags];
            records::set_bag(b.uuid, b.bag, b.why);
            if (!b.carried.empty()) records::set_carried(b.uuid, b.carried);
        }
        records::hold_bags();
        bags_held_ = m.save;
        held_s_ = now_s_;
    }
    if (!a.saves.empty()) keep_saved_bags();   // on disk already: this thread was held up for the whole save
    for (; away < a.away.size(); ++away) records::set_bag(a.away[away].uuid, a.away[away].bag, a.away[away].why);
    for (const actions::BagChange& b : a.bags) {
        if (!b.carried.empty()) records::set_carried(b.uuid, b.carried);   // its bag follows below, before the next save
        if (b.slot >= slots_.size() || slots_[b.slot].state == Slot::Free || slots_[b.slot].uuid != b.uuid) {
            records::set_bag(b.uuid, b.bag, b.why + ", its player has left the slot");
            continue;
        }
        latest_bag[b.slot] = &b;
    }
    for (size_t slot = 0; slot < latest_bag.size(); ++slot) {
        const actions::BagChange* b = latest_bag[slot];
        if (!b) continue;
        Slot& s = slots_[slot];
        records::set_bag(s.uuid, b->bag, b->why);
        if (s.state == Slot::Connected && s.streaming) send_record(s, b->bag, b->version, b->why.c_str());
    }
    for (Slot& s : slots_) {
        if (s.state != Slot::Connected || !s.streaming) continue;
        for (const auto& batch : a.items) {
            // An initial snapshot can include changes still waiting in the game thread's outbox.
            if (batch.revision <= s.item_snapshot) continue;
            for (const auto& d : batch.despawns) send_reliable(s, proto::Kind::EntityDespawn, proto::encode(d));
            for (const auto& e : batch.spawns) {
                const bool queued = send_reliable(s, proto::Kind::EntitySpawn, proto::encode(e));
                trace::event(static_cast<int>(&s - slots_.data()), "item spawn net=%u queued=%u", e.key, queued);
            }
            NXLOG_I(kTag, "server: %zu ground item spawns and %zu despawns to %s", batch.spawns.size(), batch.despawns.size(), s.name.c_str());
        }
    }
}

void Server::game_deltas() {
    std::vector<state_check::Out> checks = state_check::take();   // before the deltas, sent after them
    for (const regions::Out& o : regions::take()) {
        const std::vector<uint8_t> body = proto::encode(o.delta);
        size_t bytes = 0;
        for (const proto::FieldRun& r : o.delta.runs) bytes += r.bytes.size();
        int sent = 0;
        for (Slot& s : slots_) {
            const int slot = static_cast<int>(&s - slots_.data());
            if (s.state != Slot::Connected || !s.streaming || (o.slot >= 0 && o.slot != slot)) continue;
            if (send_reliable(s, proto::Kind::FieldDelta, body)) ++sent;
            if (o.slot >= 0)
                NXLOG_I(kTag, "server: field catch-up %u (%zu runs, %zu bytes) to %s", o.delta.seq, o.delta.runs.size(), bytes, s.name.c_str());
        }
        static uint64_t live = 0;   // main thread; a live delta goes out every scan with changes: the first 20 and then every 100th logged
        if (o.slot < 0 && (++live <= 20 || live % 100 == 0))
            NXLOG_I(kTag, "server: field delta %u (%zu runs, %zu bytes) to %d players (%llu live deltas so far)", o.delta.seq, o.delta.runs.size(), bytes,
                    sent, static_cast<unsigned long long>(live));
        else if (!sent)
            NXLOG_I(kTag, "server: field delta %u for slot %d (-1: everyone) had no receiver", o.delta.seq, o.slot);
    }
    for (const menu_ops::Answer& a : menu_ops::take()) {
        if (a.slot >= slots_.size() || slots_[a.slot].state != Slot::Connected || !slots_[a.slot].streaming) continue;
        send_reliable(slots_[a.slot], proto::Kind::IntentAnswer, proto::encode(a.msg));
    }
    for (const state_check::Out& o : checks) {
        if (o.slot >= slots_.size()) continue;
        Slot& s = slots_[o.slot];
        if (s.state == Slot::Connected && s.streaming && s.placed && !s.awaiting && !s.absent)
            send_reliable(s, proto::Kind::StateCheck, proto::encode(o.check));
    }
    for (const player_data::Send& p : player_data::take()) {
        if (p.slot >= slots_.size()) continue;
        Slot& s = slots_[p.slot];
        if (s.state != Slot::Connected || !s.streaming) {   // sent when its stream starts (resend)
            NXLOG_D(kTag, "server: player data of slot %u waits for its stream", p.slot);
            continue;
        }
        send_reliable(s, proto::Kind::PlayerData, proto::encode(p.data));
        NXLOG_I(kTag, "server: player data to %s: %u ability points", s.name.c_str(), unsigned(p.data.pp));
    }
}

}  // namespace nxrt::games::pkp::world::server
