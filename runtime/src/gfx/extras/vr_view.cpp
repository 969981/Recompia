// SPDX-License-Identifier: GPL-3.0-or-later
// The view the headset has and what the player's hands do to it (nxrt/vr.h).
#include "extras/stereo_internal.h"

namespace nxrt::vr {

bool head(float out[3]) {
#if defined(__ANDROID__)
    static const float lean = std::clamp(static_cast<float>(config_get_int("vr", "lean", 100)) / 100.0f, 0.0f, 2.0f);
    if (!extras::stereo::active() || lean == 0.0f) return false;
    os::xr_head(out);
    for (int i = 0; i < 3; ++i) out[i] *= lean;
    return true;
#else
    (void)out;
    return false;
#endif
}

namespace {
std::atomic<int> g_view{-1};
constexpr int64_t kNever = -1000000;
std::atomic<int64_t> g_inside_frame{kNever};
int64_t frame_now() { return static_cast<int64_t>(diag_frame_count()); }

constexpr int kUnset = -100000;
struct TuneKey { const char* key; int def, lo, hi; std::atomic<int> v{kUnset}; };
TuneKey g_tune[] = {{"depth", 100, 0, 300}, {"screen_width_cm", 280, 100, 800}, {"screen_distance_cm", 220, 80, 800}, {"screen_height_cm", 0, -150, 250}};   // by Tune

// The game ini, as the game's settings do, but in force at once and written by a thread of its own: the headset's must not wait
// for the storage. The last value of a key is the one written.
void save(const char* key, int64_t v) {
    static std::mutex& mu = *new std::mutex;   // the writer may outlive the statics
    static auto& waiting = *new std::map<std::string, int64_t>;
    static bool writes = false;
    config_set("vr", key, std::to_string(v).c_str());
    std::lock_guard<std::mutex> lk(mu);
    waiting[key] = v;
    if (std::exchange(writes, true)) return;
    std::thread([] {
        for (;;) {
            std::pair<std::string, int64_t> next;
            {
                std::lock_guard<std::mutex> lk(mu);
                if (waiting.empty()) return void(writes = false);
                next = *waiting.begin(), waiting.erase(waiting.begin());
            }
            std::string err = "the game names no ini file";
            const char* ini = game::info().game_ini;
            if (!*ini || !ini_file_set_value(ini, "vr", next.first, std::to_string(next.second), &err))
                NXLOG_W("stereo", "[vr] %s = %lld is in force but not saved: %s", next.first.c_str(), static_cast<long long>(next.second), err.c_str());
        }
    }).detach();
}
}  // namespace

bool headset() { return extras::stereo::active(); }
bool hand_model() {
    static const bool on = config_get_bool("vr", "hand_model", true);
    return on && headset();
}

int tune(Tune t) {
    TuneKey& k = g_tune[static_cast<int>(t)];
    int v = k.v.load(std::memory_order_relaxed);
    if (v == kUnset) k.v = v = static_cast<int>(std::clamp<int64_t>(config_get_int("vr", k.key, k.def), k.lo, k.hi));
    return v;
}

void set_tune(Tune t, int v) {
    TuneKey& k = g_tune[static_cast<int>(t)];
    v = std::clamp(v, k.lo, k.hi);
    if (v == tune(t)) return;
    k.v = v;
    save(k.key, v);
}

Screen screen() {
    const float w = static_cast<float>(tune(Tune::Width)) / 100.0f;
    return {w, w * 9 / 16, static_cast<float>(tune(Tune::Distance)) / 100.0f, static_cast<float>(tune(Tune::Height)) / 100.0f};
}

View view() {
    if (!extras::stereo::active()) return View::Screen;
    int v = g_view.load(std::memory_order_relaxed);
    if (v < 0) g_view = v = static_cast<int>(std::clamp<int64_t>(config_get_int("vr", "view", 0), 0, kViews - 1));
    return static_cast<View>(v);
}

void next_view() {   // First and the Table are only chosen by name: both are experimental, and the Table opens the headset's cameras
    const View now = view();
    set_view(now == View::Screen ? View::Stage : now == View::Stage ? View::Third : View::Screen);
}

uint64_t tips_done() {
    const int64_t v = config_get_int("vr", "steps_done", 0);
    return static_cast<uint64_t>(v < 0 ? v & 0xffffffff : v);   // older builds saved the lower half alone, with its sign: every later line would count as done
}
void set_tips_done(uint64_t done) { save("steps_done", static_cast<int64_t>(done)); }

int load_ms(int leg) { return static_cast<int>(std::clamp<int64_t>(config_get_int("vr", leg ? "load_world_ms" : "load_title_ms", leg ? 18000 : 46000), 3000, 180000)); }
void set_load_ms(int leg, int ms) { save(leg ? "load_world_ms" : "load_title_ms", ms); }

namespace {
struct { const char* key; int def, value[3]; } const g_opts[] = {   // by Opt; the picture is not from here
    {"snap_turn", 30, {30, 45, 0}}, {"vignette", 50, {0, 50, 100}}, {"left_handed", 0, {0, 1, 1}}, {"hints", 1, {1, 2, 0}},
    {"panel_size", 100, {100, 125, 150}}, {"panel_distance_cm", 200, {150, 200, 260}}, {}, {"camera_follows", 0, {0, 1, 1}}};
std::atomic<int> g_left{-1};
}  // namespace

int opt(Opt o) {
    if (o == Opt::Hand) return left_handed();
    const int* value = o == Opt::Picture ? kPictures : g_opts[static_cast<int>(o)].value;
    const int now = o == Opt::Picture ? picture.load(std::memory_order_relaxed) : static_cast<int>(config_get_int("vr", g_opts[static_cast<int>(o)].key, g_opts[static_cast<int>(o)].def));
    if (o == Opt::Picture) return static_cast<int>(std::min_element(value, value + 3, [now](int a, int b) { return std::abs(a - now) < std::abs(b - now); }) - value);   // any percentage can be set: the nearest
    return static_cast<int>(std::find(value, value + 3, now) - value);
}

void set_opt(Opt o, int choice) {
    if (choice < 0 || choice > 2) return;
    if (o == Opt::Picture) return picture_asked.store(kPictures[choice]);
    const auto& k = g_opts[static_cast<int>(o)];
    if (o == Opt::Hand) g_left = k.value[choice];
    save(k.key, k.value[choice]);
    NXLOG_I("stereo", "[vr] %s = %d", k.key, k.value[choice]);
}

bool left_handed() {
    int v = g_left.load(std::memory_order_relaxed);
    if (v < 0) g_left = v = config_get_bool("vr", "left_handed", false);
    return v != 0;
}

void set_view(View v) {
    if (extras::stereo::active() && v != view() && in_world.load(std::memory_order_relaxed)) {   // dark until the new view's first picture is there
        Stage s;
        if (view() == View::Screen) extras::stereo::g_screen_left_at = extras::stereo::clock_s();
        else if (stage(s)) stage_leave(s.id);
        if (v == View::Screen) extras::stereo::g_screen_left_at = 0.0;
    }
    g_view = static_cast<int>(v);
    save("view", static_cast<int>(v));
    NXLOG_I("stereo", "view %d, saved", static_cast<int>(v));
}

bool pose(Pose& out) {
#if defined(__ANDROID__)
    os::XrPose p;
    if (!extras::stereo::active() || !os::xr_pose_ahead(p)) return false;
    for (int i = 0; i < 3; ++i) out.pos[i] = p.pos[i], out.right[i] = p.right[i], out.up[i] = p.up[i], out.fwd[i] = p.fwd[i];
    out.room = p.room;
    return true;
#else
    (void)out;
    return false;
#endif
}

bool stage_clear() {
    return view() == View::Stage && inside();
}

Pose picture_pose(const Pose& head, const Stage& seat) {
    static Rest rest;   // the head goes 8 mm or 36 minutes of a degree before the picture's own goes along
    const bool rests = stage_clear();
    if (!rests) rest.set = false;
    Pose from = rests ? rest.step(head, 0.008f, 36 * 0.000290888f, extras::stereo::clock_s()) : head;
    return extras::stereo::st().game_pose = from;
}

namespace {
std::mutex g_grab_mu;
Grab g_grab[2], g_screen_grab;            // under it: the Stage's room, the Table's; the big screen
HeldScreen g_held;                        // under it
Fly g_fly;                                // under it
std::atomic<bool> g_grabbing{false}, g_holding{false}, g_home{false};
std::atomic<float> g_stage_units[2] = {285.0f, 3600.0f};   // the stage's own, without the hands'
Place g_place;                            // under it
double g_put_at = -10;                    // under it: clock_s() when the ghost ended
uint32_t g_puts = 0;                      // under it
std::atomic<int> g_reach{10};

// The big screen follows the hands at once; it is saved as they open.
void hold_screen(const Hands& hands) {
    constexpr Tune kWhat[3] = {Tune::Width, Tune::Distance, Tune::Height};
    if (g_screen_grab.grips) g_held.begin(hands, screen());
    if (g_screen_grab.holds && !g_screen_grab.still) {
        g_held.step(hands);
        const float to[3] = {g_held.w, g_held.dist, g_held.y};
        for (int i = 0; i < 3; ++i) {
            tune(kWhat[i]);   // it is read
            TuneKey& k = g_tune[static_cast<int>(kWhat[i])];
            k.v = std::clamp(static_cast<int>(std::lround(to[i] * 100.0f)), k.lo, k.hi);
        }
    }
    if (g_screen_grab.holds) held_away = screen().dist, held_size = static_cast<float>(tune(Tune::Width)) / static_cast<float>(g_tune[static_cast<int>(Tune::Width)].def);
    if (g_screen_grab.done == Grab::Done::None) return;
    for (const Tune t : kWhat) save(g_tune[static_cast<int>(t)].key, tune(t));
    NXLOG_I("stereo", "the grips set the big screen: %d cm wide, %d cm away, %d cm up", tune(Tune::Width), tune(Tune::Distance), tune(Tune::Height));
}
}  // namespace

bool grab(const Hands& hands, bool grip[2]) {
    const View v = view();
    const bool play = headset() && in_world.load(std::memory_order_relaxed) && over.load(std::memory_order_relaxed) == Over::Play && !overlay_up.load(std::memory_order_relaxed) &&
                      !menu_takes_touches.load(std::memory_order_relaxed);   // L and R in a menu
    const bool table = v == View::Table, stage = (table || v == View::Stage) && inside() && play, flat = v == View::Screen && play;
    const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    std::lock_guard<std::mutex> lk(g_grab_mu);
    Grab& w = g_grab[table];
    w.patient = g_screen_grab.patient = true;
    if (table) w.both_up = 0.25;   // a block taken by mistake cannot be given back for sure
    if (table) w.least = 1600, w.most = 25000;   // a block of 6 cm to 4 mm
    const bool placed = stage && table && g_place.on;   // by the beam
    Hands held = hands;
    if (placed) held.tracked[0] = held.tracked[1] = false;   // each grip its button, both together nothing
    w.step(held, stage, g_stage_units[table].load(std::memory_order_relaxed), now);
    g_grab[!table].step(hands, false, 1.0f, now);   // the other view's hold ended with it
    if (!g_screen_grab.holds) g_screen_grab.room = {};
    g_screen_grab.step(hands, flat, 333.0f, now);
    hold_screen(hands);
    g_grabbing = w.holds && !w.still;
    if (const bool holds = w.holds || g_screen_grab.holds; g_holding.exchange(holds) != holds) {
        NXLOG_I("stereo", "both grips %s the %s", holds ? "hold" : "let go of", v == View::Screen ? "big screen" : "world");
        if (!holds) held_size = 0;
        if (!holds && table)
            NXLOG_I("vr", "table let go: %s, a block %.1f mm, moved %.2f %.2f %.2f, turned %.0f", w.done == Grab::Done::Sized ? "sized or turned" : w.done == Grab::Done::Moved ? "moved" : "nothing",
                    100000.0 / (g_stage_units[1].load(std::memory_order_relaxed) * w.room.s), static_cast<double>(w.room.o[0]), static_cast<double>(w.room.o[1]), static_cast<double>(w.room.o[2]),
                    static_cast<double>(w.room.yaw) * 57.29578);
    }
    for (const Grab* g : {&w, &g_screen_grab}) {
        if (g->done != Grab::Done::None) ++did.grabbed;
        grips += g->grips, notches += g->notch, called_off += g->undo;
    }
#if defined(__ANDROID__)
    if (placed) {
        Hand hand[2];
        for (int h = 0; h < 2; ++h) {
            os::XrHand x;
            if (!os::xr_hand(h, x)) continue;
            hand[h].there = true, hand[h].trigger = x.trigger;
            std::copy(x.from, x.from + 3, hand[h].from), std::copy(x.dir, x.dir + 3, hand[h].dir);
        }
        float head[3];
        os::xr_head(head);
        const bool put = g_place.step(hand, head, extras::stereo::clock_s(), w.room);
        if (put) {
            ++g_puts;
            NXLOG_I("vr", "table put down at %.2f %.2f %.2f, %.2f m under the eyes", static_cast<double>(g_place.spot[0]), static_cast<double>(g_place.y),
                                   static_cast<double>(g_place.spot[2]), static_cast<double>(head[1] - g_place.y));
        }
        if (!g_place.on) g_put_at = extras::stereo::clock_s();
    }
#endif
    const Grab& g = v == View::Screen ? g_screen_grab : w;
    const bool ours = stage || flat;
    for (int i = 0; i < 2; ++i) grip[i] = ours ? g.tap[i] : hands.squeeze[i] >= Grab::kPress && !g.spent(i);
    return ours || g.spent(0) || g.spent(1);   // hands that held the world are no buttons in a menu either, until they open
}

FlyOut fly(const FlyIn& in) {
    std::lock_guard<std::mutex> lk(g_grab_mu);
    g_fly.step(in, fly_shut.load(std::memory_order_relaxed), g_grab[0].room, extras::stereo::clock_s());
    for (int i = 0; i < 3; ++i) fly_way[i].store(g_fly.way[i], std::memory_order_relaxed);
    fly_speed.store(g_fly.speed, std::memory_order_relaxed);
    if (const bool now = in.closes && g_fly.out.moved; flying.exchange(now) != now) {
        did.flown += now;
        NXLOG_I("stereo", "the player %s", now ? "flies" : "flies no more");
    }
    return g_fly.out;
}

Room room(const Stage& of) {
    std::lock_guard<std::mutex> lk(g_grab_mu);
    return g_grab[of.half > 0].room;
}

void place_table(const Room& r, float y) {
    std::lock_guard<std::mutex> lk(g_grab_mu);
    g_grab[1].room = r;
    g_place.start(y, extras::stereo::clock_s());
}
bool placing(int* side, float spot[3]) {
    if (view() != View::Table || !inside()) return false;
    std::lock_guard<std::mutex> lk(g_grab_mu);
    if (side) *side = g_place.side;
    if (spot) std::copy(g_place.spot, g_place.spot + 3, spot);
    return g_place.on;
}
uint32_t table_puts() {
    std::lock_guard<std::mutex> lk(g_grab_mu);
    return g_puts;
}
float table_ghost() {   // 1 while it is placed, then it gets solid
    std::lock_guard<std::mutex> lk(g_grab_mu);
    return g_place.on ? 1.f : std::clamp(1.f - static_cast<float>(extras::stereo::clock_s() - g_put_at) / 0.35f, 0.f, 1.f);
}

void table_recentred(float yaw, const float at[3]) {
    std::lock_guard<std::mutex> lk(g_grab_mu);
    Room& r = g_grab[1].room;
    float o[3];
    r.put(at, o);
    std::copy(o, o + 3, r.o);
    r.yaw = std::remainder(r.yaw + yaw, 6.2831853f);
}

bool floor(float& y) {
#if defined(__ANDROID__)
    return os::xr_floor(y);
#else
    (void)y;
    return false;
#endif
}

bool grabbing() { return g_grabbing.load(std::memory_order_relaxed) || flying.load(std::memory_order_relaxed); }
bool holding() { return g_holding.load(std::memory_order_relaxed); }
void table_sides(const TableSides& t) {
    std::lock_guard<std::mutex> lk(extras::stereo::g_sides_mu);
    extras::stereo::g_sides = t, extras::stereo::g_sides_new = true;
}
bool take_home() { return g_home.exchange(false); }
void keep_size(float units, float dist, float height) {
    const std::pair<const char*, float> kept[] = {{"stage_units", units}, {"stage_dist_cm", 100.0f * dist}, {"stage_height_cm", 100.0f * height}};
    for (const auto& [key, v] : kept) save(key, static_cast<int>(std::lround(v)));
}
void view_home(bool recentred) {
    if (view() == View::Screen) {
        set_tune(Tune::Height, 0);
        if (!recentred)
            for (const Tune t : {Tune::Width, Tune::Distance}) set_tune(t, g_tune[static_cast<int>(t)].def);
    } else if (view() == View::Stage) g_home = true;
    else if (view() != View::Table || !recentred) behind_asked = true;   // the Table stands where it was put, whatever the headset calls ahead
    ++did.home;
}
void stage_leave(uint32_t id) { extras::stereo::g_left_at = extras::stereo::clock_s(), extras::stereo::g_leaving = id; }

void left() { g_inside_frame = kNever; }

void stage_used(const float eye[3], const float fwd[3], const Stage& stage) {
    g_inside_frame = frame_now();
    auto& s = extras::stereo::st();
    std::lock_guard<std::mutex> lk(s.mu);
    auto& u = s.used[s.used_next++ % std::size(s.used)];
    u.set = u.inside = true;
    u.when = extras::stereo::clock_s(), u.frame = extras::stereo::g_set_frame.load(std::memory_order_relaxed), u.read = extras::stereo::g_read.load(std::memory_order_relaxed);
    std::copy(eye, eye + 3, u.eye);
    std::copy(fwd, fwd + 3, u.fwd);
    u.stage = stage;
    if (stage.movable) g_stage_units[stage.half > 0] = stage.units;
    g_reach = stage.reach;
}

bool stage(Stage& out) {
    auto& s = extras::stereo::st();
    std::lock_guard<std::mutex> lk(s.mu);
    const auto& u = s.used[(s.used_next + std::size(s.used) - 1) % std::size(s.used)];
    if (u.set && u.inside) out = u.stage.movable ? with(u.stage, room(u.stage)) : u.stage;   // as the player's hands have it, like the eyes
    return u.set && u.inside;
}

// Counted in frames, not in time: one slow frame must not take the scene's cameras and size out of shape halfway through.
bool inside() { return frame_now() - g_inside_frame < 8; }
int reach() { return g_reach.load(std::memory_order_relaxed); }

void signs_drawn(const Signs& signs) {
    auto& s = extras::stereo::st();
    std::lock_guard<std::mutex> lk(s.mu);
    const uint64_t f = extras::stereo::g_set_frame.load(std::memory_order_relaxed);
    s.signs.set(f, signs);
}

bool on_panel(const float picture[2], float panel[2], float* cut) {
    if (!inside()) return false;
    auto& s = extras::stereo::st();
    const Pose& h = s.game_pose;
    Panel p;
    float reach[2];
    {
        std::lock_guard<std::mutex> lk(s.mu);
        p = s.panel;
        std::copy(std::begin(s.reach), std::end(s.reach), reach);
    }
    const float sn = std::sin(p.yaw), c = std::cos(p.yaw), right[3] = {c, 0, sn}, ahead[3] = {sn, 0, -c};
    float d[3] = {}, m[3] = {};   // the direction and the way to the panel's middle: to the right, up, ahead
    for (int i = 0; i < 3; ++i) {
        const float ray = h.fwd[i] + h.right[i] * picture[0] * reach[0] + h.up[i] * picture[1] * reach[1], to = p.mid[i] - h.pos[i];
        d[0] += ray * right[i], d[2] += ray * ahead[i], m[0] += to * right[i], m[2] += to * ahead[i];
        if (i == 1) d[1] = ray, m[1] = to;
    }
    constexpr float kEdge[2] = {0.88f, 0.8f};   // the widgets hang over their point: it stays this far in
    for (int i = 0; i < 2; ++i) panel[i] = std::clamp((d[i] * m[2] / std::max(d[2], 0.05f) - m[i]) / p.half[i], -kEdge[i], kEdge[i]);
    *cut = p.pieces ? p.low : 1.0f;
    return true;
}

void head_used(const float eye[3], const float head[3]) {
    g_inside_frame = kNever;
    auto& s = extras::stereo::st();
    std::lock_guard<std::mutex> lk(s.mu);
    auto& u = s.used[s.used_next++ % std::size(s.used)];
    u.set = true, u.inside = false;
    u.when = extras::stereo::clock_s(), u.frame = extras::stereo::g_set_frame.load(std::memory_order_relaxed), u.read = extras::stereo::g_read.load(std::memory_order_relaxed);
    std::copy(eye, eye + 3, u.eye);
    std::copy(head, head + 3, u.head);
}
}  // namespace nxrt::vr
