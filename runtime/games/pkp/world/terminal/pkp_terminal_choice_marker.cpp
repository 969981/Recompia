// SPDX-License-Identifier: GPL-3.0-or-later
// Clean-room terminal client: the place a lit answer stands for (pkp_terminal_choice_marker.h).
#include "world/terminal/pkp_terminal_choice_marker.h"

#include <array>
#include <cstring>
#include <optional>
#include <utility>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"

namespace nxrt::games::pkp::world::terminal::choice_marker {
namespace {

using proto::kTag;
namespace L = layout;
using Place = std::array<uint8_t, L::kRunnerPlaceBytes>;

uint64_t g_base = 0;
bool g_hooked = false;
std::optional<proto::Present> g_p;       // the command while its list is awaited or open
bool g_ours = false, g_waits = false;    // a call of ours is under way; what the message body answers in it
bool g_open = false;                     // the list was seen open
uint32_t g_lit = 0;
uint16_t g_event = 0;
std::optional<Place> g_place, g_own;     // what the camera looks at, and what the runner had there before

template <class T>
T image(size_t at) {
    T v;
    std::memcpy(&v, g_p->image.data() + at, sizeof v);
    return v;
}
template <class T>
void set_image(size_t at, T v) { std::memcpy(g_p->image.data() + at, &v, sizeof v); }

int on_message_body(::Ctx* c, uint64_t, void*) {
    if (!g_ours) return 0;
    c->x[0] = g_waits;
    return 1;
}

// One call, and the place it chose into the runner itself: the camera reads it there in every frame.
uint64_t call(::Ctx* c, uint64_t r, bool waits, Once once) {
    // The handler closes the window when it has waited too long or is told to skip. The window belongs to the server's talk, which has its own
    // limit and its own skip: neither counts in our calls.
    set_image<uint32_t>(g_p->track + L::kTrackTimer, 0);
    const uint16_t skip = guest::rd<uint16_t>(r + L::kRunnerSkip);
    guest::wr<uint16_t>(r + L::kRunnerSkip, skip & ~1u);
    g_ours = true;
    g_waits = waits;
    const uint64_t result = once(c, r, *g_p);
    g_ours = false;
    guest::wr<uint16_t>(r + L::kRunnerSkip, skip);
    const uint32_t lit = image<uint32_t>(L::kRunnerPlaceLit);
    if (lit == g_lit) return result;
    g_lit = lit;
    Place now;
    std::memcpy(now.data(), g_p->image.data() + L::kRunnerPlace, now.size());
    if (!g_own) std::memcpy(g_own.emplace().data(), reinterpret_cast<const void*>(r + L::kRunnerPlace), now.size());
    g_place = now;
    keep(r);
    const uint32_t effect = image<uint32_t>(g_p->track);
    if (static_cast<int32_t>(lit) >= 0)
        NXLOG_I(kTag, "choice marker: answer %u is lit: place kind %d number %d, first effect 0x%x, box %u", lit, image<int8_t>(L::kRunnerPlace),
                image<int32_t>(L::kRunnerPlace + 4), effect, image<uint8_t>(g_p->track + L::kTrackBox));
    return result;
}

// The command is done with. The effects its handler did not end, for the caller to end.
std::vector<uint32_t> drop(bool stage_up) {
    std::vector<uint32_t> left;
    for (uint32_t i = 0; stage_up && i < L::kTrackEffectCount; ++i)
        if (const uint32_t e = image<uint32_t>(g_p->track + i * 4); e != L::kTrackNoEffect) left.push_back(e);
    if (const uint8_t box = image<uint8_t>(g_p->track + L::kTrackBox); !left.empty() || box != L::kTrackNoBox)
        NXLOG_W(kTag, "choice marker: the handler left %zu effects and box %u", left.size(), box);
    g_p.reset();
    return left;
}

}  // namespace

void install(HookSet& hooks, uint64_t base) {
    stop();
    g_base = base;
    g_hooked = L::kRunnerPlace && hooks.add_entry(base + L::kMessageBody, &on_message_body);
    if (L::kRunnerPlace && !g_hooked) NXLOG_W(kTag, "choice marker: the message body has no hook point: no place is marked");
}

void stop() {
    g_base = 0;
    g_hooked = g_ours = g_open = false;
    g_p.reset();
    g_place.reset();
    g_own.reset();
}

void begin(proto::Present p) {
    if (!g_hooked || p.image.size() != L::kRunnerSize || p.track < L::kRunnerTracks || p.track + proto::kTrackBytes > L::kRunnerSlot) {
        NXLOG_W(kTag, "choice marker: command 0x%x of talk %u cannot run here: no place is marked", p.command, p.talk);
        return;
    }
    g_p = std::move(p);
    g_event = image<uint16_t>(L::kRunnerEvent);
    g_open = false;
    g_lit = ~0u;
    // From its start, and with none of the server's effects.
    for (uint32_t i = 0; i < L::kTrackEffectCount; ++i) set_image<uint32_t>(g_p->track + i * 4, L::kTrackNoEffect);
    set_image<uint8_t>(g_p->track + L::kTrackBox, L::kTrackNoBox);
    set_image<uint32_t>(g_p->track + L::kTrackHandlerStep, 0);
    const uint64_t k = L::kRunnerPlaceKinds;
    NXLOG_I(kTag, "choice marker: talk %u: the answers stand for places of kind %d %d %d %d (0: none)", g_p->talk, image<int32_t>(k),
            image<int32_t>(k + 4), image<int32_t>(k + 8), image<int32_t>(k + 12));
}

bool active() { return g_p || g_place; }

bool ends_before(const proto::Present& p) { return g_p && p.track == g_p->track; }

bool other_event(uint16_t event) { return active() && event != g_event; }

std::vector<uint32_t> frame(::Ctx* c, uint64_t r, bool busy, Once once) {
    if (!g_p || !r || busy) return {};
    const bool open = guest::call(c, g_base + L::kWinChoiceDone, 0) & 1;   // "is there a list to close"
    const bool closed = g_open && !open;
    g_open |= open;
    const uint64_t result = call(c, r, !closed, once);
    if (result == 1 && !closed) return {};
    if (closed) NXLOG_I(kTag, "choice marker: the list is closed: the marker is taken away (step %u)", image<uint32_t>(g_p->track + L::kTrackHandlerStep));
    else NXLOG_W(kTag, "choice marker: the game's handler ended at step %u with the list %s: nothing more is marked",
                 image<uint32_t>(g_p->track + L::kTrackHandlerStep), open ? "open" : "not open yet");
    return drop(true);
}

std::vector<uint32_t> end(::Ctx* c, uint64_t r, bool busy, bool stage_up, Once once, const char* why) {
    if (!g_p) return {};
    if (r && !busy && stage_up) call(c, r, false, once);
    NXLOG_I(kTag, "choice marker: ended (%s), its list was %s", why, g_open ? "open" : "never open");
    return drop(stage_up);
}

void keep(uint64_t r) {
    if (g_place) std::memcpy(reinterpret_cast<void*>(r + L::kRunnerPlace), g_place->data(), g_place->size());
}

void forget(uint64_t r, bool busy) {
    if (g_own && r && !busy) std::memcpy(reinterpret_cast<void*>(r + L::kRunnerPlace), g_own->data(), g_own->size());
    g_place.reset();
    g_own.reset();
}

}  // namespace nxrt::games::pkp::world::terminal::choice_marker
