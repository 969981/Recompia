"""The baked controllers (hand_left.npz, hand_right.npz of the design folder) into the one file the headset loads:
  python3 make_hands.py <folder with the npz> game-build/android/app/src/main/assets/hands/hands.bin
Per hand a Head (os_android_hands.cpp has the same), then the corners (12 x int16) and the indices (uint16). Centimetres; int16 is value / 16 * 32767.
The shape is that of the WebXR input profiles' Touch Plus controllers (MIT, licenses/LICENSE.webxr-input-profiles.MIT.txt)."""
import struct, sys
import numpy as np
nz = lambda a: a / np.maximum(np.linalg.norm(a, axis=-1, keepdims=True), 1e-12)
q16 = lambda a, k=16.: np.round(np.clip(np.asarray(a, float) / k, -1, 1) * 32767).astype(np.int16)
SKIN = 28   # the glow's skin: how far out it was made, 0.01 cm; every width is grown from it (os_android_hands.cpp kSkin)

def weld(v):   # rows that are the same become one, numbered as they are first used
    u, first, inv = np.unique(v, axis=0, return_index=True, return_inverse=True)
    order = np.argsort(first); new = np.empty(len(u), int); new[order] = np.arange(len(u))
    return u[order], new[inv.reshape(-1)]

def coarse(p, cell, w):   # a triangle soup with fewer triangles: the corners in one cell become their mean; w: numbers of each corner, likewise
    _, i = np.unique(np.floor(p / cell).astype(int), axis=0, return_inverse=True); i = i.reshape(-1); n = np.bincount(i); q = np.stack([np.bincount(i, c) / n for c in np.c_[p, w].T], 1)
    t = i.reshape(-1, 3); t = t[(t[:, 0] != t[:, 1]) & (t[:, 1] != t[:, 2]) & (t[:, 0] != t[:, 2])]; return q[np.unique([np.roll(a, -a.argmin()) for a in t], axis=0)].reshape(-1, q.shape[1])

def smooth(p):   # the way outwards of a triangle soup: the mean of what meets there
    n = np.repeat(np.cross(p[1::3] - p[::3], p[2::3] - p[::3]), 3, 0); _, i = np.unique(np.round(p * 1000).astype(int), axis=0, return_inverse=True); i = i.reshape(-1)
    return nz(np.stack([np.bincount(i, n[:, k]) for k in range(3)], 1))[i]

def one(path):
    d = np.load(path); f3 = lambda k: d[k].astype(float).reshape(-1, 3); T = len(d['tri'])
    cls, part = np.repeat(d['cls'], 3), np.repeat(d['part'], 3)
    corners = lambda p, n, h, w, c, t: np.c_[q16(p), q16(w), np.round(q16(n, 1) / 64.) * 64, np.asarray(c) * 1000, np.round(q16(h, 1) / 64.) * 64, np.asarray(t) * 1000].astype(np.int32).clip(-32767, 32767)
    v0, i0 = weld(corners(f3('tri'), f3('sn'), f3('hn'), np.clip(d['dist'].reshape(-1), -9, 9), cls, part))
    o, w = d[f'o{SKIN}'].reshape(-1), d[f'w{SKIN}'].reshape(-1).astype(float)   # which part the skin goes in with, the trigger or the grip, and how much
    p = coarse(f3(f'k{SKIN}'), .8, np.c_[w * (o == 4), w * (o == 5)]); w4, w5 = p[:, 3], p[:, 4]; p = p[:, :3]; n = smooth(p); at = np.where(w5 > w4, 5, np.where(w4 > 0, 4, 0)); w = np.maximum(w4, w5)
    v1, i1 = weld(corners(p, n, n, w, w * 0 + 9, at))
    # a line is four corners: its own end, the other end in the normal's place, the side in the third's x
    s = d['seg']; a, b, k = s[:, :3], s[:, 3:6], s[:, 9].astype(int); z = np.zeros((len(s), 3)); L = []
    for own, other, side in ((a, b, -1), (b, a, 1), (b, a, -1), (a, b, 1)):
        h = z.copy(); h[:, 0] = side; c = corners(own, z, h, z[:, 0], z[:, 0], k); c[:, 4:7] = q16(other); L.append(c)
    v2 = np.stack(L, 1).reshape(-1, 12); i2 = (np.arange(len(s))[:, None] * 4 + np.array([0, 1, 2, 0, 2, 3])).reshape(-1)
    v = np.r_[v0, v1, v2].astype(np.int16); i = np.r_[i0, i1 + len(v0), i2 + len(v0) + len(v1)]; assert len(v) < 65536, len(v)
    P = f3('tri')
    moves = []
    for j in (1, 2, 4, 5):   # the two buttons, the trigger, the grip: axis, angle, from, to
        R = d[f'mv{j}_r']; w = np.arccos(np.clip((np.trace(R) - 1) / 2, -1, 1)); ax = np.array([R[2, 1] - R[1, 2], R[0, 2] - R[2, 0], R[1, 0] - R[0, 1]])
        moves += [*(nz(ax) if w > 1e-4 else (0, 0, 1)), w if w > 1e-4 else 0, *d[f'mv{j}_a'], *d[f'mv{j}_b']]
    head = np.concatenate([d['R'].reshape(-1), d['C'], [d['m']], d['sys'], d['stick'], d['press'], P.min(0), P.max(0), moves]).astype('<f4')
    print(path, 'solid', len(i0) // 3, 'skin', len(i1) // 3, 'lines', len(s), 'corners', len(v)); i = i.astype('<u2'); pad = b'\0\0' if len(i) % 2 else b''
    return head.tobytes() + struct.pack('<5I', len(v), len(i0), len(i1), len(i2), len(i) + len(pad) // 2) + v.astype('<i2').tobytes() + i.tobytes() + pad

if __name__ == '__main__':
    out = b'HND1' + one(sys.argv[1] + '/hand_left.npz') + one(sys.argv[1] + '/hand_right.npz')
    open(sys.argv[2], 'wb').write(out); print(len(out), 'bytes')
