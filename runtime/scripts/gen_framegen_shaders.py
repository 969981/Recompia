# Compiles our frame generation's shaders (extras/framegen_pipelines.cpp) with glslc, validates them with spirv-val, and writes
# src/gfx/extras/framegen_shaders.inc (uint32 arrays). The .inc is committed, so building the runtime does not need the SDK.
# Run: python -I scripts/gen_framegen_shaders.py   (exit 1 and no .inc written if a shader fails to compile or validate)
# glslc / spirv-val: the GLSLC and SPIRV_VAL environment variables, else the Vulkan SDK's, else the ones on PATH.
import os, shutil, subprocess, sys, tempfile

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
out_path = os.path.join(root, "src", "gfx", "extras", "framegen_shaders.inc")


def tool(env, name):
    if os.environ.get(env):
        return os.environ[env]
    sdk = os.path.join(r"C:\VulkanSDK\1.4.363.0\Bin", name + ".exe")
    if os.path.exists(sdk):
        return sdk
    found = shutil.which(name)
    if not found:
        sys.stderr.write("%s not found (set %s)\n" % (name, env))
        sys.exit(1)
    return found


# The mode, prepended to SPLAT, MASK and RESOLVE: specialization constant 0, SMOOTH (framegen_pipelines.cpp sets it once from
# [upscale] frame_generation_smooth). Fast (false) moves this frame forward along the camera motion; Smooth (true) builds the picture
# halfway between the previous and this real frame and turns on every Smooth path below. MP: mediump (RelaxedPrecision, fp16
# registers and ALU on Adreno / Mali) on colour taps and colour maths; coordinates, motion, nearness and keys stay highp. Measured on
# Snapdragon 8 Gen 3 / Adreno 750: the mode as a specialization constant halved the GPU time of a generated picture against reading it
# from push constants (15.0 -> 7.5 ms, the resolve 8.5 -> 3.2 ms), fp16 colour took about 0.9 ms more off at the same error against
# the real frame.
SPEC = r"""
layout(constant_id = 0) const bool SMOOTH = false;
#define MP mediump
"""


def with_spec(src):
    return src.replace("#version 450\n", "#version 450\n" + SPEC.lstrip("\n"), 1)


# Forward splat at the render size: every depth texel is moved along its camera motion, extrapolated by t frames, and written to the texel
# it lands on with imageAtomicMax of (depth << 20 | motion), so the nearest surface wins. Key layout: bits 31..20 depth (1..4095, nearer is
# larger), 19..10 and 9..0 the motion in quarter render pixels (+512 bias, x then y, +y down). 0 = nothing landed (a hole).
# Smooth runs it a second time with back = 1 on the PREVIOUS real frame (u_depth its nearness; reproj previous jittered NDC -> this
# frame's unjittered clip, see framegen.cpp), into key_prev. splat_motion then returns minus the motion times t, so with t = +0.5 the key
# holds the same m as a forward key (this frame shows the surface at uv - m, the previous one at uv + m) and the texel lands at p - m:
# halfway along its way to this frame. That fills what this frame no longer shows (covered by an edge moving over it) with the previous
# frame's own surface instead of a guess from the ring search (torn door frames, streaks at depth edges).
SPLAT = r"""
#version 450
layout(local_size_x = 8, local_size_y = 8) in;
layout(set = 0, binding = 0) uniform sampler2D u_depth;            // the scene depth (depth aspect), texelFetch; back: a nearness image
layout(set = 0, binding = 1, r32ui) uniform coherent uimage2D o_key;
layout(set = 0, binding = 2, r32f) uniform writeonly image2D o_dep;  // nearness per render pixel (1 near, 0 far), for the resolve; back: not written
layout(set = 0, binding = 3, r32ui) uniform coherent uimage2D o_key2; // Smooth: background keys (nearness inverted: far wins); Fast: o_key, unused
layout(push_constant) uniform Push {
    mat4 reproj;   // current jittered NDC (x, y, z, 1) -> previous frame's unjittered clip space (as the temporal input pass)
    vec2 jitter;   // current jitter in NDC
    vec2 size;     // render size in pixels
    vec2 zmap;     // NDC z = depth * zmap.x + zmap.y
    float t;       // frames to extrapolate (0.5: halfway to the next frame)
    float reversed;// 1: reversed-Z (near = 1)
    float back;    // 1: the backward splat (see above)
    float pad;
    vec2 unj;      // Smooth: the jitter u_depth was rendered with (forward: this frame's = jitter; backward: the previous frame's)
} pc;
float nearness(float d) { return pc.reversed > 0.5 ? d : 1.0 - d; }
// back: u_depth is a nearness image; nearness() is its own inverse, so this is the depth again (exact with reversed-Z; else 1 - (1 - d),
// exact for d >= 0.5)
float depth_at(ivec2 p) { float v = texelFetch(u_depth, p, 0).r; return pc.back > 0.5 ? nearness(v) : v; }
// the splat's motion of the surface at texel p with depth d: quarter render pixels, extrapolated by t, +y down
vec2 splat_motion(ivec2 p, float d) {
    vec2 ndc = vec2((float(p.x) + 0.5) / pc.size.x * 2.0 - 1.0, 1.0 - (float(p.y) + 0.5) / pc.size.y * 2.0);
    // the sky (nothing drawn: the far plane, at infinity with an infinite reversed projection) reprojects to w = 0 and read as not
    // moving: it stood still while the walls turned with the camera, a torn band where a wall edge crossed it. Very far instead:
    // it turns with the camera
    float dz = pc.reversed > 0.5 ? max(d, 1e-5) : min(d, 1.0 - 1e-5);
    vec4 h = pc.reproj * vec4(ndc, dz * pc.zmap.x + pc.zmap.y, 1.0);
    vec2 v = vec2(0.0);                                   // current minus previous, render pixels, +y down
    if (abs(h.w) > 1e-7) {
        vec2 dn = (ndc - (SMOOTH ? pc.unj : pc.jitter)) - h.xy / h.w;
        v = vec2(dn.x, -dn.y) * 0.5 * pc.size;
    }
    return clamp(v * pc.t * 4.0, vec2(-511.0), vec2(511.0));
}
uint make_key(float near, vec2 m) {
    return (uint(clamp(near, 0.0, 1.0) * 4094.0) + 1u) << 20 | (uint(int(round(m.x)) + 512) & 1023u) << 10 | (uint(int(round(m.y)) + 512) & 1023u);
}
// Smooth: the key in the picture's grid. The depth is jittered, the pictures (the upscaler's output, scene / prev) are not: a texel
// landed at p + 0.5 + m, its jittered place, so the key and every motion boundary sat up to 0.5 render px (1 picture px at 2x) off the
// picture, a different offset every frame, and the backward key pointed at the previous frame's jittered texel. Both showed as 1-2 px
// lines along every depth edge. Here the motion is unjittered with u_depth's own jitter (unj) and the texel lands at its unjittered
// place (+ jo), so the key's m points at the unjittered source in both pictures; the resolve reads the jittered nearness images
// shifted back by their own jitter (pc.dj)
vec2 jo() { return SMOOTH ? vec2(-pc.unj.x, pc.unj.y) * 0.5 * pc.size : vec2(0.0); }
bool inside(ivec2 q) { return all(greaterThanEqual(q, ivec2(0))) && q.x < int(pc.size.x) && q.y < int(pc.size.y); }
void main() {
    ivec2 p = ivec2(gl_GlobalInvocationID.xy);
    if (p.x >= int(pc.size.x) || p.y >= int(pc.size.y)) return;
    float d = depth_at(p);
    float near = nearness(d);
    bool back = pc.back > 0.75;
    if (!back) imageStore(o_dep, p, vec4(near));
    float dir = back ? -1.0 : 1.0;   // back: lands at p - m (see above)
    vec2 m = splat_motion(p, d);
    if (!SMOOTH) {
        ivec2 q = ivec2(floor(vec2(p) + 0.5 + jo() + dir * m * 0.25));
        if (!inside(q)) return;
        imageAtomicMax(o_key, q, make_key(near, m));
        return;
    }
    // Smooth, 1: the nearest and farthest surfaces of the 3 x 3 (FSR 3 ReconstructAndDilate). The pixel moves as the nearest one, so the
    // rim texel beside a silhouette moves with the object instead of smearing between two motions (the doubled rims at depth edges). Its
    // nearness is the nearest one's too, else the rim with a near motion and a far nearness fought the background landing there.
    ivec2 rs = ivec2(pc.size) - 1;
    ivec2 pn = p, pf = p;
    float nn = near, nf = near, dn = d, df = d;
    for (int j = -1; j <= 1; ++j)
        for (int i = -1; i <= 1; ++i) {
            if (i == 0 && j == 0) continue;
            ivec2 s = clamp(p + ivec2(i, j), ivec2(0), rs);
            float ds = depth_at(s), ns = nearness(ds);
            if (ns > nn) { nn = ns; pn = s; dn = ds; }
            if (ns < nf) { nf = ns; pf = s; df = ds; }
        }
    vec2 mn = pn == p ? m : splat_motion(pn, dn);
    vec2 a = vec2(p) + 0.5 + jo() + dir * mn * 0.25;   // where it lands
    ivec2 q = ivec2(floor(a));
    uint key = make_key(nn, mn);
    if (inside(q)) {
        imageAtomicMax(o_key, q, key);
        // 3: moving more than 1 px, it also takes the other 3 texels of its 2 x 2 bilinear footprint if nothing landed there yet: neighbours
        // that round apart left 1-texel cracks inside a surface, which the hole fill took from the wrong surface (specks, torn lines).
        // Compare-and-swap with 0, so it never covers a landing; ponytail: a farther surface landing there later loses to it (order of
        // invocations), a 1-texel overreach at most.
        // Not at a depth edge (near and far in the 3 x 3): there the overreach of the near side won or lost against the far side's landing
        // by invocation order, a 1-texel bulge on some rows and not on others (thin pillar and door frame edges torn into vertical strips).
        // Edge texels move as their nearest neighbour already; a crack left there is filled by the resolve's crack test
        bool edge = nn - nf > 0.002 + 0.02 * nn;
        if (dot(mn, mn) > 16.0 && !edge) {
            vec2 o = a - vec2(q) - 0.5;
            ivec2 sd = ivec2(o.x < 0.0 ? -1 : 1, o.y < 0.0 ? -1 : 1);
            const ivec2 fp[3] = ivec2[3](ivec2(1, 0), ivec2(0, 1), ivec2(1, 1));
            for (int i = 0; i < 3; ++i) {
                ivec2 c = q + fp[i] * sd;
                if (inside(c)) imageAtomicCompSwap(o_key, c, 0u, key);
            }
        }
    }
    // 2: secondary (background) vectors. At a depth edge whose sides move apart, the strip between where this pixel lands (the near
    // side's motion) and where the far side lands is what the edge uncovers: no surface lands there. Written along it: the FAR
    // neighbour's key, nearness inverted so the farthest writer wins. FSR 3 writes each pixel's own vector there; behind a door frame
    // turning past a dark doorway only the frame's pixels walk the strip, so that would hand the hole the frame's motion (a copy of
    // the frame); the far neighbour's is the doorway's. The resolve reads it in holes before its ring search.
    // Not in the backward splat: o_key2 is key_prev there, and the strips are this frame's guess for what key_prev lands for real.
    if (!back && nn - nf > 0.002 + 0.02 * nn) {
        vec2 mf = pf == p ? m : splat_motion(pf, df);
        vec2 b = vec2(p) + 0.5 + jo() + mf * 0.25;
        float len = length(b - a);
        if (len >= 1.0) {
            uint kf = make_key(nf, mf);
            uint sk = (4096u - (kf >> 20)) << 20 | (kf & 0xFFFFFu);
            int n = min(int(ceil(len)), 16);   // ponytail: strips wider than 16 texels keep only their first 16 (the rest: the ring search)
            for (int i = 1; i <= n; ++i) {
                ivec2 c = ivec2(floor(mix(a, b, float(i) / float(n))));
                if (inside(c)) imageAtomicMax(o_key2, c, sk);
            }
        }
    }
}
"""

VERT = r"""
#version 450
void main() {
    vec2 uv = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    gl_Position = vec4(uv * 2.0 - 1.0, 0.0, 1.0);
}
"""

# Still mask (render size, before the resolve): 1 where the surface stays put on screen (the follow camera keeps the character in place
# while it orbits; the camera motion would move it as world), or where the camera motion does not explain it at all; 0 where the camera
# motion explains it. A texel is still when its HUD-less colour matches the previous real frame's at the same place clearly better than
# where the camera motion says it was. Voted over the texels 2 and 4 away in the same pass (shared-memory tile), so the thin rim of the
# a translucent part of the followed character (between its still inside and the moving world) counts as still too; a per-pixel test
# left a stair-stepped copy of the rim beside it.
MASK = r"""
#version 450
layout(local_size_x = 16, local_size_y = 16) in;
layout(set = 0, binding = 0) uniform usampler2D u_key;      // nearest
layout(set = 0, binding = 1) uniform MP sampler2D u_scene;  // this frame's HUD-less picture, linear
layout(set = 0, binding = 2) uniform MP sampler2D u_prev;   // the previous real frame's, linear
layout(set = 0, binding = 3, rgba8) uniform writeonly image2D u_mask;   // r the still mask
layout(push_constant) uniform Push { vec2 rsize; vec2 psize; float back; } pc;   // back = 1 / t: the key's motion times this is a whole frame's
MP float diff3(MP vec3 a, MP vec3 b) { MP vec3 d = abs(a - b); return d.r + d.g + d.b; }
vec2 motion(uint k) { return vec2(float((k >> 10) & 1023u) - 512.0, float(k & 1023u) - 512.0) * 0.25; }
const vec2 offs[5] = vec2[5](vec2(0.0), vec2(1.0, 0.0), vec2(-1.0, 0.0), vec2(0.0, 1.0), vec2(0.0, -1.0));
// the motion test at texel q (already clamped): under ~1 px of motion either answer is the same, so the texel is not tested (0)
bool moving(ivec2 q, out vec2 m) {
    uint k = texelFetch(u_key, q, 0).r;
    m = motion(k) / pc.rsize;
    return !(k == 0u || dot(m, m) * dot(pc.psize, pc.psize) < 4.0);
}
// Smooth: the motion of THIS frame's pixel at q. The key at q holds the surface that lands at q, i.e. this frame's pixel at q - m, not
// the one at q; the test compares this frame's colour at q, so it used the motion of a pixel |m| away. Equal under uniform motion; under
// a fast turn the motion varies across the screen (perspective: a yaw moves the screen sides ~10-25 % more than the middle), and at
// 100+ px of motion that was a 10-30 px misregistration: every high-contrast texture read as unexplained, still, and was then cut into
// 8 x 8 blocks by the residual motion. This frame's pixel x lands at x + m(x), so m(x) = key(x + m(x)): two fixed-point steps from m.
// A hole at the guess keeps the last m
vec2 src_motion(ivec2 q, vec2 m) {
    if (!SMOOTH) return m;
    ivec2 rs = ivec2(pc.rsize) - 1;
    for (int i = 0; i < 2; ++i) {
        uint k = texelFetch(u_key, clamp(ivec2(floor(vec2(q) + 0.5 + m * pc.rsize)), ivec2(0), rs), 0).r;
        if (k == 0u) break;
        m = motion(k) / pc.rsize;
    }
    return m;
}
// Smooth: the texel's source a whole frame back lies outside the picture (content entering at a screen edge during a turn: the previous
// frame never showed it). Comparing this frame with the sampler's clamped edge column was always "unexplained", so the entering surface
// was marked still and cut into residual-motion blocks. No evidence either way: not still, the camera motion stands (the resolve takes
// this frame alone there)
bool off_prev(vec2 uv, vec2 m) {
    vec2 s = uv - pc.back * m;
    return SMOOTH && (any(lessThan(s, vec2(0.0))) || any(greaterThan(s, vec2(1.0))));
}
float decide(float e_still, float e_world) {
    // (unexplained needs both: textured walls moving right have a high world error from sub-texel misalignment, but unmoved is far worse
    // there; as a plain e_world > 1.5 they turned to unmoved blotches on the walls while panning)
    // (still needs a real difference: on flat surfaces both errors are noise and the test flipped texel by texel)
    bool st = e_still * 1.5 < e_world && e_world - e_still > 0.3;
    bool unexplained = e_world > 1.5 && e_world * 1.5 > e_still;
    return (st || unexplained) ? 1.0 : 0.0;
}
// the raw test at one texel (5 taps): stays put when better explained unmoved, or not explained by the camera motion at all
float raw(ivec2 q) {
    ivec2 rs = ivec2(pc.rsize);
    q = clamp(q, ivec2(0), rs - 1);
    vec2 m;
    if (!moving(q, m)) return 0.0;
    m = src_motion(q, m);
    vec2 uv = (vec2(q) + 0.5) / pc.rsize;
    if (off_prev(uv, m)) return 0.0;
    MP float e_still = 0.0, e_world = 0.0;
    for (int i = 0; i < 5; ++i) {
        vec2 t = uv + offs[i] / pc.rsize;
        MP vec3 c = texture(u_scene, t).rgb;
        e_still += diff3(c, texture(u_prev, t).rgb);
        e_world += diff3(c, texture(u_prev, t - pc.back * m).rgb);
    }
    return decide(e_still, e_world);
}
shared float tile[24][24];   // this group's 16 x 16 texels with a 4-texel border (each raw test runs 2.25 times; 8 x 8 groups ran it 4 times)
float ring(ivec2 l, int d) {
    return tile[l.y][l.x + d] + tile[l.y][l.x - d] + tile[l.y + d][l.x] + tile[l.y - d][l.x] + tile[l.y + d][l.x + d] + tile[l.y + d][l.x - d] +
           tile[l.y - d][l.x + d] + tile[l.y - d][l.x - d];
}
void main() {
    ivec2 base = ivec2(gl_WorkGroupID.xy) * 16 - 4;
    for (uint t = gl_LocalInvocationIndex; t < 576u; t += 256u) tile[t / 24u][t % 24u] = raw(base + ivec2(int(t % 24u), int(t / 24u)));
    barrier();
    ivec2 q = ivec2(gl_GlobalInvocationID.xy);
    if (any(greaterThanEqual(q, ivec2(pc.rsize)))) return;
    ivec2 l = ivec2(gl_LocalInvocationID.xy) + 4;
    // the vote: its own texel, 3 of the 8 texels 2 away or 4 of the 8 texels 4 away (the rim band of a translucent part of the followed
    // character, 2..4 texels between its caught inside and the moving world, stayed unmoved-or-not by chance and left an arc beside it)
    bool vote = ring(l, 2) >= 2.5 || ring(l, 4) >= 3.5;
    imageStore(u_mask, q, vec4(tile[l.y][l.x] > 0.5 || vote ? 1.0 : 0.0, 0.0, 0.0, 0.0));
}
"""

# Smooth: the residual motion of what the still mask holds (the character the follow camera keeps in place, which still turns, runs and
# jumps between the two real frames: without a vector it was a cross-fade of two poses with doubled translucent edges).
# Screen-still already, so no camera compensation: the search is between the two pictures as they are. FSR 3's optical flow cut down:
# 8 x 8 render-pixel blocks, only where the mask is (dilated by 8 render pixels), luma, SAD, a 1/8 level +-4 full search then 1/4 level
# refinement in steps of 1, 1/2, 1/4, zero motion when it matches as well; then RF_REF refines it per 4 x 4 sub-block.
RF_COMMON = r"""
#version 450
layout(local_size_x = 8, local_size_y = 8) in;
layout(set = 0, binding = 0) uniform sampler2D u_scene;     // this frame's HUD-less picture, linear
layout(set = 0, binding = 1) uniform sampler2D u_prev;      // the previous real frame's, linear
layout(set = 0, binding = 2) uniform sampler2D u_mask;      // the still mask (render size), linear
layout(set = 0, binding = 3, rgba16f) uniform writeonly image2D o_lum;   // render / 4: r this frame's luma, g the previous one's, b mask;
                                                                          // RF_REF overwrites it with the refined motion
layout(set = 0, binding = 4) uniform sampler2D u_lum;       // the same image, linear
layout(set = 0, binding = 5, rgba16f) uniform writeonly image2D o_flow;  // render / 8, per block: xy f (render px), z its cost (-1: no mask), w the cost of 0
layout(set = 0, binding = 6) uniform sampler2D u_flow;      // the same image, nearest
layout(push_constant) uniform Push { vec2 rsize; vec2 lsize; vec2 fsize; } pc;
"""

# per 4 x 4 render block: the mean luma of both pictures (4 bilinear taps each) and whether any of its 16 mask texels is set (4 linear taps on
# mask texel corners, each the mean of 2 x 2)
RF_LUM = RF_COMMON + r"""
float lum(vec3 c) { float l = dot(c, vec3(0.299, 0.587, 0.114)); return l / (1.0 + l); }   // HDR scene values compressed
void main() {
    ivec2 q = ivec2(gl_GlobalInvocationID.xy);
    if (q.x >= int(pc.lsize.x) || q.y >= int(pc.lsize.y)) return;
    vec2 c = vec2(q) * 4.0 + 2.0;
    float a = 0.0, b = 0.0, r = 0.0;
    for (int i = 0; i < 4; ++i) {
        vec2 uv = (c + vec2((i & 1) != 0 ? 1.0 : -1.0, (i & 2) != 0 ? 1.0 : -1.0)) / pc.rsize;
        a += lum(textureLod(u_scene, uv, 0.0).rgb);
        b += lum(textureLod(u_prev, uv, 0.0).rgb);
        r = max(r, textureLod(u_mask, uv, 0.0).r);
    }
    imageStore(o_lum, q, vec4(0.25 * a, 0.25 * b, r > 0.1 ? 1.0 : 0.0, 0.0));
}
"""

# per block: the half vector h (luma texels) with this frame at x - h matching the previous one at x + h; x is the block's centre, a luma
# texel corner. Coordinates in luma texels, texel k spanning k..k+1. Stored as the full vector f = 2h in render pixels.
RF_FLOW = RF_COMMON + r"""
vec2 L(vec2 p) { return textureLod(u_lum, p / pc.lsize, 0.0).rg; }
float cost0(vec2 x, vec2 h) {   // the 1/4 level: mean over the block's 4 x 4 luma texels
    float c = 0.0;
    for (int j = 0; j < 4; ++j)
        for (int i = 0; i < 4; ++i) {
            vec2 o = x + vec2(float(i) - 1.5, float(j) - 1.5);
            c += abs(L(o - h).x - L(o + h).y);
        }
    return c * (1.0 / 16.0);
}
float cost1(vec2 x, vec2 h) {   // the 1/8 level: x and h whole, so each tap sits on a texel corner and is the 2 x 2 mean; 3 x 3 taps 2 apart
    float c = 0.0;
    for (int j = -2; j <= 2; j += 2)
        for (int i = -2; i <= 2; i += 2) {
            vec2 o = x + vec2(float(i), float(j));
            c += abs(L(o - h).x - L(o + h).y);
        }
    return c * (1.0 / 9.0);
}
float pen(vec2 h) { return 0.002 * length(h); }   // flat areas: the shortest vector (FSR's top-left bias fix, as a length bias)
void main() {
    ivec2 b = ivec2(gl_GlobalInvocationID.xy);
    if (b.x >= int(pc.fsize.x) || b.y >= int(pc.fsize.y)) return;
    vec2 x = vec2(b) * 2.0 + 1.0;
    float reg = 0.0;   // the mask within 2 luma texels (8 render px): corner taps 2 apart cover texels 2b - 2 .. 2b + 3
    for (int j = -2; j <= 2; j += 2)
        for (int i = -2; i <= 2; i += 2) reg = max(reg, textureLod(u_lum, (x + vec2(float(i), float(j))) / pc.lsize, 0.0).b);
    if (reg < 0.1) { imageStore(o_flow, b, vec4(0.0, 0.0, -1.0, 0.0)); return; }
    float c0 = cost0(x, vec2(0.0)), raw = c0;
    vec2 bh = vec2(0.0);
    if (c0 > 0.004) {   // else the block did not change: no motion to find
        float best = cost1(x, vec2(0.0));
        for (int dy = -4; dy <= 4; ++dy)   // +-4 luma texels of half vector: f up to +-32 render px
            for (int dx = -4; dx <= 4; ++dx) {
                vec2 h = vec2(float(dx), float(dy));
                float c = cost1(x, h) + pen(h);
                if (c < best) { best = c; bh = h; }
            }
        raw = cost0(x, bh);
        best = raw + pen(bh);
        for (float s = 1.0; s > 0.2; s *= 0.5) {   // the 1/4 level around the winner: steps 1, 1/2, 1/4 (f to 2 render px)
            vec2 ch = bh;
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx) {
                    if (dx == 0 && dy == 0) continue;
                    vec2 h = ch + vec2(float(dx), float(dy)) * s;
                    float r = cost0(x, h), c = r + pen(h);
                    if (c < best) { best = c; bh = h; raw = r; }
                }
        }
        if (c0 <= best) { bh = vec2(0.0); raw = c0; }   // zero motion when it matches as well (FSR's local search fallback)
    }
    imageStore(o_flow, b, vec4(8.0 * bh, raw, c0));
}
"""

# Into the render / 4 luma image (done with by then), which the resolve reads as its u_rflow. First the 3 x 3 vector median over the
# blocks that have a vector (the neighbour with the least summed distance to the others: one block that locked onto the wrong patch takes
# its neighbours' vector; 0 for a block without the mask), interpolated bilinearly between the 4 nearest block medians at this texel.
# Limbs swing faster than the body and are smaller than an 8 x 8 block, so the median hands them the body's vector and its two samples hit
# the limb in one frame and floor or body in the other (two feet, two hands). Per 4 x 4 render-px sub-block: where the median's
# symmetric match (this frame at x - v / 2, previous at x + v / 2; 4 corner taps per frame, each the 2 x 2 mean) disagrees at any corner
# (>= 0.15, the resolve's own blend limit), the sub-block tests the raw (pre-median) vectors of the 3 x 3 blocks around it and zero (a
# planted foot) by the mean match over its 4 corners, length bias 0.002 per render px off the median (a coincidental colour match on a
# far vector loses to a near one); the best replaces xy, z (cost) and w stay the median's. 8 colour taps per sub-block, 88 more on
# disagreeing ones.
RF_REF = RF_COMMON + r"""
vec4 med(ivec2 b) {
    ivec2 fs = ivec2(pc.fsize);
    b = clamp(b, ivec2(0), fs - 1);
    vec4 c = texelFetch(u_flow, b, 0);
    if (c.z < 0.0) return vec4(0.0);
    vec4 n[9];
    int k = 0;
    for (int j = -1; j <= 1; ++j)
        for (int i = -1; i <= 1; ++i) {
            vec4 v = texelFetch(u_flow, clamp(b + ivec2(i, j), ivec2(0), fs - 1), 0);
            if (v.z >= 0.0) n[k++] = v;
        }
    vec4 m = c;
    float best = 1e30;
    for (int i = 0; i < k; ++i) {
        float s = 0.0;
        for (int j = 0; j < k; ++j) { vec2 d = n[i].xy - n[j].xy; s += dot(d, d); }
        if (s < best) { best = s; m = n[i]; }
    }
    return m;
}
float match(vec2 x, vec2 v) {   // x, v in render px
    vec2 a = x - 0.5 * v, p = x + 0.5 * v;
    float c = 0.0;
    for (int i = 0; i < 4; ++i) {
        vec2 o = vec2((i & 1) != 0 ? 1.0 : -1.0, (i & 2) != 0 ? 1.0 : -1.0);
        vec3 d = abs(textureLod(u_scene, (a + o) / pc.rsize, 0.0).rgb - textureLod(u_prev, (p + o) / pc.rsize, 0.0).rgb);
        c += d.r + d.g + d.b;
    }
    return 0.25 * c;
}
void main() {
    ivec2 q = ivec2(gl_GlobalInvocationID.xy);
    if (q.x >= int(pc.lsize.x) || q.y >= int(pc.lsize.y)) return;
    vec2 g = vec2(q) * 0.5 - 0.25;   // the texel centre 4q + 2 in block texels (centres at 8b + 4)
    ivec2 b0 = ivec2(floor(g));
    vec2 w = g - vec2(b0);
    vec4 m = mix(mix(med(b0), med(b0 + ivec2(1, 0)), w.x), mix(med(b0 + ivec2(0, 1)), med(b0 + ivec2(1, 1)), w.x), w.y);
    ivec2 fs = ivec2(pc.fsize), b = min(q / 2, fs - 1);
    vec2 x = vec2(q) * 4.0 + 2.0;
    if (texelFetch(u_flow, b, 0).z >= 0.0) {
        // the gate, per corner (the mean over 4 would hide one disagreeing corner)
        vec2 a = x - 0.5 * m.xy, p = x + 0.5 * m.xy;
        float dmax = 0.0, best = 0.0;
        for (int i = 0; i < 4; ++i) {
            vec2 o = vec2((i & 1) != 0 ? 1.0 : -1.0, (i & 2) != 0 ? 1.0 : -1.0);
            vec3 d = abs(textureLod(u_scene, (a + o) / pc.rsize, 0.0).rgb - textureLod(u_prev, (p + o) / pc.rsize, 0.0).rgb);
            float e = d.r + d.g + d.b;
            dmax = max(dmax, e);
            best += 0.25 * e;
        }
        if (dmax >= 0.15) {
            vec2 bv = m.xy;
            for (int i = 0; i < 10; ++i) {
                vec2 v = vec2(0.0);
                if (i < 9) {
                    vec4 r = texelFetch(u_flow, clamp(b + ivec2(i % 3 - 1, i / 3 - 1), ivec2(0), fs - 1), 0);
                    if (r.z < 0.0) continue;
                    v = r.xy;
                }
                float c = match(x, v) + 0.002 * length(v - m.xy);
                if (c < best) { best = c; bv = v; }
            }
            m.xy = bv;
        }
    }
    imageStore(o_lum, q, m);
}
"""

# The generated picture at the picture size. Pixels where the real picture differs from its HUD-less copy are the game's HUD: taken from
# the real picture as they are, unmoved. Elsewhere each pixel takes the motion of the surface that landed on its render texel and samples
# where that surface was.
# Fast: this frame's HUD-less picture moved forward along the key; a hole takes the nearest surface around for a crack (a hit within 2
# texels) and else the farthest at the first ring with a hit (1..16 texels out in 8 directions: the background behind the edge). A
# still output pixel keeps this frame's colour; a surface whose source is still is not moved there (filled as a hole), so the character
# neither slides with the world nor leaves a copy behind.
# Smooth (interp): the key holds this frame's surfaces moved half a frame BACK: at uv this frame shows that surface at uv - m, the
# previous frame at uv + m. Where both agree: their mean. Uncovered, still, or disagreeing: the frame that shows it (see interp). The
# still region moves along its residual motion (resid), and the depth motion overrules the still mask where it explains the pixel
# clearly better (resolve_main).
RESOLVE = r"""
#version 450
layout(set = 0, binding = 0) uniform usampler2D u_key;      // nearest
layout(set = 0, binding = 1) uniform MP sampler2D u_scene;  // the HUD-less picture, linear
layout(set = 0, binding = 2) uniform MP sampler2D u_final;  // the real picture (with the HUD), texelFetch
layout(set = 0, binding = 3) uniform MP sampler2D u_prev;   // the previous real frame's HUD-less picture, linear
layout(set = 0, binding = 4) uniform sampler2D u_mask;      // the still mask at the render size, linear
layout(set = 0, binding = 5) buffer Stats { uint bad; uint seen; } st;   // Smooth, on an 8 x 8 grid: pixels neither frame explains, of those tested
layout(set = 0, binding = 6) uniform sampler2D u_dcur;      // Smooth: this real frame's nearness (render size), nearest
layout(set = 0, binding = 7) uniform sampler2D u_dprev;     // Smooth: the previous real frame's
layout(set = 0, binding = 8) uniform sampler2D u_rflow;     // Smooth: the still region's residual motion (RF_REF), linear
layout(set = 0, binding = 9) uniform usampler2D u_key2;     // Smooth: the splat's background keys (nearness inverted), nearest
layout(set = 0, binding = 10) uniform usampler2D u_keyp;    // Smooth: key_prev, the previous frame's backward splat, nearest
layout(push_constant) uniform Push {
    vec2 rsize;    // render size (the key)
    vec2 psize;    // picture size
    float hud;     // 1: u_final differs from u_scene where the HUD is; 0: no HUD-less copy this frame (u_scene is u_final)
    float prev;    // 1: u_prev holds the previous real frame (still pixels are found); 0: none
    vec2 pad;
    vec4 enc;      // x: -1 the picture as resolved (into our own image, the output pass encodes it), else drawn straight into the swapchain
                   // image with the output pass's encode: 0 copy, 1 scene-linear to sRGB, 2 to HDR10, 3 to scRGB; y paper white, z peak nits
    vec4 dj;       // Smooth: xy / zw the unjittered offset (uv) of u_dcur's / u_dprev's texels, (-jitter.x, jitter.y) / 2 of each frame
} pc;
layout(location = 0) out vec4 o_color;
// the output pass's encodes (gen_extras_shaders.py kOutEncodeFrag), for the direct draw
vec3 srgb_oetf(vec3 x) {
    x = clamp(x, 0.0, 1.0);
    return mix(1.055 * pow(x, vec3(1.0 / 2.4)) - 0.055, x * 12.92, lessThanEqual(x, vec3(0.0031308)));
}
vec3 pq_encode(vec3 nits) {
    vec3 ym = pow(clamp(nits / 10000.0, 0.0, 1.0), vec3(2610.0 / 16384.0));
    return pow((vec3(3424.0 / 4096.0) + (2413.0 / 4096.0 * 32.0) * ym) / (vec3(1.0) + (2392.0 / 4096.0 * 32.0) * ym), vec3(2523.0 / 4096.0 * 128.0));
}
vec2 motion(uint k) { return vec2(float((k >> 10) & 1023u) - 512.0, float(k & 1023u) - 512.0) * 0.25; }
MP float diff3(MP vec3 a, MP vec3 b) { MP vec3 d = abs(a - b); return d.r + d.g + d.b; }
// stays put at uv (the mask pass already voted over its neighbours)
bool still(vec2 uv) {
    if (pc.prev < 0.5) return false;
    ivec2 rs = ivec2(pc.rsize);
    return texelFetch(u_mask, clamp(ivec2(uv * pc.rsize), ivec2(0), rs - 1), 0).r > 0.5;
}
float still_w(vec2 uv) {   // the mask, bilinear between its render texels (a linear sampler; still() uses texelFetch)
    if (pc.prev < 0.5) return 0.0;
    return texture(u_mask, uv).r;
}
// the nearness images are in their frame's jittered grid (the splat writes each texel's raw depth); the unjittered place s is texel
// s - dj there (see the splat's jo()). Nearest sampler: one texel, never a mix of the surfaces across an edge
vec2 dc_uv(vec2 s) { return s - pc.dj.xy; }
vec2 dp_uv(vec2 s) { return s - pc.dj.zw; }
bool depth_wins = false;  // Smooth: the depth motion overrules the still mask at this pixel (resolve_main)
void hud_over(ivec2 o) {   // the HUD from the real picture, where it differs from the HUD-less copy
    if (pc.hud < 0.5) return;
    MP vec4 f = texelFetch(u_final, o, 0);
    if (any(greaterThan(abs(f - texelFetch(u_scene, o, 0)), vec4(0.5 / 255.0)))) o_color = f;
}
// a crack at hole q: both opposite neighbours on an axis landed at nearly the same nearness (one surface with a rounding gap)
bool crack(ivec2 q) {
    ivec2 rs = ivec2(pc.rsize) - 1;
    uint l = texelFetch(u_key, clamp(q - ivec2(1, 0), ivec2(0), rs), 0).r, r = texelFetch(u_key, clamp(q + ivec2(1, 0), ivec2(0), rs), 0).r;
    uint u = texelFetch(u_key, clamp(q - ivec2(0, 1), ivec2(0), rs), 0).r, d = texelFetch(u_key, clamp(q + ivec2(0, 1), ivec2(0), rs), 0).r;
    return (l != 0u && r != 0u && abs(int(l >> 20) - int(r >> 20)) < 41) ||   // 41: 1 % of the nearness range
           (u != 0u && d != 0u && abs(int(u >> 20) - int(d >> 20)) < 41);
}
// Smooth, the surface for a hole: the nearest around only for a real crack (crack()); any other hole takes the farthest at the first
// ring with a hit, the background's motion (FSR 3: disocclusions take the background vector). "A hit within 2 texels" alone is no
// crack: the strip an edge uncovers in half a frame is 1-4 texels wide, so it always had the edge within 2 texels and took the
// foreground's motion, its colour fetched again beside it (thin pillar edges doubled, hands and feet stretched over the floor)
uint fill_key(ivec2 q) {
    ivec2 rs = ivec2(pc.rsize);
    const int radii[7] = int[7](1, 2, 3, 5, 8, 12, 16);
    const ivec2 dirs[8] = ivec2[8](ivec2(1, 0), ivec2(-1, 0), ivec2(0, 1), ivec2(0, -1), ivec2(1, 1), ivec2(-1, 1), ivec2(1, -1), ivec2(-1, -1));
    bool cr = crack(q);
    uint best = 0u, near = 0u;
    for (int i = 0; i < 7; ++i) {
        for (int j = 0; j < 8; ++j) {
            uint n = texelFetch(u_key, clamp(q + dirs[j] * radii[i], ivec2(0), rs - 1), 0).r;
            if (n != 0u && (best == 0u || n < best)) best = n;
            if (n > near) near = n;
        }
        if (i == 1 && near != 0u && cr) return near;
        if (best != 0u && i >= 1) break;
    }
    return best;
}
// Smooth: the background key the splat wrote over the strip a depth edge uncovers (far wins), as a normal key; 0: none. Not in a crack,
// which keeps that surface
uint sec_key(ivec2 q) {
    if (!SMOOTH) return 0u;
    uint s = texelFetch(u_key2, q, 0).r;
    if (s == 0u || crack(q)) return 0u;
    return (4096u - (s >> 20)) << 20 | (s & 0xFFFFFu);
}
// the still region moved along its own residual motion f (render px, the full vector between the real frames: this frame shows the
// pixel at uv - f / 2, the previous one at uv + f / 2). Agreeing samples blend; disagreeing ones (one frame's sample is covered, or f is
// wrong for it) take one frame whole, never a 50/50 mix of two poses (a doubled translucent edge). That frame is the one
// whose source block matched best: its own vector close to f (it lies on the same motion) and a low block cost.
MP vec4 resid(vec2 uv, vec2 lo, vec2 hi) {
    vec2 f = texture(u_rflow, uv).xy, h = f / pc.rsize;
    vec2 uc = clamp(uv - 0.5 * h, lo, hi), up = clamp(uv + 0.5 * h, lo, hi);
    MP vec4 a = texture(u_scene, uc), b = texture(u_prev, up);
    float d = diff3(a.rgb, b.rgb);
    if (d < 0.15) return mix(a, b, 0.5);
    vec4 fa = texture(u_rflow, uc), fb = texture(u_rflow, up);
    // (40 px per unit of mean luma error: a first exchange rate between the two)
    float ea = length(fa.xy - f) + 40.0 * max(fa.z, 0.0), eb = length(fb.xy - f) + 40.0 * max(fb.z, 0.0);
    return mix(mix(a, b, 0.5), ea <= eb ? a : b, smoothstep(0.15, 0.45, d));
}
// key_prev, the surface the PREVIOUS frame lands here (backward splat; m as a forward key, its source at uv + m), 0: none, or its source
// is the still character (as k: not moved)
uint prev_key(ivec2 q, vec2 uv) {
    uint kp = texelFetch(u_keyp, q, 0).r;
    return kp != 0u && still(uv + motion(kp) / pc.rsize) ? 0u : kp;
}
// a source position outside the picture (uv units). Content entering or leaving at a screen edge during a turn is shown by one real
// frame only; the other frame's sample was the sampler's clamp of its edge column, a tall smeared strip. Off-screen sources are never
// used: the frame that shows it alone (no blend, no agreement test). The fetches themselves still clamp at the half-texel rim
bool off_pic(vec2 s) { return any(lessThan(s, vec2(0.0))) || any(greaterThan(s, vec2(1.0))); }
// Smooth, with a previous frame (pc.prev): k is this frame's key, w the still weight, cs this frame's HUD-less colour at uv.
void interp(ivec2 o, vec2 uv, ivec2 q, uint k, float w, MP vec4 cs, vec2 half_px) {
    vec2 lo = half_px, hi = 1.0 - half_px;
    MP vec4 c;
    bool bad = false;
    uint kp = prev_key(q, uv);
    float ng = float((k >> 20) - 1u) / 4094.0, ngp = float((kp >> 20) - 1u) / 4094.0;
    float tol = 0.002 + 0.02 * ng;
    // key_prev wins when k is empty (what only the previous frame shows: the strip an edge covers by this frame) or k is clearly
    // farther (an edge of the previous frame in front of this frame's background); then the previous frame at its source, nothing
    // blended or tested. Both splats move a texel beside a depth edge as its nearest neighbour, with that neighbour's nearness, so a
    // landing can claim the foreground's nearness while its source shows the background (a rim): each landing counts only as what its
    // own frame shows at its source (nearness within the tolerance of its key). A rim kp never wins; with k empty that is a hole, filled
    // from the background side (fill_key)
    bool kp_wins = kp != 0u && (k == 0u || ngp > ng + tol);
    if (kp != 0u) {
        bool real_p = abs(texture(u_dprev, dp_uv(clamp(uv + motion(kp) / pc.rsize, lo, hi))).r - ngp) <= 0.002 + 0.02 * ngp;
        bool real_c = k != 0u && abs(texture(u_dcur, dc_uv(clamp(uv - motion(k) / pc.rsize, lo, hi))).r - ng) <= tol;
        kp_wins = real_p && (k == 0u || !real_c || ngp > ng + tol);
    }
    // nothing of this frame lands here and the surface kp carries is off-screen in this frame (entering at the opposite edge seen from
    // the previous frame): only the previous frame shows it, so kp wins even where the source test failed
    if (kp != 0u && k == 0u && off_pic(uv - motion(kp) / pc.rsize)) kp_wins = true;
    if (kp_wins) {
        c = texture(u_prev, clamp(uv + motion(kp) / pc.rsize, lo, hi));
    } else if (k != 0u) {
        vec2 m = motion(k) / pc.rsize;
        vec2 uc = uv - m, up = uv + m;
        MP vec4 cc = texture(u_scene, clamp(uc, lo, hi)), cp = texture(u_prev, clamp(up, lo, hi));
        bool agree = (depth_wins || !still(uv + m)) && diff3(cc.rgb, cp.rgb) < 0.3;
        // disagreeing (FSR 3 ComputeDepthClip idea): is the surface this pixel shows (the splat's winner, its nearness in the key)
        // visible where it lands in each real frame? A real frame whose landing spot is clearly nearer has an occluder there (the wall
        // edge over the sky): take the other frame. Visible in both or neither: this frame
        if (!agree) {
            float npv = texture(u_dprev, dp_uv(clamp(uv + m, lo, hi))).r, ncu = texture(u_dcur, dc_uv(clamp(uv - m, lo, hi))).r;
            bool vis_p = npv <= ng + tol, vis_c = ncu <= ng + tol;
            c = vis_p && !vis_c ? cp : cc;
        } else
            c = mix(cc, cp, 0.5);
        bool oc = off_pic(uc), op = off_pic(up);   // one source off-screen: the other frame alone
        if (oc != op) c = op ? cc : cp;
        bad = !agree && w < 0.5;
    } else {
        uint b = sec_key(q);
        if (b == 0u) b = fill_key(q);
        vec2 m = b != 0u ? motion(b) / pc.rsize : vec2(0.0);
        MP vec4 cc = texture(u_scene, clamp(uv - m, lo, hi)), cp = texture(u_prev, clamp(uv + m, lo, hi));
        bool okc = !still(uv - m), okp = !still(uv + m);
        // a hole the motion uncovered (not the character) is behind this frame's edge: the previous frame shows it
        c = okp ? (okc && b != 0u && texelFetch(u_key, q, 0).r != 0u ? mix(cc, cp, 0.5) : cp) : cc;
        // the frame that shows background there (the farther surface at its landing spot); the previous frame alone painted the
        // character's old pose into the strip its new pose uncovered (a second copy of its edge)
        if (b != 0u) {
            float npv = texture(u_dprev, dp_uv(clamp(uv + m, lo, hi))).r, ncu = texture(u_dcur, dc_uv(clamp(uv - m, lo, hi))).r;
            if (okc && ncu + 0.002 < npv) c = cc;
            else if (okp && npv + 0.002 < ncu) c = cp;
        }
        bool oc = off_pic(uv - m), op = off_pic(uv + m);   // one source off-screen: the other frame alone
        if (b != 0u && oc != op) c = op ? cc : cp;
        bad = !okp && w < 0.5;
    }
    if ((o.x & 7) == 0 && (o.y & 7) == 0 && w < 0.5) {
        atomicAdd(st.seen, 1u);
        if (bad) atomicAdd(st.bad, 1u);
    }
    // what stays put on screen (the character the camera follows) moves along its residual motion
    MP vec4 cf = w > 0.0 ? resid(uv, lo, hi) : cs;
    o_color = mix(c, cf, w);
    hud_over(o);
}
void resolve_main() {
    ivec2 o = ivec2(gl_FragCoord.xy);
    vec2 uv = gl_FragCoord.xy / pc.psize;
    MP vec4 cs = texture(u_scene, uv);
    ivec2 rs = ivec2(pc.rsize);
    ivec2 q = clamp(ivec2(uv * pc.rsize), ivec2(0), rs - 1);
    uint k = texelFetch(u_key, q, 0).r;
    // how still this pixel is: the mask filtered between its render texels. Inside the character 1 (this frame's colour, unmoved),
    // across its edge a blend: a hard switch at the render size showed as a stair-stepped, doubled rim beside a translucent edge
    float w = k != 0u ? still_w(uv) : 0.0;
    // Smooth: the still mask is overruled where the depth (camera) motion explains this pixel clearly better than the residual motion.
    // The mask's "unexplained" test fires on any high-contrast texture misregistered by a few px (and its vote spreads it 2-4 texels),
    // which took static walls off their exact depth motion (a near wall's lattice cut into residual-motion blocks). Depth motion wins
    // when both real frames agree along it (this frame at uv - m, the previous at uv + m, RGB diff3 < 0.15) and the residual motion's
    // two samples are worse by 0.15 or more, or wherever its own pair roughly agrees (< 0.3, interp()'s agreement bound) and the
    // residual fit is not better by 0.1: the residual field (one vector per 8 x 8 block, bilinear between block centres) gives every
    // pixel of a block near a depth edge the block's vector, which on a high-frequency texture fits only some pixels (a speaker grille
    // broken into 8 x 8 blocks of shifted texture). The followed character keeps the mask: the camera motion moves it as world, its two
    // samples along that motion are background and character (ed well over 0.3). Only pixels the mask touches pay its 2-4 taps
    if (SMOOTH && pc.prev > 0.5 && k != 0u) {
        vec2 m = motion(k) / pc.rsize, lo = 0.5 / pc.psize, hi = 1.0 - lo;
        if (w > 0.0 || still(uv - m)) {
            float ed = diff3(texture(u_scene, clamp(uv - m, lo, hi)).rgb, texture(u_prev, clamp(uv + m, lo, hi)).rgb);
            vec2 h = texture(u_rflow, uv).xy / pc.rsize;
            float er = diff3(texture(u_scene, clamp(uv - 0.5 * h, lo, hi)).rgb, texture(u_prev, clamp(uv + 0.5 * h, lo, hi)).rgb);
            depth_wins = (ed < 0.15 && ed + 0.15 <= er) || (ed < 0.3 && er + 0.1 > ed);
            if (depth_wins) w = 0.0;
        }
    }
    // Smooth: this pixel's surface is on-screen in this frame but its previous-frame source (uv + m) is off-screen (entering at a screen
    // edge): neither the still mask (its off-screen rule already clears it there) nor the residual motion has evidence, the depth motion
    // alone does
    if (SMOOTH && pc.prev > 0.5 && k != 0u && !depth_wins) {
        vec2 m = motion(k) / pc.rsize, sp = uv + m, sc = uv - m;
        if (off_pic(sp) && !off_pic(sc)) {
            depth_wins = true;
            w = 0.0;
        }
    }
    if (w > 0.999 && (!SMOOTH || pc.prev < 0.5)) {
        o_color = cs;
        hud_over(o);
        return;
    }
    // the surface moved here is still: not moved, filled. (Keeping this pixel's own colour instead scored worse and looked no better;
    // moving edges with the nearest surface around them scored worse.)
    if (k != 0u && !depth_wins && still(uv - motion(k) / pc.rsize)) k = 0u;
    vec2 half_px = 0.5 / pc.psize;
    if (SMOOTH && pc.prev > 0.5) { interp(o, uv, q, k, w, cs, half_px); return; }

    if (k == 0u) {   // Smooth: the uncovered strip's background key first (its source still: not it, as above)
        k = sec_key(q);
        if (k != 0u && still(uv - motion(k) / pc.rsize)) k = 0u;
    }
    if (k == 0u) {
        const int radii[7] = int[7](1, 2, 3, 5, 8, 12, 16);
        const ivec2 dirs[8] = ivec2[8](ivec2(1, 0), ivec2(-1, 0), ivec2(0, 1), ivec2(0, -1), ivec2(1, 1), ivec2(-1, 1), ivec2(1, -1), ivec2(-1, -1));
        // a crack (a hit within 2 texels) takes the NEAREST surface around: inside a wall near its edge the farthest one pulled the
        // background through as dark specks along the edge. A wider hole (uncovered by the motion) takes the farthest surface at its
        // first ring with a hit.
        uint best = 0u, near = 0u;
        for (int i = 0; i < 7; ++i) {
            for (int j = 0; j < 8; ++j) {
                uint n = texelFetch(u_key, clamp(q + dirs[j] * radii[i], ivec2(0), rs - 1), 0).r;
                if (n != 0u && (best == 0u || n < best)) best = n;     // the smallest depth field: the farthest surface
                if (n > near) near = n;                                 // the largest: the nearest
            }
            if (i == 1 && near != 0u) { best = near; break; }
            if (best != 0u && i >= 1) break;
        }
        k = best;
    }
    vec2 src = uv - (k != 0u ? motion(k) / pc.rsize : vec2(0.0));
    MP vec4 c = texture(u_scene, clamp(src, half_px, 1.0 - half_px));
    o_color = mix(c, cs, w);
    hud_over(o);
}
void main() {
    resolve_main();
    int mode = int(pc.enc.x + 0.5);
    if (pc.enc.x < -0.5) return;
    if (mode == 0) { o_color.a = 1.0; return; }   // as the output pass writes it: opaque
    vec3 rgb = o_color.rgb;
    if (mode == 1) o_color = vec4(srgb_oetf(rgb), 1.0);
    else if (mode == 2) {
        vec3 r2020 = vec3(dot(vec3(0.6274, 0.3293, 0.0433), rgb), dot(vec3(0.0691, 0.9195, 0.0114), rgb), dot(vec3(0.0164, 0.0880, 0.8956), rgb));
        o_color = vec4(pq_encode(clamp(min(r2020 * pc.enc.y, vec3(pc.enc.z)), 0.0, 10000.0)), 1.0);
    } else o_color = vec4(min(rgb * pc.enc.y, vec3(pc.enc.z)) / 80.0, 1.0);
}
"""

SPLAT, MASK, RESOLVE = with_spec(SPLAT), with_spec(MASK), with_spec(RESOLVE)
SHADERS = [("kFramegenSplatComp", "splat.comp", SPLAT), ("kFramegenMaskComp", "mask.comp", MASK), ("kFramegenRfLumComp", "rf_lum.comp", RF_LUM),
           ("kFramegenRfFlowComp", "rf_flow.comp", RF_FLOW), ("kFramegenRfRefComp", "rf_ref.comp", RF_REF), ("kFramegenVert", "fg.vert", VERT),
           ("kFramegenResolveFrag", "resolve.frag", RESOLVE)]

HEADER = """// GENERATED by scripts/gen_framegen_shaders.py: do not edit
// SPIR-V of our frame generation (extras/framegen_pipelines.cpp), compiled with glslc -O --target-env=vulkan1.3 and checked with spirv-val.
// kFramegenSplatComp, kFramegenMaskComp and kFramegenResolveFrag take specialization constant 0, SMOOTH (bool: Fast false, Smooth true).
//
// kFramegenSplatComp: compute, local size 8 x 8: dispatch (ceil(w / 8), ceil(h / 8), 1) at the render size.
//   Descriptors (set 0): binding 0 COMBINED_IMAGE_SAMPLER (scene depth), binding 1 STORAGE_IMAGE r32ui (key, cleared to 0 first),
//   binding 2 STORAGE_IMAGE r32f (nearness), binding 3 STORAGE_IMAGE r32ui (Smooth: background keys, cleared; Fast: the key again).
//   Push constants: 112 bytes: mat4 reproj, vec2 jitter, vec2 size, vec2 zmap, float t, float reversed, float back, pad, vec2 unj (the
//   jitter of binding 0's depth; Smooth). back = 1 (Smooth): the backward splat: binding 0 the previous frame's nearness, 1 and 3
//   key_prev, 2 not written.
// kFramegenMaskComp: compute, local size 16 x 16, at the render size. Descriptors: 0 key (r32ui, nearest), 1 HUD-less picture (linear),
//   2 previous HUD-less picture (linear), 3 STORAGE_IMAGE rgba8 (r the still mask). Push constants: 20 bytes: vec2 rsize, vec2 psize,
//   float back (1 / t).
// kFramegenRfLumComp, kFramegenRfFlowComp, kFramegenRfRefComp (Smooth): compute, local size 8 x 8, one layout: 0, 1 pictures, 2 still mask
//   (linear), 3 STORAGE_IMAGE rgba16f (render / 4 luma), 4 the same (linear), 5 STORAGE_IMAGE rgba16f (render / 8 block motion), 6 the
//   same (nearest). Push constants: 24 bytes: vec2 render size, vec2 lsize (render / 4), vec2 fsize (render / 8). Lum and Ref: one
//   invocation per render / 4 texel (Ref writes binding 3: the refined motion field, read by the resolve as binding 8); Flow: per block.
// kFramegenVert: full-screen triangle, 3 vertices, no inputs.
// kFramegenResolveFrag: fragment, one colour output (the generated picture).
//   Descriptors (set 0): 0 key (r32ui, nearest), 1 HUD-less picture (linear), 2 real picture (texelFetch), 3 previous HUD-less picture
//   (linear), 4 still mask (linear), 5 STORAGE_BUFFER stats (2 uint: bad, seen), 6, 7 this and the previous frame's nearness (nearest),
//   8 residual motion (linear), 9 background keys (nearest), 10 key_prev (nearest); all images COMBINED_IMAGE_SAMPLER. Smooth reads 6..10.
//   Push constants: 64 bytes: vec2 rsize, vec2 psize, float hud, float prev, pad, vec4 enc (direct draw encode), vec4 dj (bindings 6 / 7's
//   unjittered offset in uv).
"""


def compile_one(glslc, spirv_val, tmp, name, src):
    path = os.path.join(tmp, name)
    with open(path, "w", newline="\n") as f:
        f.write(src)
    res = subprocess.run([glslc, "-O", "--target-env=vulkan1.3", "-o", "-", path], capture_output=True)
    if res.returncode != 0:
        sys.stderr.write("glslc failed (%s):\n%s" % (name, res.stderr.decode(errors="replace")))
        sys.exit(1)
    spv = res.stdout
    spv_path = path + ".spv"
    with open(spv_path, "wb") as f:
        f.write(spv)
    v = subprocess.run([spirv_val, "--target-env", "vulkan1.3", spv_path], capture_output=True, text=True)
    if v.returncode != 0:
        sys.stderr.write("spirv-val failed (%s):\n%s\nFAILED: framegen_shaders.inc not written\n" % (name, v.stdout + v.stderr))
        sys.exit(1)
    return [int.from_bytes(spv[i:i + 4], "little") for i in range(0, len(spv), 4)]


def main():
    glslc = tool("GLSLC", "glslc")
    spirv_val = tool("SPIRV_VAL", "spirv-val")
    lines = [HEADER]
    with tempfile.TemporaryDirectory() as tmp:
        for sym, name, src in SHADERS:
            words = compile_one(glslc, spirv_val, tmp, name, src)
            lines.append("static const uint32_t %s[] = {" % sym)
            for i in range(0, len(words), 8):
                lines.append("    " + ", ".join("0x%08x" % w for w in words[i:i + 8]) + ",")
            lines.append("};")
    with open(out_path, "w", newline="\n") as f:
        f.write("\n".join(lines) + "\n")
    print("wrote %s" % out_path)


if __name__ == "__main__":
    main()
