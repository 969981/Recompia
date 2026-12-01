// SPDX-License-Identifier: GPL-3.0-or-later
// The rows of the notice posters (pkp_coop_posters.h): every call site of the contents notifier 0x1353a0, 39 in all, by the notifier's
// return address (RE-Q2-Q4.md Q2 table; main offsets). Included by pkp_coop_posters.cpp.
//
// A poster that is not forwarded says why in its last field. The rule that sorts them:
//   forwarded      a player-local action of the notifying player that the group's story may wait on (an event ended, an object used,
//                  an item got or used, a move used, a feed), and no poster-side test other than the visitor's that a member passes
//   own hook       the notice is a feed's own (pkp_coop_feed.cpp: a talk, a feed: they carry a creature)
//   not forwarded  per player (stage entry, input mode, UI, own clock), the authority's own world upkeep (the poster skips on a
//                  visitor by design), or a poster whose caller has a role branch not read yet (RE Q2: kinds 3, 5, 7, 8, 12, 20..23,
//                  31 wait for a two-level caller read, one row each); a row turned on is one line here
// A row's gap: a member forwards at most one notice of the row per gap seconds (the instants fire many times a second while mining or
// moving; the intents' queue takes one apply a frame). Rows without a gap forward every notice.
// A forwarded row without kLasting is posted once: the notice is an instant (a pickup, a move, a hit), so a post no record takes is
// lost as the game loses it, and the intent retires.
// A per-player row (LOCAL) is not forwarded either: the records its notice queues act on the notifying process's own player (a
// stage entry's warps, RE-Q7-Q9 Q9.2), so they run on every process with no record claim (pkp_coop_claims.cpp).
// Argument sources: B(offset, size, max) a field of the notice block (SC + offset), R(register, size, max) a register of the poster at
// its entry, A(register) a register holding &u16 actor id. max: the poster's own bound (value 1..max; 0: none checked here).

// ---- 0: a stage's entry ----
LOCAL("stage entry", 0xb4240, 0xb44a0, 0, "per player: its own stage entry")
// ---- 1: talked to (an own hook: a creature) ----
NO("talked to", 0x1355ec, 0x135680, 1, "own hook (on_talked_to: carries the creature)")
// ---- 2: an event ended ----
{"ended scene", 0x1356b8, 0x135700, 2, 5, kForward | kLasting | kDedupe, 0, layout::kCondSceneEnded, 0, -1, -1, 1,
 {B(0x11aaf2, 2, 0xbb7)}, ""},
{"ended id", 0x135720, 0x135768, 2, 5, kForward | kLasting | kDedupe, 0, layout::kCondIdEnded, 0, -1, -1, 1,
 {B(0x11aaf4, 2, 0x3e7)}, ""},
// The RE table says "no" (unique request steps ride the request share); kept forwarded as it was, with the same dedupe (decision R12x-1).
{"ended n", 0x135788, 0x1357d0, 2, 5, kForward | kLasting | kDedupe, 0, 0, -1, -1, -1, 1, {B(0x11aaf6, 1, 5)}, ""},
// ---- 3 ----
NO("scene and character", 0x1357f0, 0x135854, 3, "caller's role branch not read (RE Q2)")
// ---- 4: a value (< 500) ----
{"kind 4", 0x135874, 0x1358bc, 4, 7, kForward, 0, 0, -1, -1, -1, 1, {B(0x11aafa, 2, 0)}, ""},
// ---- 5: an object placed (pkp_coop_placement.cpp has its own hook on 0x13596c) ----
NO("block placed", 0x1358dc, 0x135934, 5, "caller's role branch not read (RE Q2)")
NO("object placed", 0x13596c, 0x1359d8, 5, "own hook (placement::on_placed_notice: the host's world places it)")
// ---- 6 ----
{"kind 6", 0x135a18, 0x135a60, 6, 9, kForward, 0, 0, -1, -1, -1, 1, {B(0x11aae6, 2, 0)}, ""},
// ---- 7 ----
NO("kind 7 block", 0x135a84, 0x135ad8, 7, "caller's role branch not read (RE Q2)")
NO("kind 7 object", 0x135b00, 0x135b54, 7, "caller's role branch not read (RE Q2)")
NO("kind 7 move", 0x1360f0, 0x13614c, 7, "caller's role branch not read (RE Q2)")
// ---- 8 ----
NO("kind 8", 0x136174, 0x1361ac, 8, "caller's role branch not read (RE Q2)")
// ---- 9: the authority's world upkeep ----
NO("kind 9 (0x17d6b4)", 0x17d6b4, 0x17d86c, 9, "world upkeep: the poster skips on a visitor by design")
NO("kind 9 (0x1f21b8)", 0x1f21b8, 0x1f25fc, 9, "world upkeep: the poster skips on a visitor by design")
// ---- 10, 11: an item got, an item used ----
{"item got", 0x135b7c, 0x135bc8, 10, 30, kForward, 0.25, 0, -1, -1, -1, 1, {B(0x11aad0, 2, 0)}, ""},
{"item used", 0x135bec, 0x135c38, 11, 31, kForward, 0.25, 0, -1, -1, -1, 1, {B(0x11aad0, 2, 0)}, ""},
// ---- 12 ----
NO("kind 12", 0x135c5c, 0x135cd0, 12, "caller's role branch not read (RE Q2)")
// ---- 14: an object used ----
{"used with mode", 0x135cf4, 0x135d64, 14, 14, kForward | kLasting, 0, layout::kCondUsedMode, 1, 0, 2, 3,
 {B(0x11aad6, 2, 0x1ff), B(0x11aad4, 2, 0xfff), B(0x11aad8, 4, 3)}, ""},
{"used", 0x135d80, 0x135ddc, 14, 15, kForward | kLasting, 0, layout::kCondUsed, 1, 0, -1, 2,
 {B(0x11aad6, 2, 0x1ff), B(0x11aad4, 2, 0xfff)}, ""},
// ---- 15 ----
{"kind 15", 0x135e00, 0x135e48, 15, 16, kForward, 0, 0, -1, -1, -1, 1, {B(0x11ab12, 2, 0)}, ""},
// ---- 17: the authority's world upkeep ----
NO("kind 17", 0x1f9f60, 0x1fa098, 17, "world upkeep: the poster skips on a visitor by design")
// ---- 18: a move used ----
{"move used", 0x135e6c, 0x135eb4, 18, 19, kForward, 0.5, 0, -1, -1, -1, 1, {B(0x11ab0c, 1, 0)}, ""},
// ---- 19: a move hits ----
// 0x135ed8 returns at the visitor test (and the resident test) before it writes the block: forwarded from its entry (move, flag,
// &actor id). The game's own counter (u32 SC+0x11ab1c, set to 2 after a post, counted down by the tick 0xb50a0) rate-limits it where
// it posts; a member never posts, so the row's gap does (decision R12x-2: one a second).
{"move hit creature", 0x135ed8, 0x135fc8, 19, 20, kForward | kEntry, 1.0, 0, -1, -1, -1, 3, {R(1, 1, 0), R(2, 1, 0), A(3)}, ""},
{"move hit object", 0x135fe8, 0x136044, 19, 20, kForward, 0.5, 0, -1, -1, -1, 2, {B(0x11ab0c, 1, 0), B(0x11aae6, 2, 0)}, ""},
{"move hit block", 0x13606c, 0x1360c8, 19, 20, kForward, 0.5, 0, -1, -1, -1, 2, {B(0x11ab0c, 1, 0), B(0x11aae4, 2, 0)}, ""},
// ---- 20..23 ----
NO("kind 20", 0x1361c4, 0x13620c, 20, "caller's role branch not read (RE Q2)")
NO("kind 21", 0x136230, 0x136278, 21, "caller's role branch not read (RE Q2)")
NO("kind 22", 0x13629c, 0x1362e4, 22, "caller's role branch not read (RE Q2)")
NO("building done", 0x136308, 0x13634c, 23, "own hook (pkp_coop_builddone.cpp: the authority raises it for a member's building)")
// ---- 25, 26 ----
{"kind 25", 0x136370, 0x1363b8, 25, 26, kForward, 0, 0, -1, -1, -1, 1, {B(0x11ab11, 1, 0)}, ""},
{"kind 26", 0x1363dc, 0x136470, 26, 27, kForward | kEntry, 0, 0, -1, -1, -1, 1, {A(1)}, ""},
// ---- 27, 28 ----
LOCAL("kind 27", 0x1364a4, 0x1364dc, 27, "per player: input mode")
LOCAL("pane", 0x1364f4, 0x13652c, 28, "per player: its own UI pane")
// ---- 29: fed (an own hook: a creature, its eat) ----
NO("fed", 0x136548, 0x13661c, 29, "own hook (on_fed: carries the creature and its eat)")
// ---- 30, 31, 35 ----
NO("kind 30", 0x13664c, 0x1366e0, 30, "already reaches the authority: talk-end event 0x1e via 0x2197a0")
NO("kind 31", 0x13a2b8, 0x13a3f8, 31, "effect-command flag setters: whether they run on the authority for a member is unread (RE Q2)")
LOCAL("kind 35", 0x1f97d0, 0x1f9a58, 35, "per player: its own clock")
