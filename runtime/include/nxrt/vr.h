// SPDX-License-Identifier: GPL-3.0-or-later
// A VR headset's head for the game's camera (src/gfx/extras/vr_view.cpp; nothing on every other device).
#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>

namespace nxrt::vr {
constexpr float kViewTanX = 1.3f, kViewTanY = 1.1f;                       // half the picture's reach around the player, as tangents

// Screen: the big screen. The others put the player inside the world: Stage, a place that stays while the character walks and moves on when
// they get far; Third, behind the character; First, at the character's head. Table: a piece of the world as a model on a table in the player's
// own room, which shows around it.
enum class View : int { Screen, Stage, Third, First, Table };
constexpr int kViews = 5;
bool headset();     // a headset session runs
bool hand_model();  // [vr] hand_model (on), headset only: the controllers in the hands as things with a face, which comes from the player's own game files (nxrt/hand_art.h)
View view();        // [vr] view, then what the controllers chose; Screen without a headset
// The clearer picture, in the Stage only: without the game's FXAA, enlarged to 1592 rows for the eyes, soft outlines,
// and the picture's camera at rest with the head.
bool stage_clear();
void next_view();    // Screen, Stage, Third, and round again; from the others to Screen. Saved, as set_view is
// How often each line of the first steps and hints was done (xr_tips.h Lessons; [vr] steps_done, 0 = all from the start; a new name whenever Lessons::Line changes its order). set_tips_done: saved.
uint64_t tips_done();
void set_tips_done(uint64_t done);
// How long the two waits took last time, ms: 0 until the title is on top, 1 from there into the world. For the bar on the loading card; saved.
int load_ms(int leg);
void set_load_ms(int leg, int ms);
void set_view(View v);   // now, and saved as the view the game starts with

// What the player tunes while looking at it: [vr] depth in percent, screen_width_cm, screen_distance_cm,
// screen_height_cm (its middle above the eyes). set_tune: at once, and saved.
enum class Tune : int { Depth, Width, Distance, Height };
int tune(Tune t);
void set_tune(Tune t, int v);
// The settings on the headset's own sheet, three choices each at most (the first, the second, the third), in force at once and saved:
// steps of the camera stick in degrees (30, 45, smooth), darker edges while moving (off, medium, strong), the hand that acts (right, left),
// hints (until learned, always, never), size of the 2D in the world, how far away it is, and what the picture is for (fps, both, detail).
enum class Opt : int { Turn, Edges, Hand, Hints, TextSize, TextAway, Picture, Follows, Count };
int opt(Opt o);               // the choice, 3: another value than those was set
void set_opt(Opt o, int choice);
bool left_handed();           // Opt::Hand is the left one
constexpr int kPictures[3] = {50, 60, 71};               // Opt::Picture as [pkp] resolution
inline std::atomic<int> picture{0}, picture_asked{0};    // the resolution setting as the game layer has it, and what it is to be (0: nothing asked)
struct Screen {   // the big screen, metres
    float w, h, dist, y = 0;   // y: its middle above the eyes at rest
    // curved: around the player's place, every part as far as the middle; a very wide one bends less, never past 150 degrees
    float radius() const { return dist > w / 2.6f ? dist : w / 2.6f; }
};
Screen screen();

// The head beside where it rests: right, up, forward, in metres. False: no headset, or [vr] lean is 0.
bool head(float out[3]);
// The game's camera was moved for this head: the eye it now draws from, in world units (the same as the camera block's view matrix).
void head_used(const float eye[3], const float head[3]);

// Where the player's room is in the game's world: its origin, the horizontal way it faces, world units in a metre. id changes with every jump.
struct Stage {
    float at[3] = {};
    float fx = 0, fz = 1;
    float units = 100;
    uint32_t id = 0, cut = 0;   // cut: with every turn on the spot in one step, too small for the dark: the eyes do not glide over it
    bool movable = false;   // the player's grips move it (nxrt/vr_room.h)
    // Table: only what is within `half` of `at` along the world's x and z is shown, 0 = everything; at is the middle of the model's foot.
    // block: the size of one (world units)
    float half = 0, block = 0;
    float top = 0;    // Table: nothing shown is higher than this (world's y); the world's top while that is not known
    int reach = 10;   // how much of kViewTanX, kViewTanY the game's camera takes in, in tenths
    // between two of the game's pictures the room goes on moving and turning (world units and radians to the right a second)
    float vel[3] = {};
    float spin = 0;
    float rush = 0;   // 0..1: how much the player is carried along, for the vignette
    bool strict = false;   // rush is all of the vignette's strength already (First), [vr] vignette says only whether there is one; and it closes twice as fast
    float who[3] = {};       // the character's head, world; only with who_known
    bool who_known = false;  // the picture's depth is asked whether something is before it (who_covered), and the light comes back around it after a jump
    bool trial = false;      // this place is left again at once if something is: dark until that is known
    // a room vector (x right, y up, z back) as a world one, not scaled
    void turn(const float v[3], float out[3]) const { out[0] = -fz * v[0] - fx * v[2], out[1] = v[1], out[2] = fx * v[0] - fz * v[2]; }
};
struct Pose { float pos[3], right[3], up[3], fwd[3]; uint32_t room; };   // in the room, metres; room: another one after each recentre of the headset
bool pose(Pose& out);
Pose picture_pose(const Pose& head, const Stage& seat);   // game thread, once a frame: where the picture of this frame is drawn from, which stands still while the head only sways (Rest); now and then an eye's place (Look)
void stage_used(const float eye[3], const float fwd[3], const Stage& stage);  // like head_used, for the views inside the world
void left();                                              // it is the game's own again from now on
// The Stage view and the big screen in the player's hands. The controllers: place in the room (metres, as Pose::pos) and how far the grip is squeezed.
struct Hands { bool tracked[2] = {}; float pos[2][3] = {}, squeeze[2] = {}; bool walks = false; };   // left, right; walks: the walk stick is pushed
// Once for every frame of the display. False: the grips are the gamepad's; true: grip[] is what the gamepad's L and R are now.
bool grab(const Hands& hands, bool grip[2]);
struct Room;
// Stage only: the grip of the walking hand, held alone, gives the player both sticks (vr_room.h Fly). Once for every frame of the display, right after grab().
struct FlyIn {
    bool closes = false, on = false;   // that grip is closed and may fly; it is a button of its own by now, so not the first half of both grips
    float walk[2] = {}, look[2] = {};  // the two sticks, right and up
    float more = 0;                    // how far that hand's trigger is pulled: faster
    float turn = 0;                    // radians a second of a smooth turn, 0: turns are steps (fly_turns)
    bool placed = false;               // where that hand is, is known, and it may pull the world
    float hand[3] = {}, head[3] = {}, yaw = 0;   // the room's; yaw: the head's, to the right
};
struct FlyOut { bool walk = false, look = false, moved = false; };   // walk, look: that stick is not the game's now; moved: this squeeze has flown or pulled
FlyOut fly(const FlyIn& in);
inline std::atomic<bool> flying{false};           // it has moved the view and is still held
inline std::atomic<float> fly_way[3] = {};        // what the sticks ask for, metres a second in the player's room; for the game's side, which answers in fly_shut:
inline std::atomic<int> fly_shut{0};              // 1 no further that way over the ground, 2 no further up or down
inline std::atomic<float> fly_speed{0};           // of the sticks' flight, metres a second
inline std::atomic<int> fly_turns{0};             // steps to the right the game's side has not done yet
Room room(const Stage& of = {});    // what the grips did so far: the Stage and the Table view have one each
// The Table is put down by the player: from this automatic place on, a ghost of it follows a hand's beam on a level at height y, and that hand's
// trigger puts it down (vr_room.h Place). Without a controller it stays at the automatic place.
void place_table(const Room& r, float y);
bool placing(int* side = nullptr, float spot[3] = nullptr);   // now: whose beam, and where it ends in the room
uint32_t table_puts();           // counts up when the player put it down
// Where the Table's four sides cut through solid blocks (sides -x, +x, -z, +z; then the blocks along the side towards +z or +x; then a bit
// for each block up from the foot): there the model shows a cut surface, elsewhere one looks in. The game thread, when it changed.
struct TableSides { uint32_t solid[4][200][4] = {}; };
void table_sides(const TableSides& s);
void table_recentred(float yaw, const float at[3]);   // the headset gave the room a new origin: where that is in the old one, so the table stays
bool floor(float& y);            // the height of the real floor in the room; false: not known
bool grabbing();                 // the grips move the room now, or the player flies
bool holding();                  // both have hold of the room or of the big screen, moved or not: the character stands meanwhile
// For the sign while they hold it: how far away the character or the screen is, metres, and its size, 1 = as at the start; 0: none
inline std::atomic<float> held_away{0}, held_size{0};
// "View back to start": the seat behind the character with the size and distance of the start, the big screen as it was made. recentred: the headset's own
// recentre was held; the big screen then keeps its size and distance.
void view_home(bool recentred = false);
// What to press now for each of the console's buttons, a byte each in its order of bits (os/xr_buttons.h Buttons::sign): for the pictures of the
// buttons in the game's own prompts. By role, as a right-handed player has them.
inline std::atomic<uint64_t> button_signs[2] = {};
inline std::atomic<uint8_t> focus_sign{0};   // the same for the button of "(Hold) Focus", which as a tap does something else
inline std::atomic<uint32_t> pressed_new{0};   // one up for each new press or push of a stick on the headset's controllers
inline std::atomic<bool> touch_pad{false};   // the pad played last is the headset's own controllers
inline std::atomic<bool> in_world{false};    // the game is past its title and loading
void keep_size(float units, float dist, float height);   // the Stage's size and seat as the player set them, metres, saved for the next start; units 0: the start's own again
inline std::atomic<bool> started{false};     // the title (or anything else of the game's) was on top once: until then the loading card stands in the picture's place
inline std::atomic<bool> loads_save{false};  // the title is gone and the world of a save that was played before is on its way
bool take_home();                // view_home was called since the last call
inline std::atomic<bool> head_in_solid{false};    // First and Third: the player leaned into a wall; the light goes down, the view goes on with the head
inline std::atomic<bool> behind_asked{false};     // both sticks tapped inside the world: back behind the character
inline std::atomic<bool> settings_asked{false};   // the overlay's settings page, by the controllers
inline std::atomic<float> look_y{0};              // the camera stick up (+) or down as the game gets it, -1..1
inline std::atomic<uint32_t> grips{0}, notches{0}; // haptics: both hands have closed on the room; one up for each notch it goes on
inline std::atomic<uint64_t> who_covered{0};   // of the newest picture with who_known: Stage::id << 8 | 1 + how many of 9 points on the character, head to legs, lie behind something; 0: not seen yet
constexpr uint64_t kCovered = 1 + 7;            // so many: they are hidden
constexpr uint64_t kCoveredNew = 1 + 4;         // so many: not a place to go to (Stage::trial)
void stage_leave(uint32_t id);   // the stage with this id goes dark, the next one comes in from the dark
// What the player did with the view, one up for each finished action: the first steps tick off by it and the hands feel it.
struct Did {
    std::atomic<uint32_t> grabbed{0}, home{0};   // both grips moved the room; all as at the start
    std::atomic<uint32_t> turned{0}, zoomed{0}, behind{0}; // the camera stick: a step to a side; nearer or farther; both sticks tapped, behind the character
    std::atomic<uint32_t> refused{0};                      // a step that could not be done
    std::atomic<uint32_t> returned{0};                     // and will not again: Opt::Follows is on request
    std::atomic<uint32_t> flown{0};                        // a squeeze began to fly or to pull
};
inline Did did;
inline std::atomic<bool> who_away{false};                  // Stage, Opt::Follows on request: the character has been out of sight for a while, and the view stays
inline std::atomic<bool> body_air{false};                  // the player's body is off the ground
// The game's top screen (a menu, a dialog) takes touches now, so a controller may point at it. Written by the game's touch input every frame.
inline std::atomic<bool> menu_takes_touches{false};
inline std::atomic<bool> overlay_up{false};              // our own menu is drawn over the whole 2D
inline std::atomic<bool> sheet_up{false};                // the headset's own sheet is open: the game's 2D is away meanwhile
// One of the big menus is open: the views inside the world show it straight ahead, standing still, over a darker world. Written by the game layer every frame.
inline std::atomic<bool> menu_fills{false};
inline std::atomic<bool> near_one{false};                // somebody to talk to stands near the character; game layer, some times a second
enum class Over { Play, Talk, Screen };                  // what is on the game's stack of screens over the world: nothing, only a talk, anything else
inline std::atomic<Over> over{Over::Play};               // Screen: the 2D stays in one piece
inline std::atomic<bool> plus_drops{false};             // the bag or a box is open, where the game's plus moves or drops a whole stack at once: the menu button asks for a long press
inline std::atomic<bool> counter_apart{false};           // the frame rate counter has its own piece: it is drawn where the game has nothing
// There, at the picture's left edge: its right, top and bottom in parts of 65535 of the picture; right 0: it has no piece. on: the counter is switched on.
// One value: the eyes' thread reads it at any time, and a 0 for a moment would hang the panel somewhere else for a picture.
struct CounterAt {
    uint16_t right = 0, top = 0, bottom = 0, on = 0;
    static uint16_t part(float v) { return static_cast<uint16_t>(std::clamp(v, 0.f, 1.f) * 65535.f + 0.5f); }
    static float of(uint16_t v) { return static_cast<float>(v) / 65535.f; }
};
inline std::atomic<CounterAt> counter_at{CounterAt{}};
// Building with the controllers: each frame the headset says where a hand points and the game's input answers what is there. Room vectors are
// metres (Pose), world ones the game's units. The headset draws the beam, the outline and the preview from the answer; the game's side never draws.
struct Hand { bool there = false; float from[3] = {}, dir[3] = {}; bool trigger = false, grip = false, point = false, quiet = false; };   // room; point: it is the hand that points at the world now, one at most; quiet: only because a thing is out to place, or for the move of a trigger it just went to
struct Aim {
    enum class Kind : int { None, Block, Item, Actor, Ground };
    Kind kind = Kind::None;
    float at[3] = {};                      // where the ray meets it, world
    float lo[3] = {}, hi[3] = {};          // the box to outline, world
    float put_lo[3] = {}, put_hi[3] = {};  // the free cell a held block would go to, world; only with can_put
    bool can_take = false, can_put = false, in_reach = false;
    uint32_t took = 0, put = 0;            // count up when something was really grabbed or placed (haptics)
    uint32_t refused = 0;                  // counts up when a press of the hand could not do it
    uint32_t full = 0;                     // counts up, with refused, when the reason was a full bag
    uint32_t stuck = 0;                    // the same when the game did not give it up
    bool refuses = false;                  // that one: nothing says it can be taken, but the next squeeze tries again
    uint32_t look = 0, held = 0;           // what the outlined thing and the one in the hand look like: the same number, the same look; 0 unknown, none
};
constexpr uint32_t kLookPart = 0x10000;    // from here on a thing that is not one of the world's blocks: only its colour is known
bool hand(int side, Hand& out);            // 0 left, 1 right; false: no controller
bool on_screen(int side, float uv[2]);     // where it points on the big screen, in the picture (0..1, y down); false: past it, or no controller
bool stage(Stage& out);                    // the views inside: the Stage of the newest picture (stage_used)
void aim_set(int side, const Aim& aim);
bool aim(int side, Aim& out);
inline std::atomic<bool> move_meant{false};    // the finger has just come down on the trigger of the moves, or pulls it: where the move would go is to be seen
inline std::atomic<bool> far_move{false};      // the hand points at what only a move reaches: it is marked as if one were meant
inline std::atomic<bool> own_preview{false};   // the game itself shows the thing to place where it would go: no box of ours there
inline std::atomic<bool> marked{false};    // inside the world an outline of ours is round what a hand can reach: the game's own mark of its target stays out of the picture
// A press that will take or place something, counted the moment the button goes down, before the game knows: 0 the one that takes, 1 A. The outline and the hand answer to it at once.
inline std::atomic<uint32_t> presses[2] = {};
inline std::atomic<bool> out_to_place{false};             // a thing is in the hand or out to place
// What is in the hand, wherever it points, read from the game in each of its frames: nothing, a thing to place (the game's or the one our hand took), another one (food).
enum class InHand { Nothing, ToPlace, Other };
inline std::atomic<InHand> in_hand{InHand::Nothing};
inline std::atomic<bool> own_block{false};                // ... the one our hand took: the game itself knows of nothing in the hand
inline std::atomic<bool> item_verb{false};                // the game says what its A does with the thing in the hand: eats it; a material has no such word
// Where the character is, for what B is to the game: it surfs or the game offers it to now; it glides; anything else. The game's side, each frame.
enum class Body { Land, Water, Glide };
inline std::atomic<Body> body{Body::Land};
inline std::atomic<bool> grip_takes{false};               // the game's Y comes from a grip: one squeeze takes one thing
inline std::atomic<uint32_t> took_nothing{0};             // counts: the button that takes went down with nothing to take there and nothing the game offers for it
inline std::atomic<uint32_t> used_up{0};                  // counts: the last one of the thing in the hand went down, and the first press to place after that
inline std::atomic<uint32_t> called_off{0};               // counts: the second grip closed, what the first one alone had begun is not meant
inline std::atomic<uint64_t> offers_y{0};                 // when the game last showed its prompt for Y beside the player, qpc::now_ns
inline std::atomic<uint64_t> bar_stepped{0};              // when a button last chose another thing of the item bar, qpc::now_ns
inline std::atomic<uint32_t> game_frames{0};              // counts the frames in which the game's own input is read
// The headset's pointer over a menu, for the game's side: (u + 1) << 16 | v in 1/65535 of the picture, 0 none. menu_met counts the entries it came upon.
inline std::atomic<uint64_t> menu_point{0};
inline std::atomic<uint32_t> menu_met{0};
bool inside();                                            // the game's camera has been placed that way within the last moments
constexpr int kLeastReach = 3;
int reach();                                              // Stage::reach of the last one

// 2D that belongs to a place in the world (nxrt/vr_signs.h): the part of the picture it is in (left, top, right, bottom, 0..1), the place (world units).
// stand: over its place, or a card without one: at the rim for a few seconds, above the item bar, ahead of the eyes.
enum class Stand { Place, Rim, Bar, Ahead };
struct Sign { uint32_t id; float from[4], at[3]; bool over; Stand stand = Stand::Place; };   // id: not 0, the same one from picture to picture; over: it stands on the place, else around it
constexpr int kSigns = 9;
// talks: a talk's text belongs over the one at talker. What was up as the picture was made, not as it is shown: over, menu (menu_fills), closing: the menu is on its way out.
struct Signs { int count = 0; Sign sign[kSigns] = {}; bool talks = false; float talker[3] = {}; float me[3] = {}, tall = 0; Over over = Over::Play; bool menu = false, closing = false, wheel = false; };   // wheel: the round of moves
void signs_drawn(const Signs& signs);     // those of the game's frame now being made. Any of its threads, the last call of a frame counts
constexpr float kSignRows = 0.45f;        // the 2D's layer holds the signs below the picture, in that much of its height
inline std::atomic<float> answers_from{0.775f};   // right of kAnswers[0] a talk's own place (xr_panel_low) begins at this row

// The panel the 2D is on inside the world: upright, its middle, the way it faces (a turn about the vertical, 0 = straight ahead), half its size.
struct Panel {
    float mid[3] = {0, -0.1f, -2}, yaw = 0, half[2] = {1.1f, 0.62f}, tilt = 0;   // tilt as a Piece's, only while a screen is open
    // In play its layer shows the picture in pieces, each at its own place: from (left, top, right, bottom, 0..1 of the picture), tilt = its top
    // towards (+) or away from (-) the eyes. The rows above low are at their place on the panel. No pieces: all of it is.
    struct Piece { float from[4], mid[3], yaw, tilt, half[2], cover = 1, lose = 0; } piece[8 + kSigns] = {};
    // eye: 0 for both, 1 only the left one sees it, 2 the right one. lose: when there are more than a headset shows, the greatest goes first (vr_signs.h keep_pieces)
    int pieces = 0, signs = 0;   // the first `signs` of them are signs: their rows are past 1, in the layer's own part for them
    float low = 1;
};
constexpr float kBarFrom = 0.70f;   // the picture's rows from here down are the item bar, the move dial and the button hints; in a talk its text,
constexpr float kAnswers[2] = {0.655f, 0.775f};   // but right of the first its list of answers comes down to the second
// Where a point of the game's picture (-1..1, y up) lies on the panel, seen from the head the picture was made for: on it, or on its edge on
// that side. cut: down to which row (0..1) the picture is at its place on the panel, 1 = all of it. Game thread. False outside those views.
bool on_panel(const float picture[2], float panel[2], float* cut);
}  // namespace nxrt::vr
