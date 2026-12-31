// SPDX-License-Identifier: GPL-3.0-or-later
// Game layer: a photo's details (pkp_photo_details.h).
//
// "In the picture": the game's own test for its photo requests (3.0.0 0x28283c) takes every resident inside the view, also one behind a
// wall or a speck on the horizon. Here a creature also has to be large enough to be seen, and some of it in front of what the picture
// shows there: points on its body against the scene's depth. Without the depth no block may be between the camera and it (a walk over the
// block grid, as the camera aim does; houses and trees are not in that grid, and glass is).
#include "render/pkp_photo_details.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <string_view>
#include <thread>

#include "core/pkp_cells.h"
#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "core/pkp_tables.h"

namespace nxrt::games::pkp::photo_details {
namespace {

namespace L = layout;
namespace vp = view_projection;

// Where the text tables are: a row for each number.
constexpr uint64_t kCreatureNames = 0x1f28;   // by data id (3.0.0 0xb14e48)
constexpr uint64_t kAreaNameTable = 0x21d8;   // by stage (3.0.0 0xb1947c)
constexpr uint64_t kCharaDataId = 0x24;                     // CharacterStatus: u16, the data id
constexpr size_t kNameMax = 96, kMost = 24;                 // a name's bytes; creatures kept
constexpr float kCell = 100.f, kOrigin = 102400.f;          // world units per cell; x and z start this far below 0
constexpr float kBody = 110.f;                              // how much nearer than its middle a creature's own surface can be; a wall is a cell thick, so farther
constexpr float kHead = 30.f;                               // how much farther its surface above a cell's height can be
constexpr float kSmallest = 0.02f;                          // of the picture's height: what one cell's height must fill at the creature

void quote(std::string& out, std::string_view s) {
    out += '"';
    for (const char ch : s) {
        if (ch == '"' || ch == '\\') out += '\\';
        if (static_cast<unsigned char>(ch) >= 0x20) out += ch;
    }
    out += '"';
}

// The game's text without its marks: <text:reading> is the text, any other <mark> is nothing.
std::string plain(std::string_view s) {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '<') { out += s[i]; continue; }
        const size_t end = s.find('>', i);
        if (end == std::string_view::npos) break;
        const std::string_view mark = s.substr(i + 1, end - i - 1);
        if (const size_t colon = mark.find(':'); colon != std::string_view::npos) out += mark.substr(0, colon);
        i = end;
    }
    return out;
}

std::string text_at(uint64_t at, size_t most) {
    char b[kNameMax] = {};
    most = std::min(most, sizeof b);
    for (size_t n = 0; n < most; ++n)   // byte by byte: a text can end right before unmapped memory
        if (!guest::read(at + n, b[n]) || !b[n]) return std::string(b, n);
    return {};
}

std::string name_of(::Ctx* c, uint64_t base, uint64_t table, uint32_t id) {
    const uint64_t row = tables::row(c, base, table, id);
    const uint64_t rec = row ? guest::deref(row + 8) : 0;
    int32_t at = 0;
    if (!rec || !guest::read(rec, at)) return {};
    return plain(text_at(rec + static_cast<int64_t>(at), kNameMax));
}

int cell(float v) { return static_cast<int>(std::floor(v / kCell)); }

// No solid block between the two points, their own cells left out.
bool clear(uint64_t base, const float from[3], const float to[3]) {
    float o[3] = {from[0] + kOrigin, from[1], from[2] + kOrigin}, t[3], step[3];
    int at[3], end[3], dir[3], left = 0;
    for (int i = 0; i < 3; ++i) {
        const float target = to[i] + (i == 1 ? 0.f : kOrigin), d = target - o[i];
        at[i] = cell(o[i]);
        end[i] = cell(target);
        dir[i] = d > 0.f ? 1 : -1;
        left += std::abs(end[i] - at[i]);
        step[i] = std::fabs(d) > 1e-3f ? kCell / std::fabs(d) : 1e30f;
        t[i] = std::fabs(d) > 1e-3f ? (d > 0.f ? static_cast<float>(at[i] + 1) * kCell - o[i] : o[i] - static_cast<float>(at[i]) * kCell) / std::fabs(d) : 1e30f;
    }
    for (; left > 1 && left < 1024; --left) {
        const int i = t[0] <= t[1] && t[0] <= t[2] ? 0 : t[1] <= t[2] ? 1 : 2;
        at[i] += dir[i];
        t[i] += step[i];
        if (at[0] == end[0] && at[1] == end[1] && at[2] == end[2]) return true;
        if (cells::solid(base, at[0], at[1], at[2])) return false;
    }
    return left <= 1;
}

// Large enough, and a point of its body inside the view.
bool in_view(const vp::View& v, const float feet[3]) {
    const float top[3] = {feet[0], feet[1] + kCell, feet[2]};
    const vp::Clip a = vp::to_clip(v, feet), b = vp::to_clip(v, top);
    if (a.w <= vp::kNear || b.w <= vp::kNear || std::fabs(b.y / b.w - a.y / a.w) * 0.5f < kSmallest) return false;
    return (std::fabs(a.x) < a.w && std::fabs(a.y) < a.w) || (std::fabs(b.x) < b.w && std::fabs(b.y) < b.w);
}

std::vector<Creature> creatures(::Ctx* c, uint64_t base, const vp::View& v) {
    std::vector<Creature> out;
    const uint64_t pm = guest::deref(base + L::kPlayerManager), stage = guest::deref(guest::deref(base + L::kCharaStatusRoot));
    for (uint32_t i = 0; pm && stage && i < L::kManagerKind2Count; ++i) {
        const uint64_t a = guest::deref(pm + L::kManagerKind2 + 8ull * i);
        uint32_t chara = 0;
        uint16_t hidden = 0;
        uint8_t model = 0, draw = 0;
        Creature n;
        if (!a || !guest::read(a + L::kResidentChara, chara) || chara >= L::kCharaCount || !guest::read(a + L::kPlayerInitMode, hidden) || hidden ||
            !guest::read(a + L::kActorModelFlag, model) || !model || !guest::read(a + L::kActorDrawFlag, draw) || !draw || !guest::read(a + L::kPosition, n.feet, sizeof n.feet) ||
            !guest::read(stage + L::kCharaStatus + uint64_t{chara} * L::kCharaStatusStride + kCharaDataId, n.id) || !n.id || !std::isfinite(n.feet[0] + n.feet[1] + n.feet[2]) ||
            !in_view(v, n.feet))
            continue;
        const float body[3] = {n.feet[0], n.feet[1] + 50.f, n.feet[2]};
        n.name = name_of(c, base, kCreatureNames, n.id);
        n.away = std::hypot(n.feet[0] - v.eye[0], n.feet[1] - v.eye[1], n.feet[2] - v.eye[2]);
        n.clear = clear(base, v.eye, body);
        if (!n.name.empty()) out.push_back(std::move(n));
    }
    std::sort(out.begin(), out.end(), [](const Creature& a, const Creature& b) { return a.away < b.away; });
    return out;
}

// How far (clip w) the scene is at each point of the picture: z / w = A + B / w for any projection.
struct Distance {
    const scene_depth::Picture* p = nullptr;
    float a = 0, b = 0;
    Distance(const Shot& s) {
        const vp::View& v = s.view;
        if (!v.matrix || !s.depth || !s.depth->ready.load(std::memory_order_acquire)) return;
        const auto& m = v.vp;   // from the matrix itself: far from the world's origin two sampled points lose too much
        a = (m[2] * m[3] + m[6] * m[7] + m[10] * m[11]) / (m[3] * m[3] + m[7] * m[7] + m[11] * m[11]);
        b = m[14] - a * m[15];
        if (std::isfinite(a) && std::isfinite(b) && b != 0.f) p = s.depth.get();
    }
    float at(float u, float down) const {
        const uint32_t x = std::min(static_cast<uint32_t>(u * static_cast<float>(p->width)), p->width - 1), y = std::min(static_cast<uint32_t>(down * static_cast<float>(p->height)), p->height - 1);
        const float w = b / (p->z[size_t{y} * p->width + x] - a);
        return w > 0.f ? w : 1e9f;
    }
};

// Two of the points over its body are open. Higher than any creature is sure to be, only its own surface counts, not the air over a small one.
bool seen(const Shot& s, const Distance& scene, const Creature& n) {
    if (!scene.p) return n.clear;
    const vp::View& v = s.view;
    float side[3] = {v.look[2] - v.eye[2], 0, v.eye[0] - v.look[0]};
    const float len = std::max(std::hypot(side[0], side[2]), 1e-3f);
    int open = 0;
    for (const float up : {15.f, 35.f, 55.f, 75.f, 110.f, 150.f})
        for (const float off : {-25.f, 0.f, 25.f}) {
            const float p[3] = {n.feet[0] + side[0] / len * off, n.feet[1] + up, n.feet[2] + side[2] / len * off};
            const vp::Clip c = vp::to_clip(v, p);
            float x, y;
            vp::to_picture(v, c, 1.f, 1.f, &x, &y);
            if (c.w <= vp::kNear || x < 0.f || x >= 1.f || y < 0.f || y >= 1.f) continue;
            const float d = scene.at(x, y) - c.w;
            if (d >= -kBody && (up < kCell || d <= kHead)) ++open;
        }
    return open >= 2;
}

}  // namespace

Shot read(::Ctx* c, uint64_t base) {
    Shot shot;
    std::string& out = shot.facts;
    const auto key = [&](const char* name) -> std::string& { return out += (out.empty() ? "\"" : ",\"") + std::string(name) + "\":"; };
    const auto number = [&](const char* name, double v) { if (std::isfinite(v) && v >= 0 && v < 1e15) key(name) += std::to_string(static_cast<int64_t>(v)); };

    const vp::View& v = shot.view = vp::capture(base, 0);
    if (v.valid) {
        shot.creatures = creatures(c, base, v);
        if (!shot.creatures.empty()) shot.depth = scene_depth::request();
    }
    if (const uint64_t player = guest::deref(guest::deref(base + L::kPlayerManager) + L::kManagerPlayer)) {
        float p[3];
        if (guest::read(player + L::kPosition, p, sizeof p) && std::isfinite(p[0] + p[1] + p[2]))
            key("at") += "[" + std::to_string(cell(p[0] + kOrigin)) + "," + std::to_string(cell(p[1])) + "," + std::to_string(cell(p[2] + kOrigin)) + "]";
    }
    const uint64_t root = guest::deref(base + L::kSaveRoot), state = guest::deref(base + L::kGameState);
    if (uint8_t stage = 0; state && guest::read(state + L::kStateStage, stage) && stage && stage < L::kAreaStages) {
        if (const std::string name = name_of(c, base, kAreaNameTable, stage); !name.empty()) {
            key("area") += "[" + std::to_string(stage) + ",";
            quote(out, name);
            out += ']';
        }
        // On a visit the save holds the player's own areas, not the ones in the picture.
        uint8_t session = 0;
        const bool home = guest::read(state + L::kStateSession, session) && !(session & L::kSessionVisitor);
        if constexpr (L::kAreaNames != 0) {
            if (const std::string own = root && home ? text_at(root + L::kAreaNames + stage * L::kAreaNameStride, L::kAreaNameBytes) : ""; !own.empty()) quote(key("town"), own);
        }
        if (uint8_t level = 0; root && home && guest::read(root + (stage == L::kCloudStage ? L::kSaveCloudLevel : L::kSaveAreaLevel + stage), level) && level) number("level", level);
    }
    if (root) {
        uint32_t days = 0, coins = 0;
        uint8_t weather = 0;
        double played = 0;
        if (guest::read(root + L::kElapsedDays, days)) number("day", days);
        if (guest::read(root + L::kWeatherId, weather) && weather) number("weather", weather);
        if (guest::read(root + L::kSavePlayTime, played)) number("played", played);
        if (guest::read(root + L::kSaveMoney, coins)) number("coins", coins);
        for (uint32_t i = 0; i < L::kPlayerNameLangs; ++i)
            if (const std::string name = text_at(root + L::kPlayerNameRaw + i * L::kPlayerNameRawStride, L::kPlayerNameRawStride); !name.empty()) {
                quote(key("player"), name);
                break;
            }
    }
    return shot;
}

std::string json(const Shot& shot) {
    for (int i = 0; shot.depth && i < 100 && !shot.depth->ready.load(std::memory_order_acquire); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    const Distance scene(shot);
    std::string who;
    std::vector<uint16_t> had;
    for (const Creature& n : shot.creatures) {
        if (had.size() == kMost) break;
        if (std::find(had.begin(), had.end(), n.id) != had.end() || !seen(shot, scene, n)) continue;
        had.push_back(n.id);
        who += (who.empty() ? "[" : ",[") + std::to_string(n.id) + ",";
        quote(who, n.name);
        who += ']';
    }
    if (who.empty()) return "{" + shot.facts + "}";
    return "{\"who\":[" + who + "]" + (shot.facts.empty() ? "" : ",") + shot.facts + "}";
}

}  // namespace nxrt::games::pkp::photo_details
