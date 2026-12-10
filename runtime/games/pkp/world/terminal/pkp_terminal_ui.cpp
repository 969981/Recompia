// SPDX-License-Identifier: GPL-3.0-or-later
// Clean-room terminal_ui screen engine (pkp_terminal_ui.h).
#include "world/terminal/pkp_terminal_ui.h"

#include <algorithm>
#include <cstdio>
#include <mutex>

namespace nxrt::games::pkp::world::terminal::ui {
namespace {

struct State {
    std::mutex mu;
    bool is_open = false;
    proto::ScreenState screen;
    int pane = 0;         // 0 = primary (bag), 1 = secondary (container/shop/challenges/craft)
    int cursor[2] = {0, 0};
    std::vector<proto::ScreenAction> out;
};

State& st() {
    static State s;
    return s;
}

void clamp_cursors(State& s) {
    const int n0 = static_cast<int>(s.screen.primary.size());
    const int n1 = static_cast<int>(s.screen.secondary.size());
    if (n0 <= 0) s.cursor[0] = 0;
    else s.cursor[0] = std::clamp(s.cursor[0], 0, n0 - 1);
    if (n1 <= 0) s.cursor[1] = 0;
    else s.cursor[1] = std::clamp(s.cursor[1], 0, n1 - 1);
    if (n1 == 0 && s.pane == 1) s.pane = 0;
}

void queue_action(State& s, proto::ScreenOp op, uint16_t a = 0, uint16_t b = 0, uint16_t count = 1) {
    proto::ScreenAction act;
    act.window_id = s.screen.window_id;
    act.rev = s.screen.rev;
    act.op = op;
    act.slot_a = a;
    act.slot_b = b;
    act.count = count;
    s.out.push_back(std::move(act));
}

}  // namespace

void clear() {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    s.is_open = false;
    s.screen = {};
    s.pane = 0;
    s.cursor[0] = s.cursor[1] = 0;
    s.out.clear();
}

bool open() {
    std::lock_guard<std::mutex> lk(st().mu);
    return st().is_open;
}

#if NXRT_TESTTOOLS
Snapshot snapshot() {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    return {s.is_open, s.screen.window_id, s.screen.rev, static_cast<uint8_t>(s.screen.kind), s.screen.title};
}
#endif

void on_open(const proto::ScreenState& sc) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    s.screen = sc;
    s.is_open = true;
    s.pane = sc.secondary.empty() ? 0 : 1;
    s.cursor[0] = s.cursor[1] = 0;
    clamp_cursors(s);
}

void on_update(const proto::ScreenState& sc) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    if (!s.is_open || sc.window_id != s.screen.window_id) return;
    if (sc.rev < s.screen.rev) return;
    s.screen = sc;
    clamp_cursors(s);
}

void on_close(const proto::ScreenClose& c) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    if (s.is_open && (c.window_id == 0 || c.window_id == s.screen.window_id)) {
        s.is_open = false;
        s.screen = {};
    }
}

void on_pad_edges(uint16_t rising) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    if (!s.is_open) return;

    // B (bit 7) or X (bit 6 on Bag) closes the screen
    if (rising & (1u << 7)) {
        queue_action(s, proto::ScreenOp::Close);
        return;
    }
    // L/R (bits 10/11) or Left/Right (bits 0/1) switch pane when secondary exists
    if ((rising & ((1u << 0) | (1u << 1) | (1u << 10) | (1u << 11))) && !s.screen.secondary.empty()) {
        s.pane = 1 - s.pane;
        clamp_cursors(s);
    }
    // D-Pad Up (bit 2) / Down (bit 3) moves cursor
    if (rising & (1u << 2)) {
        --s.cursor[s.pane];
        clamp_cursors(s);
    }
    if (rising & (1u << 3)) {
        ++s.cursor[s.pane];
        clamp_cursors(s);
    }

    const auto& list = (s.pane == 0) ? s.screen.primary : s.screen.secondary;
    const bool have_sel = !list.empty() && s.cursor[s.pane] >= 0 && s.cursor[s.pane] < static_cast<int>(list.size());
    const uint16_t sel_idx = have_sel ? list[static_cast<size_t>(s.cursor[s.pane])].index : 0;

    // A (bit 5): primary action
    if ((rising & (1u << 5)) && have_sel) {
        switch (s.screen.kind) {
            case proto::ScreenKind::Container:
            case proto::ScreenKind::Storage:
                queue_action(s, s.pane == 0 ? proto::ScreenOp::MoveToSecondary : proto::ScreenOp::MoveToPrimary, sel_idx, 0, 1);
                break;
            case proto::ScreenKind::Shop:
                if (s.pane == 1) queue_action(s, proto::ScreenOp::Buy, sel_idx, 0, 1);
                break;
            case proto::ScreenKind::Craft:
                if (s.pane == 1) queue_action(s, proto::ScreenOp::Craft, sel_idx, 0, 1);
                break;
            case proto::ScreenKind::Challenges:
            case proto::ScreenKind::StampRally:
                if (s.pane == 1) queue_action(s, proto::ScreenOp::Claim, sel_idx, 0, 1);
                break;
            case proto::ScreenKind::Bag:
                queue_action(s, proto::ScreenOp::Select, sel_idx, 0, 1);
                break;
            default:
                queue_action(s, proto::ScreenOp::Select, sel_idx, 0, 1);
                break;
        }
    }

    // Y (bit 4): drop selected bag item
    if ((rising & (1u << 4)) && s.pane == 0 && have_sel) {
        queue_action(s, proto::ScreenOp::Drop, sel_idx, 0, 1);
    }
}

std::vector<proto::ScreenAction> take_actions() {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    std::vector<proto::ScreenAction> r;
    r.swap(s.out);
    return r;
}

bool active() { return open(); }

void draw(nxrt::gfx::OverlayCanvas& c) {
    proto::ScreenState sc;
    int pane = 0, c0 = 0, c1 = 0;
    {
        State& s = st();
        std::lock_guard<std::mutex> lk(s.mu);
        if (!s.is_open) return;
        sc = s.screen;
        pane = s.pane;
        c0 = s.cursor[0];
        c1 = s.cursor[1];
    }

    const float w = c.width(), h = c.height(), lh = c.line_height();
    const float margin_x = w * 0.12f, margin_y = h * 0.12f;
    const float x0 = margin_x, y0 = margin_y, x1 = w - margin_x, y1 = h - margin_y;
    const float pad = lh * 0.6f;

    // Backdrop + border
    c.fill(x0, y0, x1, y1, 0x0e141ee8u, lh * 0.45f);
    c.rect(x0, y0, x1, y1, 0x70b8f0ffu, 2.0f, lh * 0.45f);

    // Header: Title + Money + rev
    char hdr[160];
    std::snprintf(hdr, sizeof hdr, "%s    |    Money: %u    (win #%u rev %u)",
                  sc.title.empty() ? proto::screen_kind_name(sc.kind) : sc.title.c_str(),
                  sc.money, sc.window_id, sc.rev);
    c.text(x0 + pad, y0 + pad, 0xffffffffu, hdr);
    const float list_top = y0 + pad + lh * 1.8f;
    const float list_bot = y1 - pad - lh * 1.6f;
    c.line(x0 + pad, list_top - pad * 0.4f, x1 - pad, list_top - pad * 0.4f, 0x406080ffu, 1.0f);

    const bool two_pane = !sc.secondary.empty() || sc.kind == proto::ScreenKind::Container ||
                          sc.kind == proto::ScreenKind::Storage || sc.kind == proto::ScreenKind::Shop ||
                          sc.kind == proto::ScreenKind::Challenges || sc.kind == proto::ScreenKind::Craft;
    const float mid_x = two_pane ? (x0 + x1) * 0.5f : x1;
    const int max_rows = std::max(1, static_cast<int>((list_bot - list_top) / (lh * 1.25f)));

    auto draw_pane = [&](const char* name, const std::vector<proto::ScreenEntry>& entries, int cur, bool focused, float px0, float px1) {
        c.text(px0 + pad, list_top, focused ? 0xffe070ffu : 0x90a8c0ffu, name);
        const float row_y0 = list_top + lh * 1.3f;
        const int start = std::max(0, cur - max_rows / 2);
        for (int i = start; i < static_cast<int>(entries.size()) && (i - start) < max_rows - 1; ++i) {
            const float ry = row_y0 + static_cast<float>(i - start) * lh * 1.2f;
            if (focused && i == cur) {
                c.fill(px0 + pad * 0.5f, ry - 2.f, px1 - pad * 0.5f, ry + lh + 2.f, 0x2a4a70d0u, 4.f);
            }
            const auto& e = entries[static_cast<size_t>(i)];
            char row[128];
            if (!e.label.empty()) std::snprintf(row, sizeof row, "%s%s", (focused && i == cur) ? "> " : "  ", e.label.c_str());
            else std::snprintf(row, sizeof row, "%s[%u] 0x%x x%u", (focused && i == cur) ? "> " : "  ", e.index, e.item_id, e.count);
            c.text(px0 + pad, ry, (focused && i == cur) ? 0xffffffffu : 0xd0dce8ffu, row);
        }
        if (entries.empty()) c.text(px0 + pad, row_y0, 0x708090ffu, "  (empty)");
    };

    draw_pane("Bag", sc.primary, c0, pane == 0, x0, mid_x);
    if (two_pane) {
        c.line(mid_x, list_top, mid_x, list_bot, 0x406080ffu, 1.0f);
        draw_pane(proto::screen_kind_name(sc.kind), sc.secondary, c1, pane == 1, mid_x, x1);
    }

    // Footer controls
    c.text(x0 + pad, list_bot + pad * 0.3f, 0xa8c4e0ffu,
           "[D-Pad] Move   [L/R] Switch Pane   [A] Act/Move/Claim   [Y] Drop   [B] Close");
}

}  // namespace nxrt::games::pkp::world::terminal::ui
