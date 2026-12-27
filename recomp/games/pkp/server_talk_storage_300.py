# SPDX-License-Identifier: GPL-3.0-or-later
"""Keep the server's conversation open while visitor zero settles creature storage."""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lift_edit import Lift  # noqa: E402

talk_end = 0x2315e0
lift = Lift(__file__, sys.argv[1], [(talk_end, 0x235704, None), (0x2f730c, 0x2f730c, None)])
if lift.version == 300:
    lift.top((talk_end,), 'extern "C" uint32_t pkp_server_keep_storage_holder(uint64_t record);\n')
    head = lift.head(talk_end)
    lift.change(talk_end, head, head + '\n  const bool keep_storage_holder = pkp_server_keep_storage_holder(c->x[2]) != 0;')
    # The bag and storage have already settled. Return the usual different-holder result
    # before the release can clear the server's hold. Leave the takeover call alone.
    lift.change(talk_end, 'f_71002f730c(c);', 'if (keep_storage_holder) c->x[0] = 0; else f_71002f730c(c);',
                line='x30 = 0x7100233fd8ULL;')
lift.save()
