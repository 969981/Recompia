// SPDX-License-Identifier: GPL-3.0-or-later
// Clean-room terminal client talk presentation (pkp_terminal_talk.h).
#include "world/terminal/pkp_terminal_talk.h"

#include <algorithm>
#include <cstdio>
#include <mutex>
#include <string>

#include "nxrt/log.h"

namespace nxrt::games::pkp::world::terminal::talk {
namespace {

using proto::kTag;

struct State {
    std::mutex mu;
    bool is_open = false;
    bool watcher = false;
    bool is_choices = false;
    uint32_t talk_id = 0;
    uint32_t seq = 0;
    uint16_t chara = 0;
    std::string message;
    std::vector<std::string> choices;
    std::vector<uint16_t> choice_ids;
    int cursor = 0;
    std::vector<proto::Answer> out;
};

State& st() {
    static State s;
    return s;
}

// Strips game rich-text markup tags (<oneline>, <$emotion(...)>, <$cdef(...)>, </color>, etc.)
// and converts <br> into newlines for clean OverlayCanvas display.
std::string clean_text(const std::string& raw) {
    std::string out;
    out.reserve(raw.size());
    for (size_t i = 0; i < raw.size();) {
        if (raw[i] == '<') {
            const size_t end = raw.find('>', i + 1);
            if (end != std::string::npos) {
                const std::string tag = raw.substr(i + 1, end - i - 1);
                if (tag == "br" || tag == "BR") out.push_back('\n');
                i = end + 1;
                continue;
            }
        }
        out.push_back(raw[i++]);
    }
    return out;
}

}  // namespace

void clear() {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    s.is_open = false;
    s.watcher = false;
    s.is_choices = false;
    s.talk_id = 0;
    s.seq = 0;
    s.chara = 0;
    s.message.clear();
    s.choices.clear();
    s.choice_ids.clear();
    s.cursor = 0;
    s.out.clear();
}

bool open() {
    std::lock_guard<std::mutex> lk(st().mu);
    return st().is_open && !st().watcher;
}

#if NXRT_TESTTOOLS
Snapshot snapshot() {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    return {s.is_open, s.watcher, s.is_choices, s.talk_id, s.chara, s.message, s.choices, s.cursor};
}
#endif

void on_present(const proto::Present& p) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    switch (p.type) {
        case proto::PresentType::Start:
            s.is_open = true;
            s.watcher = (p.flags & proto::kPresentWatcher) != 0;
            s.is_choices = false;
            s.talk_id = p.talk;
            s.seq = p.seq;
            s.chara = p.chara;
            s.message = "...";
            s.choices.clear();
            s.choice_ids.clear();
            s.cursor = 0;
            break;
        case proto::PresentType::Queued:
            s.is_open = true;
            s.watcher = true;
            s.is_choices = false;
            s.talk_id = p.talk;
            s.message = "Waiting for talk lane (#" + std::to_string(p.value) + ")...";
            break;
        case proto::PresentType::Message:
            s.is_open = true;
            s.watcher = (p.flags & proto::kPresentWatcher) != 0;
            s.is_choices = false;
            s.talk_id = p.talk;
            s.seq = p.seq;
            s.choices.clear();
            s.choice_ids.clear();
            if (!p.texts.empty() && !p.texts[0].expanded.empty()) s.message = clean_text(p.texts[0].expanded);
            else if (!p.texts.empty() && !p.texts[0].raw.empty()) s.message = clean_text(p.texts[0].raw);
            else s.message = "(message)";
            break;
        case proto::PresentType::Choices:
            s.is_open = true;
            s.watcher = (p.flags & proto::kPresentWatcher) != 0;
            s.is_choices = !s.watcher;   // watchers see dialogue only, never an interactive choice box
            s.talk_id = p.talk;
            s.seq = p.seq;
            s.choices.clear();
            s.choice_ids = p.choice_ids;
            for (size_t i = 0; i < p.choice_ids.size(); ++i) {
                if (i < p.texts.size() && !p.texts[i].expanded.empty()) s.choices.push_back(clean_text(p.texts[i].expanded));
                else if (i < p.texts.size() && !p.texts[i].raw.empty()) s.choices.push_back(clean_text(p.texts[i].raw));
                else s.choices.push_back("Choice " + std::to_string(i + 1));
            }
            s.cursor = 0;
            break;
        case proto::PresentType::Ui:
            // Terminal client NEVER executes remote runner images or emits UiDone (money/items/patches).
            NXLOG_W(kTag, "terminal talk: ignored legacy Present::Ui (cmd 0x%x) on talk %u", p.value, p.talk);
            break;
        case proto::PresentType::Close:
        case proto::PresentType::End:
            if (p.talk == 0 || p.talk == s.talk_id) {
                s.is_open = false;
                s.is_choices = false;
                s.message.clear();
                s.choices.clear();
                s.choice_ids.clear();
            }
            break;
        default:
            break;
    }
}

void on_pad_edges(uint16_t rising) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    if (!s.is_open || s.watcher) return;

    if (s.is_choices && !s.choices.empty()) {
        if (rising & (1u << 2)) s.cursor = std::max(0, s.cursor - 1);
        if (rising & (1u << 3)) s.cursor = std::min(static_cast<int>(s.choices.size()) - 1, s.cursor + 1);
        if (rising & (1u << 5)) {   // A: confirm choice
            proto::Answer a;
            a.talk = s.talk_id;
            a.seq = s.seq;
            a.type = proto::AnswerType::Choice;
            a.index = static_cast<uint8_t>(s.cursor);
            a.text_id = static_cast<size_t>(s.cursor) < s.choice_ids.size() ? s.choice_ids[static_cast<size_t>(s.cursor)] : 0;
            s.out.push_back(std::move(a));
            s.is_choices = false;
        }
    } else if (rising & ((1u << 5) | (1u << 7))) {   // A or B: advance message
        proto::Answer a;
        a.talk = s.talk_id;
        a.seq = s.seq;
        a.type = proto::AnswerType::Advance;
        s.out.push_back(std::move(a));
    }
}

std::vector<proto::Answer> take_answers() {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    std::vector<proto::Answer> r;
    r.swap(s.out);
    return r;
}

bool active() {
    std::lock_guard<std::mutex> lk(st().mu);
    return st().is_open;
}

void draw(nxrt::gfx::OverlayCanvas& c) {
    bool is_choices = false, watcher = false;
    std::string msg;
    std::vector<std::string> choices;
    int cur = 0;
    {
        State& s = st();
        std::lock_guard<std::mutex> lk(s.mu);
        if (!s.is_open) return;
        is_choices = s.is_choices;
        watcher = s.watcher;
        msg = s.message;
        choices = s.choices;
        cur = s.cursor;
    }

    const float w = c.width(), h = c.height(), lh = c.line_height();
    const float pad = lh * 0.65f;
    const float bx0 = w * 0.14f, bx1 = w * 0.86f;
    const float by1 = h - lh * 1.4f;
    const float by0 = by1 - lh * 5.2f;

    c.fill(bx0, by0, bx1, by1, 0x0c1420e4u, lh * 0.45f);
    c.rect(bx0, by0, bx1, by1, 0x7cc8ffffu, 2.0f, lh * 0.45f);
    c.text(bx0 + pad, by0 + pad, 0xffffffffu, msg.c_str());

    if (!watcher && !is_choices) {
        const char* hint = "[A] Continue";
        c.text(bx1 - pad - c.text_width(hint), by1 - pad - lh, 0xa8d0f0ffu, hint);
    }

    if (is_choices && !choices.empty()) {
        const float ch_h = static_cast<float>(choices.size()) * lh * 1.35f + pad * 2.f;
        const float cy1 = by0 - lh * 0.5f;
        const float cy0 = cy1 - ch_h;
        const float cx0 = bx1 - w * 0.34f, cx1 = bx1;
        c.fill(cx0, cy0, cx1, cy1, 0x101c2ee8u, lh * 0.4f);
        c.rect(cx0, cy0, cx1, cy1, 0xffe070ffu, 1.5f, lh * 0.4f);
        for (size_t i = 0; i < choices.size(); ++i) {
            const float ry = cy0 + pad + static_cast<float>(i) * lh * 1.35f;
            const bool sel = static_cast<int>(i) == cur;
            if (sel) c.fill(cx0 + pad * 0.4f, ry - 2.f, cx1 - pad * 0.4f, ry + lh + 2.f, 0x2a4e78d0u, 4.f);
            std::string line = (sel ? "> " : "  ") + choices[i];
            c.text(cx0 + pad, ry, sel ? 0xffffffffu : 0xd0dce8ffu, line.c_str());
        }
    }
}

}  // namespace nxrt::games::pkp::world::terminal::talk
