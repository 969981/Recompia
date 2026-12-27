# SPDX-License-Identifier: GPL-3.0-or-later
"""Use the visitor mirror for a seated member zero, including its matching UUID in bag history.

The host and own indices remain unchanged in the session. Only the bag functions' comparisons
see an absent local bag owner while the server lends its body to a visitor.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lift_edit import Lift  # noqa: E402

# Each of these functions loads the host byte before deciding between the local bag and a mirror.
# History also reads the own byte to choose the ID that belongs to the bag.
functions = (0x618420, 0x62603c, 0x626200, 0x626320, 0x62646c, 0x6265a4, 0x6267c4, 0x626900)
lift = Lift(__file__, sys.argv[1], [(f, f, None) for f in functions])


def redirect(function, reg, member, count=1):
    operand = 'fx_adds32(F, (uint32_t)x%d, ~((uint32_t)%s), 1)' % (reg, member)
    body = lift.body(function)
    if body.count(operand) != count:
        lift.stop('unexpected bag owner comparisons in %x' % function)
    lift.set(function, body.replace(operand, operand.replace('(uint32_t)x%d' % reg, 'pkp_server_bag_owner((uint32_t)x%d)' % reg)))


if lift.version == 300:
    lift.top(functions, 'extern "C" uint32_t pkp_server_bag_owner(uint32_t native);\n')

    # The pre-save copy caches the signed host index for two comparisons, then checks own and host.
    lift.change(0x618420, 'x8 = (uint64_t)(x11 & 0xffffffffULL);', 'x8 = pkp_server_bag_owner((uint32_t)x11);')
    redirect(0x618420, 8, 'x23', 2)
    redirect(0x626200, 8, 'x19')
    for function, member in ((0x62603c, 23), (0x626320, 22), (0x62646c, 22), (0x6265a4, 23), (0x6267c4, 20)):
        redirect(function, 8, '((uint64_t)(uint8_t)x%d)' % member)

    # Filling a mirror from history checks own for the ID and host twice for the destination.
    redirect(0x626900, 9, '((uint64_t)(uint8_t)x22)')
    redirect(0x626900, 8, '((uint64_t)(uint8_t)x22)', 2)
lift.save()
