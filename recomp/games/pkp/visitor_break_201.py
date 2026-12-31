# SPDX-License-Identifier: GPL-3.0-or-later
"""Breaking a block, and the other world edits a visitor asks the server for, in the client's own game code.

Apply once to a fresh client copy of main's generated sources, before they are compiled. The server takes no part in it.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lift_edit import Lift, Only          # noqa: E402

lift = Lift(__file__, sys.argv[1], [
    (0xc56e0, 0xc56e0, 0xbb640),
    (0x14193c, 0x14193c, 0x12f334),
    (0x148104, 0x148104, 0x135a84),
    (0x148180, 0x148180, 0x135b00),
    (0x149d80, 0x14a4d0, 0x137620),
    (0x14a564, 0x14a564, 0x137df8),
    (0x14a5a0, 0x14a5a0, 0x137e20),
    (0x14ab70, 0x14ab70, 0x138368),
    (0x14ae00, 0x14ae00, 0x138610),
    (0x14b2d0, 0x14b2d0, 0x138770),
    (0x14ae30, 0x14ae30, 0x1387e8),
    (0x14c054, 0x14c054, 0x139880),
    (0x14c080, 0x14c080, 0x1387b0),
    (0x190680, 0x190768, 0x17c520),
    (0x190800, 0x190808, 0x17c68c),
    (0x190844, 0x190844, 0x17c9b0),
    (0x190a00, 0x190a00, 0x17c9b4),
    (0x190cc4, 0x190d34, 0x17cb20),
    (0x1936f8, 0x1938a4, 0x17f398),
    (0x193b78, 0x193c60, 0x17f818),
    (0x193d3c, 0x193e54, 0x17f9d8),
    (0x193fdc, 0x193fdc, 0x17fc74),
    (0x1940f8, 0x194148, 0x17fd8c),
    (0x1b4420, 0x1b464c, 0x19fe80),
    (0x209084, 0x209084, 0x1f2784),
    (0x209380, 0x209380, 0x1f2a80),
    (0x20a1b4, 0x20a1b4, 0x1f38b4),
    (0x229b20, 0x229ff8, 0x211de0),
    (0x22a40c, 0x22a65c, 0x2126c8),
    (0x22c6b8, 0x22c6b8, 0x214974),
    (0x276c88, 0x276c98, 0x257e44),
    (0x27ede4, 0x27ede4, 0x25af7c),
    (0x2f70a0, 0x2f70a0, 0x2cb584),
    (0x39dd20, 0x39e9e4, 0x3694c0),
    (0x471900, 0x471f28, 0x426560),
    (0x472260, 0x472260, 0x426ec0),
    (0x476708, 0x477c74, 0x42b188),
    (0x477d20, 0x477d20, 0x42c798),
    (0x478060, 0x478060, 0x42c8a0),
    (0x604ac0, 0x604cb8, 0x59d4c0),
    (0x605014, 0x605014, 0x59da10),
    (0x605378, 0x605914, 0x59dd78),
    (0x605a84, 0x605ad8, 0x59e480),
    (0x606700, 0x606e88, 0x59f100),
    (0x608700, 0x6087e8, 0x5a1100),
    (0x74d614, 0x74d9c4, 0x6cb454),
    (0x77d814, 0x77d814, 0x6fa330),
    (0x77f03c, 0x77f03c, 0x6fc474),
    (0x7edd00, 0x7edd00, 0x764030),
    (0x7ee0a0, 0x7ee0a0, 0x7643cc),
    (0x7ee148, 0x7ee1e4, 0x76446c),
    (0x7ee5d4, 0x7ee6f8, 0x7648ec),
    (0xa99c70, 0xa99c70, 0x9c0810),
    (0xa9a9f0, 0xa9a9f0, 0x9c1590),
])
v = lift.v
if lift.version == 300:
    # The break of a relic that a first hit has loosened. Only traced in 3.0.0.
    lift.moved.append((0xa4a090, 0xa4a368, 0xa4a090))
    # What Water Gun fills: the bathtub, the water basin and their sibling, each its callback and the step it asks.
    lift.moved += [(first, last, first) for first, last in ((0x826220, 0x826744), (0x827f9c, 0x827fc4), (0x865bc0, 0x866058),
                                                            (0x866b7c, 0x866ba8), (0x8e13dc, 0x8e18dc), (0x8e2654, 0x8e26e0))]

# The visitor's role is decided at two sites. Without them the edits below would let the host's part of the game run here.
lift.once(0x276c88, "nx_site_midhook(c, 0x7100276c98ULL)")
lift.once(0x14a5a0, "nx_site_midhook(c, 0x710014ae00ULL)")

EDITED = v((0xa4a090,), ()) + (0x149d80, 0x14a5a0, 0x14ae00, 0x190680, 0x1936f8, 0x193b78, 0x1b4420, 0x209084, 0x229b20, 0x39dd20, 0x471900, 0x472260,
          0x476708, 0x604ac0, 0x605378, 0x606700, 0x608700, 0x74d614, 0x77d814, 0x7edd00, 0x7ee5d4, 0xa99c70, 0xa9a9f0)

if lift.version == 300:
    # The feather's Water Gun callback has only been traced in 3.0.0.
    lift.moved.append((0x852018, 0x8521d8, 0x852018))
    EDITED += (0x852018,)
    # Objects that water takes away or turns into another one, and the step that carries out what they asked for.
    lift.moved += [(0x7f7b80, 0x7f7fa4, 0x7f7b80), (0x809140, 0x809140, 0x809140), (0x81f5e0, 0x81fc48, 0x81f5e0)]
    EDITED += (0x7f7b80, 0x81f5e0)
    # The game's test whether a hit cell can break, for the log only.
    lift.moved.append((0x452468, 0x452b9c, 0x452468))
    EDITED += (0x452468,)

# The static terminal target supplies these functions. Never use this archive
# for the dedicated server, solo executable, or a shared runtime DLL.
lift.top(EDITED, """#include <nxrecomp/ctx.h>
extern "C" void pkp_cut_trace(uint64_t, uint32_t, uint32_t, uint32_t, uint64_t, bool);
extern "C" bool pkp_terminal_applying();
extern "C" int pkp_leaf_begin(const Ctx*);
extern "C" bool pkp_leaf_active(const Ctx*);
extern "C" bool pkp_leaf_refuse_break(const Ctx*, const char*, uint32_t);
extern "C" bool pkp_leaf_blocked(const Ctx*);
extern "C" void pkp_leaf_cell(const Ctx*);
extern "C" void pkp_leaf_end();
extern "C" bool pkp_leaf_writer(const Ctx*);
extern "C" bool pkp_leaf_result(const Ctx*, uint64_t, const char*);
extern "C" bool pkp_begin_water(const Ctx*);
extern "C" bool pkp_begin_spray(const Ctx*);
extern "C" bool pkp_pending_edit(uint64_t, uint64_t, uint32_t, bool);
extern "C" bool pkp_take_edit(const Ctx*, uint32_t*, uint64_t*);
extern "C" bool pkp_begin_till(const Ctx*, uint64_t, uint32_t);
extern "C" bool pkp_in_till(const Ctx*);
extern "C" void pkp_end_edit(const Ctx*);
extern "C" bool pkp_in_water(const Ctx*);
extern "C" void pkp_water_relic(const Ctx*);
extern "C" bool pkp_water_broke(const Ctx*);
extern "C" bool pkp_probe_water(const Ctx*);
extern "C" void pkp_capture_activation(const Ctx*, uint64_t);
extern "C" bool pkp_visitor_volume(const Ctx*);
extern "C" bool pkp_begin_impact(Ctx*);
extern "C" bool pkp_part_contact(const Ctx*);
extern "C" void pkp_part_hit(const Ctx*);
extern "C" void pkp_part_send(const Ctx*, uint64_t, uint64_t);
extern "C" void pkp_part_replace(const Ctx*, uint64_t);
extern "C" void pkp_part_queued(const Ctx*, uint64_t);
extern "C" bool pkp_queued_begin(const Ctx*, uint64_t);
extern "C" void pkp_queued_end(const Ctx*, bool);
extern "C" bool pkp_queued_part(const Ctx*);
extern "C" void pkp_end_impact(Ctx*);
extern "C" void pkp_break_stop(const Ctx*, const char*, unsigned);
extern "C" bool pkp_break_leaf(const Ctx*);
extern "C" bool pkp_break_scratch(const Ctx*);
extern "C" bool pkp_break_writer(const Ctx*);
extern "C" void pkp_send_break(const Ctx*);
extern "C" bool pkp_liquid_begin(const Ctx*);
extern "C" void pkp_liquid_end(const Ctx*);
extern "C" bool pkp_break_shown(const Ctx*);
extern "C" void pkp_cell_asked(const Ctx*);
extern "C" void pkp_cell_reason(const char*, unsigned);
extern "C" void pkp_cell_verdict(bool);
""")

lift.after(0x471900, "x30 = 0x7100471e10ULL;", """
    if (rd8(x29 - 12) == 7)
      pkp_cut_trace(x29 - 52, rd32(x31 + 44), (uint32_t)x0, rd32(x29 - 80), rd64(x25 + 8), false);""")
charge = "x30 = 0x7100471f28ULL;"
lift.change(0x471900, charge, """if (rd8(x29 - 12) == 7)
    pkp_cut_trace(x29 - 52, rd32(x31 + 44), (uint32_t)x2, rd32(x29 - 80),
                  rd64(x25 + 8), true);
  """ + charge)
entry = "if (nx_hook_entry(c, 0x7100472260ULL)) return;"
lift.change(0x472260, entry, "if (!pkp_visitor_volume(c) && nx_hook_entry(c, 0x7100472260ULL)) return;")

# Write ownership never depends on cast eligibility. An unmatched impact
# returns before the prologue. A matched one never reaches the drop and history tail.
entry = "if (nx_hook_entry(c, 0x7100476708ULL)) return;"
lift.change(0x476708, entry, entry + """
  const bool visitor = !pkp_terminal_applying();
  if (visitor && !pkp_begin_impact(c)) return;
  struct ImpactEnd {
    Ctx* ctx;
    ~ImpactEnd() { if (ctx) pkp_end_impact(ctx); }
  } impact_end{visitor ? c : nullptr};""")
# Magnet Rise Break (0x10017) and Hold to Retrieve (0x2017) enter L_7100476e6c to send RequestResourceUse kind 0x14
# via kResUseSend (0x22c6b8) instead of ChangeBlock. Let the native send run and record its outcome in impact.stop.
lift.change(0x476708, "f_710022c6b8(c);",
            'f_710022c6b8(c); if (visitor) pkp_break_stop(c, (c->x[0] & 1) ? "res-use-sent" : "res-use-unsent", 0);')
# Once the request is out, the native tail runs as it does for a visitor online: rumble, the break effect and the message that shows it to
# the others. The hit table, drops and history stay with the server.
label = "L_71004773e0:"
lift.change(0x476708, label, label + " if (visitor && !pkp_break_shown(c)) goto L_7100477d20;\n ")
hits = "if ((uint32_t)x27 == 0) goto L_7100477584;"
lift.change(0x476708, hits, "if (visitor) goto L_710047758c;\n  " + hits)
drops = "if ((uint32_t)x8 != 0) goto L_710047795c;"
lift.change(0x476708, drops, "if (visitor) goto L_710047795c;\n  " + drops)
label = "L_7100477b28:"
lift.change(0x476708, label, label + " if (visitor) goto L_7100477c74;\n ")
# Whether the hit cell holds a block or an object is the game's own question. Only its way of objects passes this first test of the object.
call = "x30 = 0x7100476be0ULL;"
lift.change(0x476708, call, "if (visitor) pkp_part_hit(c);\n  " + call)
lift.change(0x476708, "f_710020a1b4(c);", "if (!visitor) f_710020a1b4(c);")

# Keep native register spills around skipped calls. The lifter omits stores
# for unchanged registers, so publish the live record and frames at each call.
lift.change(0x476708, "f_7100a99c70(c);", "c->x[25] = x25; c->x[31] = x31; f_7100a99c70(c);")
entry = "if (nx_hook_entry(c, 0x7100a99c70ULL)) return;"
lift.change(0xa99c70, entry, entry + """
  const bool visitor = !pkp_terminal_applying();
  if (visitor && !pkp_break_leaf(c)) return;""")
for call in ("f_71000c56e0(c);", "f_7100148104(c);"):
    lift.change(0xa99c70, call, "if (!visitor) " + call)
lift.change(0xa99c70, "f_7100193b78(c);", "c->x[29] = x29; c->x[31] = x31; f_7100193b78(c);")

# Only the table-backed variant can reach the request writer. Under water the game puts the liquid around the block in its place and says so
# in the request; the host's receiver then does what follows the writer.
entry = "void f_7100193b78(Ctx *__restrict c) {"
lift.change(0x193b78, entry, entry + """
  const bool visitor = !pkp_terminal_applying();
  if (visitor && !pkp_break_scratch(c)) return;""")
lift.change(0x193b78, "L_7100193c60:", "L_7100193c60: if (visitor && !pkp_part_contact(c)) goto L_71001940f8;\n ")
for label in ("L_7100193fdc:",):
    lift.change(0x193b78, label, label + " if (visitor) goto L_71001940f8;\n ")
call = "x30 = 0x7100194148ULL;"
lift.change(0x193b78, call, "c->x[29] = x29; c->x[31] = x31; " + call)
lift.after(0x193b78, call, "\n  if (visitor) goto L_71001940f8;")

# The end of the way of objects. The edits below leave it before it changes the world here.
lift.change(0x476708, "f_7100478060(c);", "c->x[29] = x29; c->x[31] = x31; f_7100478060(c);")
# A part that turns into another one, or gives something and stays: the game's writer has a visitor arm that asks the host and changes
# nothing here. Enter it as an online visitor would. The host's writer records the growth of the new part, so the visitor does not.
online = "if ((uint32_t)x9 == 0) goto L_71001b4524;"
lift.change(0x1b4420, online, "const bool visitor = !pkp_terminal_applying() && (pkp_part_contact(c) || pkp_in_water(c) || pkp_queued_part(c));\n  if (visitor) goto visitor_arm;\n  " + online)
role = "if (((x8 >> 2) & 1) == 0) goto L_71001b4524;"
lift.change(0x1b4420, role, role + "\n  visitor_arm:")
role = "if (((x0 >> 0) & 1) == 0) goto L_71001b464c;"
lift.change(0x1b4420, role, "if (visitor) goto L_71001b464c;\n  " + role)
lift.change(0x1b4420, "f_71002f70a0(c);",
       "if (visitor) { c->x[29] = x29; c->x[31] = x31; pkp_part_replace(c, x0); } else f_71002f70a0(c);")
lift.change(0x209084, "f_7100209380(c);", "if (!pkp_part_contact(c)) f_7100209380(c);")
lift.change(0xa9a9f0, "f_7100148180(c);", "if (!pkp_part_contact(c)) f_7100148180(c);")
lift.change(0xa9a9f0, "f_7100193b78(c);",
       "c->x[29] = x29; c->x[31] = x31; f_7100193b78(c);")
lift.change(0x193b78, "f_7100149d80(c);",
       "c->x[29] = x29; c->x[31] = x31; f_7100149d80(c); if (visitor) goto L_71001940f8;")
entry = "if (nx_hook_entry(c, 0x7100149d80ULL)) return;"
lift.change(0x149d80, entry, """const bool visitor = !pkp_terminal_applying();
  if (visitor && !pkp_queued_part(c) && (!pkp_part_contact(c) || c->x[30] != 0x7100193d3cULL)) return;
  if (!visitor && nx_hook_entry(c, 0x7100149d80ULL)) return;""")
mode = "if (((x8 >> 1) & 1) != 0) goto L_710014a13c;"
lift.change(0x149d80, mode, "if (visitor) x8 = (x8 & ~2ULL) | 4ULL;\n  " + mode)
for target in ("14a18c", "14a194", "14a13c", "14a4d0"):
    label = f"L_7100{target}:"
    lift.change(0x149d80, label, label + " if (visitor) goto L_710014a564;\n ")
lift.change(0x149d80, "f_71002f70a0(c);",
       "if (visitor) pkp_part_send(c, x0, x29); else f_71002f70a0(c);")

# Identify the exact pre-writer exit in the transformed shard, including native
# early returns. Leave each original condition, register spill and restore intact.
for function, end, target, stage in (
    (0x476708, "L_71004773e0:", "goto L_7100477d20;", "impact"),
    (0x193b78, "L_71001940f8:", "goto L_71001940f8;", "scratch"),
):
    before, label, rest = lift.body(function).partition(lift.t(end))
    target = lift.t(target)
    lift.set(function, before.replace(target, f'{{ if (visitor) pkp_break_stop(c, "{stage}", __LINE__); {target} }}') + label + rest)

# Unrelated calls retain the normal wall. Only a verified request can run
# the visitor writer, and every local commit path exits at the native restore.
# A verified liquid uptake or release runs the same visitor arm as a
# dry capture: its sender never sends. The guard ends that scope on every
# return, including the native early exits, so no context outlives the call.
entry = "if (nx_hook_entry(c, 0x710014a5a0ULL)) return;"
lift.change(0x14a5a0, entry, """const bool visitor = !pkp_terminal_applying();
  const bool writer = pkp_break_writer(c);
  const bool liquid = !writer && visitor && pkp_liquid_begin(c);
  struct LiquidEnd {
    const Ctx* ctx;
    ~LiquidEnd() { if (ctx) pkp_liquid_end(ctx); }
  } liquid_end{liquid ? c : nullptr};
  if (!writer && !liquid && (nx_hook_entry(c, 0x710014a5a0ULL) || visitor)) return;""")
for lr in ("14ab70", "14b2d0"):
    call = f"x30 = 0x7100{lr}ULL;"
    lift.change(0x14a5a0, call, "if (visitor) goto L_710014c054;\n  " + call)
for label in ("L_710014c080:", "L_710014ae30:"):
    lift.change(0x14a5a0, label, label + " if (visitor) goto L_710014c054;\n ")
lift.change(0x14a5a0, "f_71002f70a0(c);", """if (visitor) {
      c->x[24] = x24; c->x[%s; c->x[29] = x29; c->x[31] = x31;
      pkp_send_break(c);
    } else f_71002f70a0(c);""" % v("26] = x26", "27] = x27"))

# Separate bodies continue the writer in the middle, and they too contain the apply and send arms. None of them is the original scoped
# writer. Where the generated code cuts the function differs per version: every body that starts one of those arms is closed. The others
# are only reached from these.
flags = "NxF F = {c->N, c->Z, c->C, c->V, 0, 0};"
leave = "goto L_710014c054;"
call = "{ f_710014c054(c); return; }"
for body, out in v(((0x14ae00, leave), (Only(0x14ae30), call), (Only(0x14c0a8), call)), ((0x14ae00, leave), (Only(0x1387e4), leave))):
    lift.change(body, flags, flags + "\n  if (!pkp_terminal_applying()) " + out)

# Diagnostic Water Gun stays in the original timeline, target loop and
# material resolver. Only an admitted own-player execution gets this scope.
entry = "if (nx_hook_entry(c, 0x7100608700ULL)) return;"
lift.change(0x608700, entry, entry + """
  if (!pkp_begin_water(c)) { c->x[0] = 0; return; }
  struct WaterEnd {
    const Ctx* ctx;
    ~WaterEnd() { pkp_end_edit(ctx); }
  } water_end{c};""")
lift.change(0x608700, "f_710039dd20(c);", "f_710039dd20(c); goto L_71006087e8;")
# Water of the own body that no Water Gun action throws (as a Pokemon) opens its scope here, for this one step.
lift.enter(0x39dd20, """
  struct SprayEnd {
    const Ctx* ctx;
    ~SprayEnd() { if (ctx) pkp_end_edit(ctx); }
  } spray_end{pkp_begin_spray(c) ? c : nullptr};
  const bool water = pkp_in_water(c);""")
lift.enter(0x190680, "\n  const bool water = pkp_in_water(c);")

# Only admit callbacks whose activation goes through the visitor sender below.
call = "x30 = 0x710039e194ULL;"
lift.change(0x39dd20, call, "if (water && !pkp_probe_water(c)) goto L_710039e79c;\n  " + call)
callback = "uint64_t t = x8; x30 = 0x710039e234ULL;"
other = "x8 != 0x71007ee5d4ULL"
if lift.version == 300:
    other += " && x8 != 0x7100852018ULL"
    # The feather checks its own anchor and flames, then asks for the same activation change as a campfire.
    # A visitor skips both host-only effects after the request and returns through the normal success path.
    lift.after(0x852018, "x30 = 0x7100852190ULL;", " if (pkp_probe_water(c)) goto water_sent;")
    lift.after(0x852018, "x30 = 0x71008521d8ULL;", "\nwater_sent:")
    # Mud, and the other objects of its class, put their own removal or change into the game's list and may change the ground below. The
    # next step of the objects works that list off through the two part writers, whose visitor arms ask the host. The action is over by
    # then, so its number is kept with the entry. A lamp's switch (kind 0x1c6) reads and starts more here and keeps to the way it had.
    other += " && x8 != 0x710081f5e0ULL"
    lift.enter(0x81f5e0, "\n  const bool water = pkp_in_water(c);")
    lift.change(0x81f5e0, "L_710081f6a0:", "L_710081f6a0: if (water) goto L_710081f610;\n ")
    for lr in ("81f770", "81f80c", "81fac0", "81fb8c", "81fc48"):
        lift.change(0x81f5e0, "f_7100809140(c);", "f_7100809140(c); if (water) pkp_part_queued(c, c->x[19]);", line=f"x30 = 0x7100{lr}ULL;")
    for lr, writer in (("7f7ef0", "f_71001b4420(c);"), ("7f7fa4", "f_7100149d80(c);")):
        lift.change(0x7f7b80, writer, "{ const bool own = pkp_queued_begin(c, x29 - 16); " + writer + " pkp_queued_end(c, own); }",
                    line=f"x30 = 0x7100{lr}ULL;")
    # Bathtub (0x827f9c -> 0x826220), water basin (0x866b7c -> 0x865bc0) and their fill-with-water sibling (0x8e2654 -> 0x8e13dc)
    # ask for SyncPartsActivate with desired=1, then return on a visitor. Skip the local flag write, host-only effects and local
    # event notice when probing so the server's activation stream drives the fill for everyone.
    for cb, helper, cb_call, cb_end, store_ctx, store_line, send_lr, helper_end in (
        (0x827f9c, 0x826220, "x30 = 0x7100827fc4ULL;", "x31 = c->x[31]; {  uint64_t a = x31 + (uint64_t)32LL;",
         "if (((x21 >> 0) & 1) == 0) goto L_710082658c;\n  x8 = (uint32_t)(0x1ULL);\n  x0 = (uint64_t)(0ULL | x22);\n  ",
         "{  uint64_t a = x19 + 68ULL; wr8(a, (uint32_t)x8);  }", "x30 = 0x7100826454ULL;", "L_7100826744"),
        (0x866b7c, 0x865bc0, "x30 = 0x7100866ba8ULL;", "x31 = c->x[31]; {  uint64_t a = x31 + (uint64_t)48LL;",
         "x21 = c->x[21]; if (((x21 >> 0) & 1) == 0) goto L_7100865ea8;\n  x8 = (uint32_t)(0x1ULL);\n  x0 = (uint64_t)(0ULL | x22);\n  ",
         "x19 = c->x[19]; {  uint64_t a = x19 + 40ULL; wr8(a, (uint32_t)x8);  }", "x30 = 0x7100865de8ULL;", "L_7100866058"),
        (0x8e2654, 0x8e13dc, "x30 = 0x71008e2688ULL;", "L_71008e26e0:",
         "L_71008e15ec: x8 = (uint32_t)(0x1ULL);\n  x0 = (uint64_t)(0ULL | x22);\n  ",
         "x19 = c->x[19]; {  uint64_t a = x19 + 37ULL; wr8(a, (uint32_t)x8);  }", "x30 = 0x71008e1604ULL;", "L_71008e18dc"),
    ):
        other += f" && x8 != 0x7100{cb:06x}ULL"
        lift.enter(cb, "\n  const bool probe = pkp_probe_water(c);")
        lift.after(cb, cb_call, " if (probe) goto water_fill_done;")
        lift.change(cb, cb_end, "water_fill_done:\n  " + cb_end)
        lift.enter(helper, "\n  const bool probe = pkp_probe_water(c);")
        lift.change(helper, store_ctx + store_line, store_ctx + "if (!probe) { " + store_line + " }")
        lift.after(helper, send_lr, f" if (probe) goto {helper_end};")
lift.change(0x39dd20, callback, "if (water && " + other + ") goto L_710039e79c; " + callback)
# From there the worker goes on as it is: an object in the way passes the water to the ground below it, and is watered itself when that
# ground takes none.

# Visitor family 1 uses the original lit check. No timer, effects, events or
# local activation store. The callback's common tail also emits an event.
for function in (0x7ee5d4, 0x7edd00, 0x1936f8):
    lift.enter(function, "\n  const bool probe = pkp_probe_water(c);")
family = "if (fx_cc_sub32(F, 0)) goto L_71007ee638;"
lift.change(0x7ee5d4, family, "if (probe && (uint32_t)x8 != 1) goto L_71007ee6f8;\n  " + family)
take = "x8 = (uint64_t)(%sULL);" % v("0x7103852000", "0x71036ca000")
lift.change(0x7ee5d4, take, "if (probe) goto L_71007ee6f8;\n  " + take)
store = "x19 = c->x[19]; {  uint64_t a = x19 + 40ULL; wr8(a, 0U);  }"
lift.change(0x7edd00, store, "if (!probe) { " + store + " }")
lift.change(0x7edd00, "L_71007ee148:", "L_71007ee148: if (probe) goto L_71007ee1e4;\n ")
lift.after(0x7edd00, "x30 = 0x71007ee0a0ULL;", " if (probe) goto L_71007ee1e4;")

# Enter only the visitor sender, with all original stage and record checks.
gate = "x2 = c->x[2]; if (((x2 >> 0) & 1) == 0) goto L_710019373c;"
lift.change(0x1936f8, gate, "if (probe && ((x19 & ~1ULL) || c->x[2])) goto L_71001938a4;\n  " + gate)
gate = "if (x8 == 0) goto L_710019375c;"
lift.change(0x1936f8, gate, "if (probe) { if (!x8) goto L_71001938a4; goto L_7100193774; }\n  " + gate)
lift.change(0x1936f8, "f_7100276c88(c);", "if (probe) c->x[0] = 1; else f_7100276c88(c);")
gate = "if (((x8 >> 1) & 1) != 0) goto L_710019388c;"
lift.change(0x1936f8, gate, "if (probe) x8 = (x8 & ~2ULL) | 4ULL;\n  " + gate)
# Preserve the register spills for the constructor's later reloads.
lift.change(0x1936f8, "f_710027ede4(c);", "if (probe) c->x[0] = 0; else f_710027ede4(c);", line="x30 = 0x7100193834ULL;")
lift.change(0x1936f8, "f_71002f70a0(c);",
       "if (probe) { pkp_capture_activation(c, x31); goto L_71001938a4; } else f_71002f70a0(c);")
# A loosened relic in the way of the water breaks. The game's own break runs and asks the server; the rumble and the tip that follow come
# only once it was asked. The drop, the block and the find stay with the server.
if lift.version == 300:
    lift.change(0x39dd20, "L_710039e7c4:", "L_710039e7c4: if (water) pkp_water_relic(c);\n ")
    call = "x30 = 0x710039e850ULL;"
    lift.change(0x39dd20, call, "c->x[29] = x29; c->x[31] = x31; " + call)
    lift.after(0x39dd20, call, "\n  if (water && !pkp_water_broke(c)) goto L_710039e898;")
    lift.enter(0xa4a090, "\n  const bool water = pkp_in_water(c);")
    lift.after(0xa4a090, "x30 = 0x7100a4a23cULL;", "\n  if (water) x0 = 1;   // as for a visitor online: no drop from here")
    lift.change(0xa4a090, "f_7100193b78(c);", "c->x[29] = x29; c->x[31] = x31; f_7100193b78(c);")
    lift.change(0xa4a090, "f_71000c56e0(c);", "if (!water) f_71000c56e0(c);")
for target, dest in v((("39e8e8", "39e9e4"),), (("39e7c4", "39e898"), ("39e8e8", "39e9e4"))):
    label = f"L_7100{target}:"
    lift.change(0x39dd20, label, label + f" if (water) goto L_7100{dest};\n ")
reload_actor = "L_710039e944: {  uint64_t a = x31 + 108ULL; x28 = (uint64_t)(rd32(a));  }"
lift.change(0x39dd20, reload_actor, reload_actor + "\n  if (water) goto L_710039e9e4;")
advance = "if (fx_cc_sub32(F, 1)) goto L_710039dfe0;"
lift.change(0x39dd20, advance, "if (water) goto L_710039dfe0;\n  " + advance)

# Motion event 82 sets one pending bit. Capture the dispatcher arguments
# before register reuse. The game's next motion tick consumes the bit.
entry = "void f_710077d814(Ctx *__restrict c) {"
lift.change(0x77d814, entry, entry + """
  const uint64_t event_actor = c->x[2];
  const uint32_t event_index = (uint32_t)c->x[3];""")
pending = "x9 = (uint64_t)(x9 | 0x8000000000000000ULL);"
lift.change(0x77d814, pending, """if (!pkp_pending_edit(x8, event_actor, event_index, (x9 >> 63) != 0)) goto L_710077f03c;
  """ + pending)

entry = "void f_710074d614(Ctx *__restrict c) {"
lift.change(0x74d614, entry, entry + """
  uint32_t till_cast = 0;
  uint64_t till_actor = 0;
  if (!pkp_take_edit(c, &till_cast, &till_actor)) { c->x[0] = 0; return; }""")
lift.after(0x74d614, "x30 = 0x710074d670ULL;", "\n  if (till_cast && x0 != till_actor) goto L_710074d9c4;")
other = "if (fx_cc_sub32(F, 8)) goto L_710074d72c;"
lift.change(0x74d614, other, other + "\n  if (till_cast) goto L_710074d9c4;")
lift.change(0x74d614, "f_7100190680(c);", """if (till_cast) {
      if (pkp_begin_till(c, till_actor, till_cast)) {
        f_7100190680(c);
        pkp_end_edit(c);
      }
      x31 = c->x[31];
      goto L_710074d9c4;
    }
    f_7100190680(c);""")

# Keep the game's material query. Skip challenge and activation work, and stop at the existing visitor sender. Water may also change the
# object in its own cell (dry tall grass, planted seeds): the game's part writer then asks the host, and the host runs f_7100190680.
lift.change(0x190680, "const bool water = pkp_in_water(c);",
       "const bool water = pkp_in_water(c), till = pkp_in_till(c);")
resolved = "if (((x0 >> 0) & 1) == 0) goto L_7100190a00;"
lift.change(0x190680, resolved, resolved + """
  if (water || till) {
    const bool part = rd16(c->x[29] - 8) || rd64(c->x[29] - 16);
    if ((rd8(c->x[22]) != (till ? 3 : 2) && !(water && rd8(c->x[22]) == 10)) || (part && (till || rd16(c->x[29] - 4) || !rd64(c->x[29] - 16)))) goto L_7100190844;
    x21 = rd16(c->x[29] - 8);
    goto L_7100190768;
  }""")
label = "L_7100190808:"
if lift.version == 300:
    # An edit that leaves nothing goes through the game's break, whose writer asks the host as well.
    lift.change(0x190680, "f_7100193b78(c);", "c->x[29] = x29; c->x[31] = x31; f_7100193b78(c);")
else:
    lift.change(0x190680, label, label + " if (till || (water && !x21)) goto L_7100190844;\n ")
other = "if (fx_cc_sub32(F, 0)) goto L_7100190cc4;"
lift.change(0x190680, other, other + "\n  if (water) goto L_7100190cc4;")
lift.change(0x190680, "x30 = 0x7100190d34ULL;", "c->x[29] = x29; c->x[31] = x31; x30 = 0x7100190d34ULL;")
lift.change(0x190680, "f_710014a5a0(c);",
       "c->x[29] = x29; c->x[31] = x31; f_710014a5a0(c); if (water || till) goto L_7100190800;")

# Leafage visitor route: the first cell and, when the game goes on to them (a
# charged stronger Leafage), the four around it. Behind the last cell the command
# goes on as the game's own visitor does: when the first cell's request went out,
# the effect, the "object placed" notice and the ability's use follow, once for
# the whole command. The rest of that part never reaches the world: the notice is
# cut and sent to the server, and what the challenge check finds is not counted.
hook = "if (nx_hook_entry(c, 0x7100604ac0ULL)) return;"
lift.change(0x604ac0, hook, hook + """
  const int leaf = pkp_leaf_begin(c);
  if (leaf < 0) { c->x[0] = 0; return; }
  struct LeafEnd {
    int active;
    ~LeafEnd() { if (active) pkp_leaf_end(); }
  } leaf_end{leaf};""")
lift.enter(0x605378, "\n  pkp_leaf_cell(c);")
lift.change(0x605378, "f_710014193c(c);", "c->x[29] = x29; c->x[31] = x31; f_710014193c(c);", line="x30 = 0x7100605914ULL;")
# A planted cell then changes the ground around it. Those are edits of blocks, which this command has no route for, so only they are left out.
lift.after(0x605378, "x29 + (uint64_t)-44LL; x25 = (uint64_t)(rd16(a));", "\n  if (pkp_leaf_active(c)) goto L_7100605a84;")

# The helper probes even empty cells. Let the game decide whether there
# is anything to break, refusing at both mutation arms before either runs.
leaf_returns = ("6069f4", "606a78", "606ba0", "606d10", "606dfc")
for lr in leaf_returns:
    call = f"x30 = 0x7100{lr}ULL;"
    lift.change(0x606700, "f_7100193b78(c);", "c->x[29] = x29; c->x[31] = x31; f_7100193b78(c);", line=call)
    lift.after(0x606700, call, "\n  if (pkp_leaf_blocked(c)) goto L_7100606e88;")
returns = " || ".join(f"c->x[30] == 0x7100{lr}ULL" for lr in leaf_returns)
lift.change(0x193b78, "if (visitor && !pkp_break_scratch(c)) return;", """
  const bool leaf = pkp_leaf_active(c);
  if (leaf && (!(%s) || c->x[29] != c->x[31] + 128 ||
               c->x[3] != c->x[29] - 48 || rd64(c->x[3]) != c->x[29] - 4 || rd64(c->x[3] + 8))) {
    pkp_leaf_refuse_break(c, "frame", 0);
    return;
  }
  if (visitor && !leaf && !pkp_break_scratch(c)) return;""" % returns)
for label, arm in (("L_7100193c60:", "part"), ("L_7100193e54:", "material")):
    lift.change(0x193b78, label, label + f' if (leaf && pkp_leaf_refuse_break(c, "{arm}", x25)) goto L_71001940f8;\n ')
lift.after(0x605378, "x30 = 0x7100605898ULL;", "\n  if (pkp_leaf_blocked(c)) goto L_7100605ad8;")

# Only the verified primary wrapper frame may enter the visitor route. Every
# other caller still meets the unchanged client part-add wall.
hook = "if (nx_hook_entry(c, 0x7100229b20ULL)) return;"
lift.change(0x229b20, hook, """const bool leaf = pkp_leaf_writer(c);
  if (!leaf && nx_hook_entry(c, 0x7100229b20ULL)) return;""")
for label, reason in (("L_7100229d80:", "local refused"), ("L_710022a65c:", "host refused")):
    lift.change(0x229b20, label, label + ' if (leaf) { pkp_leaf_result(c, 0, "' + reason +
           '"); goto L_7100229ff4; }\n ')
send = "x30 = 0x710022a40cULL;"
# Behind its own send the game answers "added" (L_7100229ff8 with 1), and the caller takes the ability's use for that.
lift.change(0x229b20, send, """if (leaf) {
    if (!pkp_leaf_result(c, x0, "visitor sender")) goto L_7100229ff4;
    x22 = 1;
    goto L_7100229ff8;
  }
  """ + send)

# Log only: each test the game's question asks, by name, and its answer. A refused hit never becomes a request, so nothing else shows it.
if lift.version == 300:
    ask = 0x452468
    lift.enter(ask, "\n  pkp_cell_asked(c);")
    lift.after(ask, "x30 = 0x7100452514ULL;", ' if (x0 & 1) pkp_cell_reason("the area is closed", 0);')
    lift.after(ask, "goto L_7100452638;", ' pkp_cell_reason("the block never breaks", (uint32_t)x8);')
    lift.after(ask, "goto L_7100452658;", ' pkp_cell_reason("the hit is too weak for the level", (uint32_t)x8);')
    # The game names why it keeps a cell in a byte of its own.
    for lr in ("452920", "452ad4", "452954"):
        lift.after(ask, f"x30 = 0x7100{lr}ULL;", ' if ((uint32_t)x0) pkp_cell_reason("the cell is kept", rd8(x29 - 8));')
    lift.after(ask, "x30 = 0x7100452b8cULL;", ' if (x0 & 1) pkp_cell_reason("a body is in the cell", 0);')
    label = "L_7100452b9c:"
    lift.change(ask, label, label + " pkp_cell_verdict((uint32_t)x25 != 0);\n ")

lift.save()
