# SPDX-License-Identifier: GPL-3.0-or-later
"""Use session presentation history in the visitor's native tutorial popup and repeat-offer checks.

Popup B unlocks its tip through the game's own unlock, which asks the server. Its "shown" flag is stored inline and goes to
pkp_terminal_ui_store, which keeps the client's copy of the save unwritten.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lift_edit import Lift          # noqa: E402

lift = Lift(__file__, sys.argv[1], [
    (0x321a40, 0x321a40, 0x2f2b20),
    (0xb6dbd4, 0xb6dbd4, 0xa8a8b0),
    (0xb706a0, 0xb706a0, 0xa8cc30),
])

# Popup B's store of the "shown" flag.
shown = "  x10 = (uint32_t)((uint32_t)x10 | 0x4ULL);\n  {  uint64_t a = x8 + ((uint64_t)x9); "
lift.change(0xb706a0, shown + "wr8(a, (uint32_t)x10);  }", shown + "pkp_terminal_ui_store(0x7100b706a0ULL, a, (uint32_t)x10);  }")
lift.before(0xb706a0, 'extern "C" void pkp_terminal_ui_store(uint64_t, uint64_t, uint64_t);\n')

# Popup A: capture the original record argument before the wall makes the real save display-only.
# x22 is used solely as a base for history. Keep it in the guest register across calls.
popup = 0xb6dbd4
hook = "  if (nx_hook_entry(c, 0x7100b6dbd4ULL)) return;"
root = "  {  uint64_t a = x8 + 0ULL; x22 = (uint64_t)(rd64(a));  }"
lift.once(popup, hook, root)
lift.change(popup, hook, "  const bool record = (c->x[3] & 1) != 0;\n" + hook + "\n  PkpTipHistory history;")
lift.change(popup, root, root + """
  x20 &= ~1ULL;
  if (record) {
    history.id = (uint32_t)x19;
    history.generation = pkp_tip_begin(x22, history.rows, history.id);
    if (history.generation) {
      x22 = (uint64_t)history.rows - %sULL;
      x20 |= 1ULL;
    }
  }""" % lift.v("0x6f5a4c", "0x6d7df4"))
lift.before(popup, """
extern "C" uint64_t pkp_tip_begin(uint64_t root, uint8_t* rows, uint32_t id);
extern "C" void pkp_tip_end(uint64_t generation, const uint8_t* rows, uint32_t id);
struct PkpTipHistory {
    uint64_t generation = 0;
    uint32_t id;
    uint8_t rows[1024];
    ~PkpTipHistory() { if (generation) pkp_tip_end(generation, rows, id); }
};
""")

# Both native tests around the visitor predicate use the same history byte.
anchor = "  x9 = (uint32_t)(((uint32_t)x9 & ~0xffff0000ULL) | %s);\n" % lift.v("0x6f0000ULL", "0x6d0000ULL")
read = "  {  uint64_t a = x8 + ((uint64_t)x9); x8 = (uint64_t)(%s);  }"
for load in ("  {  uint64_t a = x20 + 0ULL; x8 = (uint64_t)(rd64(a));  }\n", ""):
    lift.change(0x321a40, anchor + load + read % "rd8(a)", anchor + load + read % "pkp_tip_read(a, rd8(a))")
lift.before(0x321a40, 'extern "C" uint8_t pkp_tip_read(uint64_t, uint8_t);\n')
lift.save()
