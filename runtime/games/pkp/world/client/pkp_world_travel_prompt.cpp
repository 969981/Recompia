// SPDX-License-Identifier: GPL-3.0-or-later
// World client: the travel vote's prompt (pkp_world_travel_prompt.h).
#include "world/client/pkp_world_travel_prompt.h"

#include <chrono>
#include <cmath>
#include <mutex>

#include "nxrt/input_source.h"
#include "nxrt/log.h"
#include "nxrt/notices.h"

namespace nxrt::games::pkp::world::client::travel_prompt {
namespace {

using proto::kTag;
constexpr const char* kNotice = "world.travel";
constexpr double kShowSeconds = 6.0;

std::mutex g_mu;
bool g_open = false;
uint32_t g_id = 0;
std::string g_asker;
uint8_t g_stage = 0;
proto::TravelReason g_reason = proto::TravelReason::Map;
double g_until = 0;
int g_shown_left = -1;
uint64_t g_prev = 0;   // game thread: last frame's buttons

double now_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

void show(int left) {
    std::string dest;
    if (g_reason == proto::TravelReason::DreamEnter)
        dest = "go to Dream Island";
    else if (g_reason == proto::TravelReason::DreamLeave)
        dest = "leave Dream Island for area " + std::to_string(g_stage);
    else
        dest = "travel to area " + std::to_string(g_stage);
    notices::post(kNotice, g_asker + " wants to " + dest + ". L + A: go, L + B: stay (" + std::to_string(left) +
                               " s; no answer counts as go)",
                  1.5);
}

}  // namespace

void open(uint32_t id, const std::string& asker, uint8_t stage, double wait_s, proto::TravelReason reason) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_open = true;
    g_id = id;
    g_asker = asker;
    g_stage = stage;
    g_reason = reason;
    g_until = now_s() + wait_s;
    g_shown_left = static_cast<int>(std::ceil(wait_s));
    g_prev = hid::sampled_buttons();   // a pair held already is not an answer
    show(g_shown_left);
    NXLOG_I(kTag, "travel prompt: move %u (%s): %s asks to go to stage %u; %.0f s to answer (L + A go, L + B stay)", id, proto::reason_name(reason),
            asker.c_str(), stage, wait_s);
}

void close(const std::string& message) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_open = false;
    notices::post(kNotice, message, message.empty() ? 0.0 : kShowSeconds);
}

bool is_open() {
    std::lock_guard<std::mutex> lk(g_mu);
    return g_open;
}

bool poll(uint32_t* id, proto::TravelVote* vote) {
    const uint64_t b = hid::sampled_buttons();
    const uint64_t pressed = b & ~g_prev;
    g_prev = b;
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_open) return false;
    const double t = now_s();
    if (t >= g_until) {
        g_open = false;
        notices::post(kNotice, "No answer: counted as go", kShowSeconds);
        NXLOG_I(kTag, "travel prompt: move %u: no answer within the time (the server counts it as yes)", g_id);
        return false;
    }
    const bool l = b & hid::btn(hid::kBtnL);
    proto::TravelVote v = proto::TravelVote::None;
    if (l && (pressed & hid::btn(hid::kBtnA))) v = proto::TravelVote::Yes;
    else if (l && (pressed & hid::btn(hid::kBtnB))) v = proto::TravelVote::No;
    if (v == proto::TravelVote::None) {
        const int left = static_cast<int>(std::ceil(g_until - t));
        if (left != g_shown_left) {
            g_shown_left = left;
            show(left);
        }
        return false;
    }
    g_open = false;
    *id = g_id;
    *vote = v;
    notices::post(kNotice, v == proto::TravelVote::Yes ? "You said go: waiting for the others" : "You said stay", kShowSeconds);
    NXLOG_I(kTag, "travel prompt: move %u: the player answers %s (buttons 0x%llx)", g_id, v == proto::TravelVote::Yes ? "yes" : "no",
            static_cast<unsigned long long>(b));
    return true;
}

}  // namespace nxrt::games::pkp::world::client::travel_prompt
