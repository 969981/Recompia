// SPDX-License-Identifier: GPL-3.0-or-later
// Recent network activity for the existing rotating log and gather-logs bundle.
#include "world/shared/pkp_world_trace.h"

#include <array>
#include <cstdarg>
#include <cstdio>
#include <mutex>
#include "nxrt/log.h"
#include "core/pkp_guest.h"
#include "core/pkp_layout.h"

namespace nxrt::games::pkp::world::trace {
namespace {
constexpr double kSeconds = 30;
struct Entry {
    double at;
    char text[224];
};
struct History {
    uint32_t session = 0;
    unsigned player = 0;
    size_t total = 0;
    double overwritten = -kSeconds;
    std::array<Entry, 256> entries{};
};
struct Channel {
    std::mutex mutex;
    History history;
};
Channel* channel(int slot) {
    static std::array<Channel, 5> channels; // client plus four PM slots
    if (slot < client || slot >= static_cast<int>(channels.size()) - 1) return nullptr;
    return &channels[slot + 1];
}
}  // namespace

void begin(int slot, uint32_t session, unsigned player) {
    auto* ch = channel(slot);
    if (!ch) return;
    std::lock_guard<std::mutex> lock(ch->mutex);
    auto& h = ch->history;
    h.session = session;
    h.player = player;
    h.total = 0;
    h.overwritten = -kSeconds;
}

static void record(int slot, bool live, const char* format, va_list args) {
    auto* ch = channel(slot);
    if (!ch || !nxrt::log_enabled(LogLevel::Error)) return;
    Entry e{};
    std::vsnprintf(e.text, sizeof e.text, format, args);
    std::unique_lock<std::mutex> lock(ch->mutex);
    auto& h = ch->history;
    e.at = nxrt::log_elapsed();
    Entry& dest = h.entries[h.total % h.entries.size()];
    if (h.total >= h.entries.size()) h.overwritten = dest.at;
    dest = e;
    ++h.total;
    const unsigned player = h.player;
    const uint32_t session = h.session;
    lock.unlock();
    if (live) NXLOG_I(proto::kTag, "activity session=%08x slot=%u side=%s %s",
                      session, player, slot == client ? "client" : "server", e.text);
}

void event(int slot, const char* format, ...) {
    va_list args;
    va_start(args, format);
    record(slot, false, format, args);
    va_end(args);
}

void activity(int slot, const char* format, ...) {
    va_list args;
    va_start(args, format);
    record(slot, true, format, args);
    va_end(args);
}

void command(int slot, const char* phase, const proto::Intent& in) {
    const auto* name = proto::intent_name(in.type);
    if (in.type == proto::IntentType::Break || in.type == proto::IntentType::BreakPart) {
        activity(slot, "%s seq=%u %s cell=(%d,%d,%d)", phase, in.seq, name,
              int(int32_t(in.regs[1])), int(int32_t(in.regs[2])), int(int32_t(in.regs[3])));
    } else if (in.type == proto::IntentType::Place) {
        activity(slot, "%s seq=%u %s cell=(%d,%d,%d) block=%04x regs5=%02x packet_upper=%02x packet_flag=%02x packet_rotation=%02x slot_arg=%u",
                 phase, in.seq, name, in.cell[0], in.cell[1], in.cell[2], in.block, unsigned(in.regs[5] & 255), in.upper, in.flag,
                 in.desc[0x10], in.item);
    } else if (in.type == proto::IntentType::AddPart) {
        auto word = [&](int i) { return in.part_rec[i] | (in.part_rec[i + 1] << 8); };
        activity(slot, "%s seq=%u %s cell=(%d,%d,%d) part=%d direction=%u slot_arg=%u", phase, in.seq, name,
                 int(int16_t(word(2))), word(4), int(int16_t(word(6))), word(0), in.part_rec[10], in.item);
    } else if (in.type == proto::IntentType::Drop) {
        activity(slot, "%s seq=%u %s bar=%u item=%x count=%u", phase, in.seq, name, in.bar, in.item, in.count);
    } else if (in.type == proto::IntentType::PickUpPart) {
        activity(slot, "%s seq=%u %s cell=(%d,%d,%d) part=%u", phase, in.seq, name, in.cell[0], in.cell[1], in.cell[2], in.block);
    } else {
        activity(slot, "%s seq=%u %s", phase, in.seq, name);
    }
}

void command(int slot, const char* phase, const proto::RawInput& in) {
    activity(slot, "%s seq=%u button=%s arg=%u bar=%u", phase, in.seq, proto::raw_button_name(in.button), in.arg, in.bar_slot);
}

void timeline_target(int slot, uint64_t action, int acting_slot, uint64_t execution) {
    const auto cell = action + layout::kTimelineTarget;
    const bool leaf = execution == layout::kLeafExecution;
    if (!action || !guest::ok(cell, leaf ? 7 : 6)) return;
    const auto x = guest::rd<int16_t>(cell);
    const auto y = guest::rd<uint8_t>(cell + 2);
    const auto z = guest::rd<int16_t>(cell + 4);
    if (leaf)
        activity(slot, "leafage execution acting=%d cell=(%d,%u,%d) mode=%u", acting_slot, x, y, z,
                 guest::rd<uint8_t>(cell + 6));
    else
        activity(slot, "water execution acting=%d cell=(%d,%u,%d)", acting_slot, x, y, z);
}

void report(int slot, const char* reason) {
    auto* ch = channel(slot);
    if (!ch || !nxrt::log_enabled(LogLevel::Error)) return;
    // A wall fault must never wait on a game or network thread. Release before logging.
    std::unique_lock<std::mutex> lock(ch->mutex, std::try_to_lock);
    if (!lock) {
        NXLOG_E(proto::kTag, "incident %s: history busy", reason);
        return;
    }
    // Not on the stack: outside Windows a wall fault runs on the small stack of a signal handler, and this copy went past its end.
    static std::mutex copy_mutex;
    static History h;
    std::unique_lock<std::mutex> copy_lock(copy_mutex, std::try_to_lock);
    if (!copy_lock) {
        NXLOG_E(proto::kTag, "incident %s: another one is being written", reason);
        return;
    }
    h = ch->history;
    lock.unlock();
    const double cutoff = nxrt::log_elapsed() - kSeconds;
    const size_t capacity = h.entries.size();
    const auto level = slot == client ? LogLevel::Error : LogLevel::Warn;
    nxrt::logf(level, proto::kTag, "incident %s session=%08x slot=%u side=%s window=30s truncated=%u",
               reason, h.session, h.player, slot == client ? "client" : "server", h.overwritten >= cutoff);
    for (size_t i = h.total > capacity ? h.total - capacity : 0; i < h.total; ++i) {
        const Entry& e = h.entries[i % capacity];
        if (e.at >= cutoff) nxrt::logf(level, proto::kTag, "incident slot=%u at=%.6f %s", h.player, e.at, e.text);
    }
    nxrt::log_flush();
}
}  // namespace nxrt::games::pkp::world::trace
