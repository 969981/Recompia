#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Means of the runtime's periodic perf lines ([diag] perf_report, tag perf), for A/B comparisons.

  perflog.py <log>           one leg: the means over every perf line in <log> (a pkp.log or the lines ab.sh kept), printed as
                             "fps GPU-MHz GPU-Mcyc/frame render-ms game-ms lines"
  perflog.py --sum <legs>    an A/B run: <legs> has one line per leg, "<n> <A|B> <the six numbers above> ..." (ab.sh writes legs.txt).
                             Prints the means of each build, B against A, and the paired comparison: legs 1+2, 3+4, ... are pairs
                             (an ABBA order puts one A and one B in each; a pair with a failed leg, or two legs of one build, is
                             left out; files of several runs can be joined), the per-pair change of B against A, its mean and its
                             95 % confidence interval. A change whose interval does not contain 0 is one the run can tell apart
                             from noise.
  perflog.py --test          self-check

fps counts every presented frame of the period (free + capped). GPU MHz and busy come from the kernel's GPU load (phones whose driver reports it); GPU
Mcyc/frame = busy share x MHz / fps, the GPU work per frame, which does not move with the clock the governor picks. A discrete GPU
logs GPU busy in ms instead: MHz and Mcyc are nan there.
"""
import math
import re
import sys

LINE = re.compile(r'perf: ([\d.]+) s: (\d+) free frames: .*?GPU busy (?:(\d+)% at (\d+) of \d+ MHz)?.*?render thread ([\d.]+) ms'
                  r'.*?game thread ([\d.]+) ms.*?(\d+) capped')
NAMES = ('fps', 'GPU MHz', 'GPU Mcyc/f', 'render ms', 'game ms')
# two-sided 95 % t quantiles by degrees of freedom; past 30 the normal 1.96 is close enough
T95 = [12.71, 4.30, 3.18, 2.78, 2.57, 2.45, 2.36, 2.31, 2.26, 2.23, 2.20, 2.18, 2.16, 2.14, 2.13, 2.12, 2.11, 2.10, 2.09, 2.09,
       2.08, 2.07, 2.07, 2.06, 2.06, 2.06, 2.05, 2.05, 2.05, 2.04]
nan = float('nan')


def mean(v):   # nan values (no GPU load on that line) are left out
    v = [x for x in v if not math.isnan(x)]
    return sum(v) / len(v) if v else nan


def leg(lines):
    rows = []
    for l in lines:
        m = LINE.search(l)
        if not m:
            continue
        period, free, busy, mhz, render, game, capped = m.groups()
        fps = (int(free) + int(capped)) / float(period)
        mhz = int(mhz) if mhz else nan
        rows.append((fps, mhz, int(busy) / 100 * mhz / fps if busy and fps else nan, float(render), float(game)))
    return [mean([r[i] for r in rows]) for i in range(5)], len(rows)


def summary(lines):
    legs = []
    for l in lines:
        f = l.split()
        if len(f) >= 7 and f[1] in 'AB' and f[2] != 'nan':
            legs.append((int(f[0]), f[1], [float(x) for x in f[2:7]]))
    out = []
    for k in 'AB':
        g = [v for _, b, v in legs if b == k]
        if g:
            out.append('%s: %d legs: ' % (k, len(g)) + ', '.join('%s %.2f' % (n, mean([v[i] for v in g])) for i, n in enumerate(NAMES)))
    a = [mean([v[i] for _, b, v in legs if b == 'A']) for i in range(5)]
    b = [mean([v[i] for _, b, v in legs if b == 'B']) for i in range(5)]
    ok = [i for i in (0, 2, 3, 4) if a[i] and not math.isnan(a[i]) and not math.isnan(b[i])]
    if ok:
        out.append('B vs A: ' + ', '.join('%s %+.1f %%' % (NAMES[i], 100 * (b[i] / a[i] - 1)) for i in ok))
    # leg n (odd) pairs with leg n + 1 of the other build, both present
    pairs = [(x[1:], y[1:]) for x, y in zip(legs, legs[1:]) if x[0] % 2 == 1 and y[0] == x[0] + 1 and x[1] != y[1]]
    if len(pairs) >= 2:
        out.append('paired (%d pairs, mean change of B against A and its 95 %% interval):' % len(pairs))
        for i in (0, 2, 3, 4):
            d = [100 * (pb[i] / pa[i] - 1) for x, y in pairs for pa, pb in [(x[1], y[1]) if x[0] == 'A' else (y[1], x[1])] if pa[i]]
            if len(d) < 2 or any(math.isnan(v) for v in d):
                continue
            m, n = mean(d), len(d)
            h = (T95[n - 2] if n - 1 <= len(T95) else 1.96) * math.sqrt(sum((v - m) ** 2 for v in d) / (n - 1) / n)
            out.append('  %-10s %+6.1f %%  [%+.1f, %+.1f]%s' % (NAMES[i], m, m - h, m + h, '  real' if m - h > 0 or m + h < 0 else ''))
    return out


def test():
    l = ('[ 10.0 I t6 hitch] perf: 10.0 s: 22 free frames: 48.2 fps, median 16.6 ms; per frame: GPU busy 24% at 422 of 500 MHz '
         '(kernel), render thread 3.8 ms (+ GPU waits 0.0, acquire 0.1), game thread 16.7 ms -> capped; not judged: 218 capped, 0 '
         'unfocused, 2 over 250 ms')
    v, n = leg([l, l.replace('GPU busy 24% at 422 of 500 MHz (kernel)', 'GPU busy 3.1 ms'), 'noise'])
    assert n == 2 and v[0] == 24.0 and v[1] == 422 and v[3] == 3.8 and v[4] == 16.7, v
    s = summary(['1 A 30 400 8 10 10 6', '2 B 33 400 8 9 10 6', '3 B 34 400 8 9 10 6', '4 A 31 400 8 10 10 6'])
    assert s[2].startswith('B vs A: fps +9.8 %'), s
    assert 'real' in s[4] and s[4].split()[0] == 'fps', s
    # leg 2 failed (nan): 1 and 3 must not pair; 3+4 and 5+6 do
    s = summary(['1 A 30 400 8 10 10 6', '2 B nan nan nan nan nan 0', '3 B 34 400 8 9 10 6', '4 A 31 400 8 10 10 6',
                 '5 A 30 400 8 10 10 6', '6 B 33 400 8 9 10 6'])
    assert s[3].startswith('paired (2 pairs'), s
    s = summary(['1 A 30 nan nan 10 10 6', '2 B 33 nan nan 9 10 6'])
    assert s[2] == 'B vs A: fps +10.0 %, render ms -10.0 %, game ms +0.0 %', s
    print('ok')


if __name__ == '__main__':
    if len(sys.argv) < 2 or sys.argv[1] == '--sum' and len(sys.argv) < 3:
        print(__doc__); sys.exit(1)
    if sys.argv[1:] == ['--test']:
        test()
    elif sys.argv[1] == '--sum':
        print('\n'.join(summary(open(sys.argv[2]))))
    else:
        v, n = leg(open(sys.argv[1], errors='replace'))
        print(' '.join('%.2f' % x for x in v), n)
