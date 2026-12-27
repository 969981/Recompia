// SPDX-License-Identifier: GPL-3.0-or-later
// Test bridge: the world's quest records and raw save bytes, to bring a test world to a quest (pkp_test_bridge_probes.h). Runs on the game
// thread. The changes go through the game's own functions, and the quest tick does the rest as in play: "quest.met" only says that the
// condition of a waiting quest holds, so its effects, contents and follow-ups are the game's.
#include <algorithm>
#include <cstdint>
#include <string>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "test/pkp_test_bridge.h"
#include "test/pkp_test_bridge_probes.h"
#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::test_bridge {
namespace {

namespace L = layout;
using world::proto::kTag;

struct List {
    const char* name;
    uint64_t at, stride;
};
constexpr List kLists[] = {{"to_start", L::kQuestsToStart, 2}, {"timed", L::kQuestsTimed, 8}, {"to_end", L::kQuestsToEnd, 2}};
constexpr int64_t kReadMost = 4096;

uint64_t save_root(uint64_t base) {
    const uint64_t root = guest::deref(base + L::kSaveRoot);
    return root && guest::ok(root, L::kQuestWordsEnd) ? root : 0;
}

// The quest tick's three lists.
uint64_t pump(uint64_t base) {
    const uint64_t gm = guest::deref(base + L::kGameState), at = gm ? gm + L::kGmStoryPumpOff : 0;
    return at && guest::ok(at, L::kQuestsToEnd + 4 + 2 * L::kQuestListMost) ? at : 0;
}

uint32_t in_list(uint64_t lists, const List& l) { return std::min(guest::rd<uint32_t>(lists + l.at), L::kQuestListMost); }
uint32_t id_at(uint64_t lists, const List& l, uint32_t i) { return guest::rd<uint16_t>(lists + l.at + 4 + i * l.stride); }

const char* list_of(uint64_t lists, uint32_t id) {
    for (const List& l : kLists)
        for (uint32_t i = 0; i < in_list(lists, l); ++i)
            if (id_at(lists, l, i) == id) return l.name;
    return "";
}

std::string quest_json(uint64_t root, uint64_t lists, uint32_t id) {
    const uint16_t word = guest::rd<uint16_t>(root + L::quest_word(id));
    return "{\"id\":" + std::to_string(id) + ",\"state\":" + std::to_string(word & 0xff) + ",\"met\":" + b2s(word >> 8 & 1) + ",\"list\":\"" +
           list_of(lists, id) + "\"}";
}

// Every quest the lists have, and with `all` every one that is past its first state.
std::string list_json(uint64_t root, uint64_t lists, bool all) {
    std::string out = "{";
    for (const List& l : kLists) {
        out += std::string("\"") + l.name + "\":[";
        for (uint32_t i = 0; i < in_list(lists, l); ++i) out += (i ? "," : "") + quest_json(root, lists, id_at(lists, l, i));
        out += "],";
    }
    out += "\"states\":{";
    bool first = true;
    for (uint32_t id = 1; all && id <= L::kQuestWordCount; ++id) {
        const unsigned state = guest::rd<uint8_t>(root + L::quest_word(id));
        if (state < 2) continue;
        out += (first ? "\"" : ",\"") + std::to_string(id) + "\":" + std::to_string(state);
        first = false;
    }
    return out + "}}";
}

std::string save_bytes(uint64_t at, int64_t count) {
    static const char kHex[] = "0123456789abcdef";
    std::string out;
    for (int64_t i = 0; i < count; ++i) {
        const uint8_t b = guest::rd<uint8_t>(at + i);
        out += {kHex[b >> 4], kHex[b & 15]};
    }
    return out;
}

// One change to quest id; what is wrong with it, or "".
std::string change(::Ctx* c, uint64_t base, uint64_t root, uint64_t lists, const std::string& method, uint32_t id, int64_t state) {
    const uint64_t story = root + L::kSaveStory;
    const std::string list = list_of(lists, id);
    if (method == "quest.met") {
        if (list.empty()) return "the quest tick does not wait for this quest (quest.start puts it there)";
        guest::call(c, base + L::kQuestMetSet, story, id, 1);
        return "";
    }
    if (method == "quest.start") {   // 2: waits for its time; 3: open, with what its opening does
        if (!list.empty()) return "already in the list " + list + " (quest.met moves it on)";
        if (state != 2 && state != 3) return "state: 2 (timed) or 3 (open)";
        guest::call(c, base + (state == 2 ? L::kQuestStart : L::kQuestOpen), lists, id);
        return "";
    }
    if (state < 1 || state > 4) return "state: 1 to 4";
    guest::call(c, base + L::kQuestStateSet, story, id, static_cast<uint64_t>(state));   // quest.state: the record alone; the lists are made at the next area load
    return "";
}

}  // namespace

bool dispatch_quests(::Ctx* c, uint64_t base, const Role& role, const std::string& method, const std::string& line, bool* ok_out,
                     std::string* reply_out) {
    const bool changes = method == "quest.met" || method == "quest.start" || method == "quest.state";
    if (!changes && method != "quest.list" && method != "quest.get" && method != "save.read" && method != "own") return false;
    *ok_out = false;
    const uint64_t root = save_root(base), lists = pump(base);
    if (!root || !lists) {
        *reply_out = "no world is loaded";
        return true;
    }
    int64_t id = 0, state = 3;
    field_int(line, "quest", &id);   // "id" is the request's own
    field_int(line, "state", &state);
    if (method == "own") {   // the values of this game's save that are one player's own: the strafe camera and what meals gave
        const uint64_t meal = root + L::kSaveSkills + L::kSkillMeal;
        if (!L::kStrafeBit || !guest::ok(meal, L::kSkillMealBytes) || !guest::ok(root + L::kStrafeWord, 1)) {
            *reply_out = "the save is not readable";
            return true;
        }
        *reply_out = std::string("{\"strafe\":") + b2s((guest::rd<uint8_t>(root + L::kStrafeWord) & L::kStrafeBit) != 0) +
                     ",\"meal\":\"" + save_bytes(meal, L::kSkillMealBytes) + "\"}";
    } else if (method == "save.read") {
        int64_t offset = -1, count = 0;
        if (!field_int(line, "offset", &offset) || !field_int(line, "count", &count) || offset < 0 || count < 1 || count > kReadMost ||
            offset + count > static_cast<int64_t>(L::kSaveRootSize) || !guest::ok(root + offset, static_cast<size_t>(count))) {
            *reply_out = "save.read requires offset (from the save root) and count 1..4096 inside it";
            return true;
        }
        *reply_out = "{\"hex\":\"" + save_bytes(root + offset, count) + "\"}";
    } else if (method == "quest.list") {
        bool all = false;
        field_bool(line, "all", &all);
        *reply_out = list_json(root, lists, all);
    } else if (id < 1 || id > L::kQuestWordCount) {
        *reply_out = method + " requires quest 1.." + std::to_string(L::kQuestWordCount);
        return true;
    } else {
        if (changes) {
            const std::string wrong = !role.allow_world_mut ? "quests are the server's" : !stage_is_up(base) ? "no area is up"
                                                                                       : change(c, base, root, lists, method, static_cast<uint32_t>(id), state);
            if (!wrong.empty()) {
                *reply_out = wrong;
                return true;
            }
        }
        *reply_out = quest_json(root, lists, static_cast<uint32_t>(id));
        if (changes) NXLOG_I(kTag, "Test bridge %s: %s", method.c_str(), reply_out->c_str());
    }
    *ok_out = true;
    return true;
}

}  // namespace nxrt::games::pkp::test_bridge
