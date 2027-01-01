// SPDX-License-Identifier: GPL-3.0-or-later
// Test bridge: brings a test world to a step that cannot be reached quickly by playing (pkp_test_bridge_probes.h). The step under test itself
// is never done here: a find is still dug out and a camera still turned by the player. What only the server can do is in
// pkp_test_bridge_server.cpp, behind Role::server_stage. Runs on the game thread.
#include <cmath>
#include <cstdint>
#include <cstdio>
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

struct Buried {
    uint64_t list = 0, save = 0;   // the running list and the save's; entry i of one is entry i of the other
};

bool buried(uint64_t base, Buried* b) {
    const uint64_t dug = L::kBuriedDayStep ? guest::deref(base + L::kDigSpotRoot) : 0, root = guest::deref(base + L::kSaveRoot);
    if (!dug || !root) return false;
    *b = {dug + L::kDigSpotManager, root + L::kRelicSave};
    return guest::ok(b->list, L::kRelicCount * L::kRelicSize) && guest::ok(b->save, L::kRelicSaveEnd - L::kRelicSave);
}

bool buried_open(::Ctx* c, uint64_t base) { return guest::call(c, base + L::kFlagTest, L::kUnlockBuried, 0, 0, 0, 0, guest::scratch(c)) & 1; }

std::string entry_json(const Buried& b, uint32_t i) {
    const uint64_t at = b.list + i * L::kRelicSize;
    std::string out = "{\"row\":" + std::to_string(i);
    const char* const axis[] = {"x", "y", "z"};
    for (unsigned k = 0; k < 3; ++k) out += std::string(",\"") + axis[k] + "\":" + std::to_string(guest::rd<int16_t>(at + L::kRelicCell + 2 * k));
    return out + ",\"relic\":" + b2s(guest::rd<uint8_t>(at + L::kRelicRare) != 0) + ",\"loosened\":" + b2s(guest::rd<uint8_t>(at + L::kRelicStarted) != 0) +
           ",\"glows\":" + b2s(guest::rd<uint16_t>(at + L::kRelicGlow) < L::kGlowNone) + "}";
}

std::string list_json(::Ctx* c, uint64_t base, const Buried& b) {
    std::string out = std::string("{\"open\":") + b2s(buried_open(c, base)) + ",\"entries\":[";
    bool first = true;
    for (uint32_t i = 0; i < L::kRelicCount; ++i) {
        if (!guest::rd<uint8_t>(b.list + i * L::kRelicSize + L::kRelicValid)) continue;
        out += (first ? "" : ",") + entry_json(b, i);
        first = false;
    }
    return out + "]}";
}

// A find in one cell. It goes into the save, and the game's step at a new day does the rest: it makes the list again from what the save has
// and tells the players. The step makes no finds of its own while the save has one. What is wrong, or "" and the entry in *out.
// Bridge: the game itself chooses its cells at random and gives relics only after others were found, so no call of its own places one here.
std::string put(::Ctx* c, uint64_t base, const Buried& b, const int64_t cell[3], bool relic, std::string* out) {
    if (!buried_open(c, base)) return "this world has no buried finds yet (console: abilities set " + std::to_string(L::kUnlockBuried) + ")";
    uint32_t row = L::kRelicCount;
    for (uint32_t i = L::kRelicCount; i-- > 0;) {
        const uint64_t at = b.save + L::kRelicSaveCell + i * 8;
        bool free = true, same = true;
        for (unsigned k = 0; k < 3; ++k) {
            const int16_t v = guest::rd<int16_t>(at + 2 * k);
            free &= v == 0;
            same &= v == cell[k];
        }
        if (same) return "this cell has a find already";
        if (free) row = i;
    }
    if (row == L::kRelicCount) return "no entry is free";
    const auto write = [&](bool set) {
        for (unsigned k = 0; k < 3; ++k) guest::wr<int16_t>(b.save + L::kRelicSaveCell + row * 8 + 2 * k, set ? static_cast<int16_t>(cell[k]) : 0);
        guest::call(c, base + L::kBuriedRelicSet, b.save, row, set && relic, 0, 0, guest::scratch(c));
    };
    write(true);
    guest::call(c, base + L::kBuriedDayStep, b.list, 0, 0, 0, 0, guest::scratch(c, 0x200));
    if (!guest::rd<uint8_t>(b.list + row * L::kRelicSize + L::kRelicValid)) {
        write(false);
        return "the game keeps no find in this cell (it takes a natural block of a loaded part)";
    }
    *out = entry_json(b, row);
    return "";
}

// Where the camera stands and looks, and the angles camera.set changes.
bool camera_json(uint64_t base, std::string* out) {
    const uint64_t views = guest::deref(base + L::kRenderViewMgr);
    const uint64_t view = views && guest::ok(views + L::kRenderViewBase, 8) ? guest::rd<uint64_t>(views + L::kRenderViewBase) : 0;
    const uint64_t cameras = guest::deref(guest::deref(base + L::kGotCameraMgr)), cam = cameras ? cameras + L::kCamMgrFollow0 : 0;
    if (!view || !cam || !guest::ok(view + L::kViewEye, L::kViewLookAt - L::kViewEye + 12) || !guest::ok(cam, L::kCamOffSnap + 1)) return false;
    float eye[3], dir[3], len = 0;
    for (unsigned k = 0; k < 3; ++k) {
        eye[k] = guest::rd<float>(view + L::kViewEye + 4 * k);
        dir[k] = guest::rd<float>(view + L::kViewLookAt + 4 * k) - eye[k];
        len += dir[k] * dir[k];
    }
    len = std::sqrt(len);
    if (!(len > 1e-4f)) return false;
    char buf[256];
    std::snprintf(buf, sizeof buf, "{\"eye\":[%.2f,%.2f,%.2f],\"dir\":[%.5f,%.5f,%.5f],\"yaw\":%.4f,\"pitch\":%.4f}", eye[0], eye[1], eye[2],
                  dir[0] / len, dir[1] / len, dir[2] / len, guest::rd<float>(cam + L::kCamOffYaw), guest::rd<float>(cam + L::kCamOffPitch));
    *out = buf;
    return true;
}

}  // namespace

bool dispatch_staging(::Ctx* c, uint64_t base, const Role& role, const std::string& method, const std::string& line, bool* ok_out,
                      std::string* reply_out) {
    if (method == "camera.get") {
        *ok_out = camera_json(base, reply_out);
        if (!*ok_out) *reply_out = "this program has no camera now";
        return true;
    }
    if (method == "buried.list" || method == "buried.put") {
        *ok_out = false;
        Buried b;
        if (!stage_is_up(base) || !buried(base, &b)) {
            *reply_out = "no area is up, or this game version has no such list";
            return true;
        }
        if (method == "buried.list") {
            *reply_out = list_json(c, base, b);
            *ok_out = true;
            return true;
        }
        int64_t cell[3] = {};
        bool relic = false;
        field_bool(line, "relic", &relic);
        std::string wrong;
        if (!role.allow_world_mut) wrong = "finds are the server's";
        else if (!field_int(line, "x", &cell[0]) || !field_int(line, "y", &cell[1]) || !field_int(line, "z", &cell[2]) || cell[0] < 1 ||
                 cell[0] > 2047 || cell[1] < 1 || cell[1] > 127 || cell[2] < 1 || cell[2] > 2047)
            wrong = "buried.put requires the cell x 1..2047, y 1..127, z 1..2047";
        else wrong = put(c, base, b, cell, relic, reply_out);
        *ok_out = wrong.empty();
        if (!*ok_out) *reply_out = wrong;
        NXLOG_I(kTag, "Test bridge buried.put: %s", reply_out->c_str());
        return true;
    }
    if (method != "story.about" && method != "story.scene" && method != "story.event" && method != "story.point" && method != "recipe.learn" &&
        method != "dream.start")
        return false;
    *ok_out = false;
    if (!role.server_stage) *reply_out = method + " is for the server";
    else if (!stage_is_up(base)) *reply_out = "no area is up";
    else *ok_out = role.server_stage(c, base, method, line, reply_out);
    if (role.server_stage) NXLOG_I(kTag, "Test bridge %s: %s%s", method.c_str(), *ok_out ? "" : "refused: ", reply_out->c_str());
    return true;
}

}  // namespace nxrt::games::pkp::test_bridge
