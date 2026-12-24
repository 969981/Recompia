// SPDX-License-Identifier: GPL-3.0-or-later
// One ordered executor inbox. The executor mutex protects both the queue and the current seat bindings.
#pragma once
#include <algorithm>
#include <array>
#include <string>
#include <utility>
#include <vector>

#include "world/proto/pkp_world_proto.h"
#include "world/shared/pkp_world_players.h"

namespace nxrt::games::pkp::world::server::executor {

struct InputReq {
    int slot;
    proto::RawInput in;
    uint64_t generation;
};

class InputQueue {
    static constexpr size_t kMaxPendingPerSlot = 64;
    struct Binding {
        uint32_t session = 0, snapshot = 0;
        uint64_t generation = 0, id = 0;
        std::string uuid;  // authenticated server seat, never supplied by a command
        size_t selections = 0;
    };
    std::array<Binding, players::kSlots> bindings_{};
    uint64_t next_binding_ = 0;
    std::vector<InputReq> commands_;

public:
    void clear() {
        bindings_ = {};
        commands_.clear();
    }

    void leave(int slot) {
        bindings_[slot] = {};
        std::erase_if(commands_, [slot](const InputReq& command) {
            return command.slot == slot;
        });
    }

    void stage_down(bool was_ready) {
        if (was_ready) bindings_ = {};  // a fresh stream can bind while the next stage loads
        std::erase_if(commands_, [](const InputReq& command) {
            return proto::uses_ability_stream(command.in.button) || command.in.button == proto::RawButton::Inhale;
        });
    }

    // Ability work still queued or counted for a seat: logged where a stream is left or renewed so a discarded selection is visible.
    size_t ability_work(int slot) const {
        size_t n = bindings_[slot].selections;
        return n;
    }

    uint64_t bind(int slot, uint32_t session, uint32_t snapshot, uint64_t generation, const std::string& uuid) {
        if (bindings_[slot].selections) {
            std::erase_if(commands_, [slot](const InputReq& command) {
                return command.slot == slot && proto::uses_ability_stream(command.in.button);
            });
        }
        bindings_[slot] = {session, snapshot, generation, ++next_binding_, uuid};
        return bindings_[slot].id;
    }

    const char* push(InputReq req) {
        if (proto::uses_ability_stream(req.in.button)) {
            auto& seat = bindings_[req.slot];
            if (!seat.id || seat.id != req.in.epoch || seat.generation != req.generation) return "stale ability stream";
            auto& count = seat.selections;
            if (count >= kMaxPendingPerSlot) return "ability input queue full";
            ++count;
        }
        commands_.emplace_back(std::move(req));
        return nullptr;
    }

    void drain(std::vector<InputReq>& out) { out.swap(commands_); }

    // Drained work still counts against the seat limit. Never debit a replacement seat.
    std::string consume(const InputReq& req, uint64_t generation) {
        auto& seat = bindings_[req.slot];
        auto& count = seat.selections;
        if (req.generation != generation || seat.generation != generation || seat.id != req.in.epoch || !count)
            return {};
        --count;
        return seat.uuid;
    }
};

}  // namespace nxrt::games::pkp::world::server::executor
