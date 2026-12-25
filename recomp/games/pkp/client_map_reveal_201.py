# SPDX-License-Identifier: GPL-3.0-or-later
"""Keep the visitor minimap update, leaving persisted stage and reveal changes to the server."""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lift_edit import Lift          # noqa: E402

lift = Lift(__file__, sys.argv[1], [
    (0x672324, 0x672324, 0x600684),
    (0x67241c, 0x67241c, 0x60077c),
    (0x1161400, 0x116153c, 0x1041f80),
    (0x1161620, 0x1161620, 0x10421a0),
    (0x11617fc, 0x11617fc, 0x1042590),
])


def skip_save(function, condition, resume, lookup):
    lift.once(function, "\nL_71%08x:" % resume, "f_71%08x(c);" % lookup)
    branch = "if (%s) goto L_71%08x;" % (condition, resume)
    body = lift.body(function)
    if not 0 <= body.find(lift.t(branch)) < body.index(lift.t("f_71%08x(c);" % lookup)):
        lift.stop("the way to the save in the function %x is not as expected" % lift.address(function))
    lift.change(function, branch, "goto L_71%08x;  // Visitor has no map save authority." % resume)


# The stage refresh has already initialized the local dirty pointer at this branch.
skip_save(0x1161400, "fx_cc_sub32(F, 1)", 0x116153c, 0x672324)
# Keep the tile query and the original register reloads and loop advance on refusal.
skip_save(0x1161620, "((x8 >> 31) & 1) != 0", 0x11617fc, 0x67241c)
lift.save()
