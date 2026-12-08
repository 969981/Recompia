// SPDX-License-Identifier: GPL-3.0-or-later
// World client: a server talk's texts in the game's tag expansion (pkp_world_talk_text.h).
#include "world/client/pkp_world_talk_text.h"

#include <algorithm>
#include <cstring>
#include <map>
#include <string>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"

namespace nxrt::games::pkp::world::client::talk_text {
namespace {

using proto::kTag;
namespace L = layout;

uint64_t g_base = 0;
uint32_t g_talk = 0;
std::map<std::string, std::string> g_texts;   // raw -> the server's expansion
bool g_in = false;
uint64_t g_used = 0, g_logged = 0;

std::string read_str(uint64_t p, size_t max) {
    std::string s;
    for (size_t i = 0; i < max && guest::ok(p + i, 1); ++i) {
        const char ch = guest::rd<char>(p + i);
        if (!ch) break;
        s.push_back(ch);
    }
    return s;
}

// kTextExpand(x0, w1 slot, x2 in, x3 size, x4 out, x5 args, w6 n, w7): the game's expansion first (its globals and result as always).
int on_expand(::Ctx* c, uint64_t, void*) {
    if (!g_base || g_in || g_texts.empty()) return 0;
    const uint64_t in = c->x[2], size = c->x[3], out = c->x[4];
    if (!in || !out || !size || size > L::kTextBuf) return 0;
    const std::string raw = read_str(in, size);
    const auto it = g_texts.find(raw);
    if (it == g_texts.end()) return 0;
    g_in = true;
    const uint64_t r = guest::call_n<8>(c, g_base + L::kTextExpand, {c->x[0], c->x[1], in, size, out, c->x[5], c->x[6], c->x[7]},
                                        guest::scratch(c, 0x40));
    g_in = false;
    const std::string mine = read_str(out, size);
    const size_t k = std::min<size_t>(it->second.size(), size - 1);
    std::memcpy(reinterpret_cast<void*>(out), it->second.data(), k);
    guest::wr<uint8_t>(out + k, 0);
    ++g_used;
    if (mine != it->second && (++g_logged <= 20 || g_logged % 200 == 0))
        NXLOG_I(kTag, "talk text: talk %u: \"%s\" shows the server's \"%s\" (this PC would show \"%s\"; %llu uses)", g_talk, raw.c_str(),
                it->second.c_str(), mine.c_str(), static_cast<unsigned long long>(g_used));
    c->x[0] = r;
    return 1;
}

}  // namespace

void install(HookSet& hooks, uint64_t base) {
    g_base = base;
    hooks.add_entry(base + L::kTextExpand, &on_expand);
}

void remove() {
    g_base = 0;
    g_texts.clear();
    g_talk = 0;
}

void set(uint32_t talk, const std::vector<proto::TextPair>& texts) {
    if (talk != g_talk) {
        g_texts.clear();
        g_talk = talk;
    }
    for (const proto::TextPair& t : texts) {
        // Only what the server's expansion changed: an empty one is a failed expansion there, this PC's own is kept.
        if (t.raw.empty() || t.expanded.empty() || t.raw == t.expanded) continue;
        g_texts[t.raw] = t.expanded;
        NXLOG_I(kTag, "talk text: talk %u: \"%s\" -> \"%s\" (the server's expansion)", talk, t.raw.c_str(), t.expanded.c_str());
    }
}

void clear(const char* why) {
    if (!g_texts.empty())
        NXLOG_I(kTag, "talk text: talk %u: %zu texts dropped (%s), %llu uses", g_talk, g_texts.size(), why, static_cast<unsigned long long>(g_used));
    g_texts.clear();
    g_talk = 0;
    g_used = 0;
}

}  // namespace nxrt::games::pkp::world::client::talk_text
