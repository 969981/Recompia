// SPDX-License-Identifier: GPL-3.0-or-later
// Co-op client: a text the server's script asks for (pkp_terminal_keyboard.h).
#include "world/terminal/pkp_terminal_keyboard.h"

#include <cstring>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/config.h"
#include "nxrt/log.h"
#include "nxrt/qpc.h"
#include "nxrt/services_api.h"
#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::terminal::keyboard {
namespace {

using proto::kTag;
namespace L = layout;
namespace ui = services::swkbdui;

constexpr size_t kLongestText = 256;

struct Question {
    std::mutex mu;
    bool done = false;
    std::string text;
};
std::shared_ptr<Question> g_question;   // shared with the thread that waits for the player
uint64_t g_since_ns = 0;
thread_local bool t_take = false;       // the crafting search asks from another thread

std::string text_at(uint64_t at, size_t most) {
    std::string s;
    for (char ch = 0; at && s.size() < most && guest::read(at + s.size(), ch) && ch;) s += ch;
    return s;
}

int on_ask(::Ctx* c, uint64_t, void*) {
    if (!t_take) return 0;
    const uint64_t options = c->x[3];
    ui::Request r;
    r.initial = text_at(c->x[1], static_cast<uint32_t>(c->x[2]));
    if (guest::ok(options, L::kAskTextOptions)) {
        r.header = text_at(guest::rd<uint64_t>(options), kLongestText);
        r.guide = text_at(guest::rd<uint64_t>(options + L::kAskTextGuide), kLongestText);
        r.min_len = guest::rd<uint16_t>(options + L::kAskTextMin);
        r.max_len = guest::rd<uint16_t>(options + L::kAskTextMax);
    }
    g_question = std::make_shared<Question>();
    g_since_ns = qpc::now_ns();
    const bool set = config_has("applet", "swkbd_text"), can = ui::prompt_enabled() && !ui::pending(nullptr);
    NXLOG_I(kTag, "keyboard: \"%s\", %u to %u characters, now \"%s\": %s", r.header.c_str(), r.min_len, r.max_len, r.initial.c_str(),
            set ? "answered by the setting" : can ? "asks the player" : "there is no keyboard to ask with, nothing typed");
    if (set || !can) {
        g_question->done = true;
        if (set) g_question->text = config_get_str("applet", "swkbd_text", "");
    } else {
        std::thread([q = g_question, r = std::move(r)] {
            {
                std::lock_guard<std::mutex> lk(q->mu);
                if (q->done) return;   // closed before it opened
            }
            std::string text;
            const bool ok = ui::ask(r, &text);
            std::lock_guard<std::mutex> lk(q->mu);
            q->done = true;
            if (ok) q->text = std::move(text);
        }).detach();
    }
    c->x[0] = 0;
    return 1;
}

double open_s() { return static_cast<double>(qpc::now_ns() - g_since_ns) / 1e9; }

}  // namespace

void install(HookSet& hooks, uint64_t base) { hooks.add_entry(base + L::kAskText, &on_ask); }

void take_calls(bool on) { t_take = on; }

bool asked() { return g_question != nullptr; }

bool typed(std::string* text) {
    text->clear();
    if (!g_question) return true;
    {
        std::lock_guard<std::mutex> lk(g_question->mu);
        if (g_question->done) {
            *text = std::move(g_question->text);
            NXLOG_I(kTag, "keyboard: %s after %.1f s", text->empty() ? "nothing typed" : ("\"" + *text + "\" typed").c_str(), open_s());
        } else if (open_s() < kTypingSeconds) {
            return false;
        }
    }
    close();
    return true;
}

void close() {
    if (!g_question) return;
    bool done;
    {
        std::lock_guard<std::mutex> lk(g_question->mu);
        done = std::exchange(g_question->done, true);
    }
    g_question.reset();
    if (done) return;
    NXLOG_W(kTag, "keyboard: closed after %.1f s without an answer", open_s());
    if (const uint64_t id = ui::pending(nullptr)) ui::answer(id, false, {});
}

}  // namespace nxrt::games::pkp::world::terminal::keyboard
