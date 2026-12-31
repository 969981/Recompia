# Compiles the headset's two-eye shaders (extras/stereo.cpp) into src/gfx/extras/stereo_shaders.inc, with gen_framegen_shaders.py's compiler
# and validator calls. Run: python -I scripts/gen_stereo_shaders.py
import importlib.util, os, tempfile
here = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location("fg", os.path.join(here, "gen_framegen_shaders.py"))
fg = importlib.util.module_from_spec(spec)
spec.loader.exec_module(fg)
out_path = os.path.join(os.path.dirname(here), "src", "gfx", "extras", "stereo_shaders.inc")

# The scene's depth as nearness (1000 / view distance), and the nearness the screen plane lies at: the middle of the picture, followed slowly.
DEPTH = r"""#version 450
layout(local_size_x = 8, local_size_y = 8) in;
layout(set = 0, binding = 0) uniform sampler2D depth;
layout(set = 0, binding = 1, r16f) uniform writeonly image2D near_img;
layout(set = 0, binding = 2) buffer Focus { float focus; float unused[147]; uint near_count[]; };   // near_count from kNearestAt on, kPer of them a picture
const int kBins = 32, kPer = kBins + 1;   // how many blocks are how near, then who_seen()
layout(push_constant) uniform P { vec2 zmap; vec2 ab; ivec2 size; int wide; int slot; int undot; } pc;   // DepthPush's first part
// Things the game fades near the camera are drawn as a pattern that repeats every 4 x 4 texels: near depth in single texels, which would tear what is behind them
// apart. In a field of 8 x 8 such a thing loses its depth (or gets it everywhere, when over half of it is there): each texel names the one it takes its depth
// from. The colours keep the game's dots.
shared float field[64];
shared uint top, low;    // its greatest and least nearness, as bits
shared uint front[2];    // its near texels, a bit each
shared int verdict;      // 0: no such pattern, 1: the near texels take their depth from the others, 2: the others from them
bool stray(uint line) { line = (line ^ (line >> 1)) & 0x7Fu; return bitCount(line) > 1; }   // more than one change along 8 texels
bool is_front(int i) { return (front[i >> 5] >> (i & 31) & 1u) != 0u; }
int judge() {   // by one invocation for the field
    if (front[0] == 0u && front[1] == 0u) return 0;
    uint row[8], part[4];
    int rows = 0, cols = 0, best = -1;
    for (int y = 0; y < 8; ++y) row[y] = front[y >> 2] >> ((y & 3) * 8) & 255u, rows += stray(row[y]) ? 1 : 0;
    if (rows == 0) return 0;
    for (int x = 0; x < 8; ++x) {
        uint col = 0u;
        for (int y = 0; y < 8; ++y) col |= (row[y] >> x & 1u) << y;
        cols += stray(col) ? 1 : 0;
    }
    if (cols == 0) return 0;
    for (int i = 0; i < 4; ++i) {
        part[i] = 0u;
        for (int y = 0; y < 4; ++y) part[i] |= (row[(i >> 1) * 4 + y] >> ((i & 1) * 4) & 15u) << (y * 4);
    }
    for (int i = 0; i < 4; ++i) for (int k = i + 1; k < 4; ++k) {
        int n = bitCount(part[i]);
        if (n > 0 && n < 16 && bitCount(part[i] ^ part[k]) <= 1) best = max(best, n);
    }
    return best < 0 ? 0 : best <= 8 ? 1 : 2;
}
int donor() {   // the place in the field this texel is filled from, -1: it stays
    if (verdict == 0 || is_front(int(gl_LocalInvocationIndex)) != (verdict == 1)) return -1;
    ivec2 me = ivec2(gl_LocalInvocationID.xy);
    int from = -1, least = 1000;
    for (int i = 0; i < 64; ++i) if (is_front(i) != (verdict == 1)) {
        ivec2 d = ivec2(i & 7, i >> 3) - me;
        int l = d.x * d.x + d.y * d.y;
        if (l < least) least = l, from = i;
    }
    return from;
}
float from_depth(float d) { return max(0.0, 1000.0 * (d * pc.zmap.x + pc.zmap.y - pc.ab.x) / pc.ab.y); }
float nearness(ivec2 t) { return from_depth(texelFetch(depth, t, 0).r); }
float nearest_of_9(ivec2 t) {   // from_depth() only rises or only falls: the greatest nearness is at the greatest or at the least depth
    vec2 one = 1.0 / vec2(textureSize(depth, 0));
    vec4 lo = vec4(1e9), hi = vec4(-1e9);
    for (int i = 0; i < 4; ++i) {
        vec4 g = textureGather(depth, vec2(clamp(t + ivec2(i & 1, i >> 1), ivec2(1), pc.size - 1)) * one);
        lo = min(lo, g), hi = max(hi, g);
    }
    return pc.zmap.x * pc.ab.y > 0.0 ? from_depth(max(max(hi.x, hi.y), max(hi.z, hi.w))) : from_depth(min(min(lo.x, lo.y), min(lo.z, lo.w)));
}
void main() {
    ivec2 t = ivec2(gl_GlobalInvocationID.xy);
    int from = -1;
    bool dotted = false;   // what stays beside dots that are gone must not take their nearness below
    if (pc.undot != 0) {
        int me = int(gl_LocalInvocationIndex);
        float near = nearness(min(t, pc.size - 1));
        field[me] = near;
        if (me == 0) top = 0u, low = 0x7F800000u, front[0] = front[1] = 0u;
        barrier();
        atomicMax(top, floatBitsToUint(near)), atomicMin(low, floatBitsToUint(near));   // none is below 0, so their bits sort as they do
        barrier();
        float edge = 0.7 * uintBitsToFloat(top);
        if (near > edge && uintBitsToFloat(low) <= edge) atomicOr(front[me >> 5], 1u << (me & 31));   // most fields: one thing, no bits
        barrier();
        if (me == 0) verdict = judge();
        barrier();
        from = donor(), dotted = verdict == 1;
    }
    if (from >= 0) imageStore(near_img, t, vec4(field[from]));
    else if (all(lessThan(t, pc.size))) {
        float n = pc.undot != 0 ? field[gl_LocalInvocationIndex] : nearness(t), m = n;
        if (pc.wide != 0 && !dotted) {   // beside a nearer thing a texel takes its nearness: the picture's own soft edge then moves with the thing
            m = nearest_of_9(t);
            if (m - n > 0.1 * m) n = m;
        }
        imageStore(near_img, t, vec4(n));
    }
    if (gl_GlobalInvocationID.xy == uvec2(0)) {
        for (int i = 0; i < kPer; ++i) near_count[pc.slot * kPer + i] = 0u;
        float sum = 0.0, n = 0.0;
        for (int y = -3; y <= 3; ++y) for (int x = -3; x <= 3; ++x) {
            float w = nearness(ivec2(vec2(pc.size) * (vec2(0.5) + vec2(x, y) * vec2(0.03, 0.05))));
            if (w > 0.01) { sum += w; n += 1.0; }
        }
        if (n > 0.0) focus = focus > 0.0 ? mix(focus, sum / n, 0.05) : sum / n;
    }
}
"""

# Per 8 x 8 block: the least and greatest nearness a pixel of the picture there can meet, 16 texels to the sides and 8 up and down. Where they
# are close, the pass below has nothing to search. And how many blocks are how near, for the eyes' thread
# (Show::still): 32 steps of a quarter of an octave from a nearness of 1/4 up (near_things, stereo_lean.h). Last: on how many of 9 points of the character something is before them.
TILES = r"""#version 450
layout(local_size_x = 8, local_size_y = 8) in;
layout(set = 0, binding = 0) uniform sampler2D near_img;
layout(set = 0, binding = 1, rg16f) uniform writeonly image2D tiles;
layout(set = 0, binding = 2) buffer Focus { float focus; float unused[147]; uint near_count[]; };   // near_count from kNearestAt on, kPer of them a picture
const int kBins = 32, kPer = kBins + 1;   // how many blocks are how near, then who_seen()
layout(push_constant) uniform P { vec2 zmap; vec2 ab; ivec2 size; int wide; int slot; int undot; float before; float pad; int quick; vec4 who; } pc;   // who: the character's head in the picture, half of what is asked around it
// quick: in two steps, 1: each block's own least and greatest, 2: those of the 5 x 3 blocks around it, near_img is step 1's then. 0: at once, the same numbers.
void main() {
    ivec2 t = ivec2(gl_GlobalInvocationID.xy);
    if (t == ivec2(0) && pc.before > 0.0 && pc.quick < 2) {
        uint n = 1u;
        for (int y = -1; y <= 1; ++y) for (int x = -1; x <= 1; ++x) {
            if (textureLod(near_img, pc.who.xy + vec2(x, y) * pc.who.zw, 0.0).r > pc.before) ++n;
        }
        near_count[pc.slot * kPer + kBins] = n;
    }
    if (any(greaterThanEqual(t * 8, pc.size))) return;
    float lo = 1e9, hi = 0.0;
    if (pc.quick == 2) for (int y = -1; y <= 1; ++y) for (int x = -2; x <= 2; ++x) {
        vec2 b = texelFetch(near_img, clamp(t + ivec2(x, y), ivec2(0), textureSize(near_img, 0) - 1), 0).rg;
        lo = min(lo, b.x), hi = max(hi, b.y);
    }
    else for (int y = pc.quick == 1 ? 0 : -8; y < (pc.quick == 1 ? 8 : 16); y += 2) for (int x = pc.quick == 1 ? 0 : -16; x < (pc.quick == 1 ? 8 : 24); x += 2) {
        vec4 g = textureGather(near_img, vec2(t * 8 + ivec2(x, y) + 1) / vec2(pc.size));
        lo = min(lo, min(min(g.x, g.y), min(g.z, g.w)));
        hi = max(hi, max(max(g.x, g.y), max(g.z, g.w)));
    }
    imageStore(tiles, t, vec4(lo, hi, 0.0, 0.0));
    if (pc.quick == 1) return;
    atomicAdd(near_count[pc.slot * kPer + clamp(int(floor(4.0 * log2(max(hi, 1e-6)))) + 8, 0, kBins - 1)], 1u);
}
"""

# The 2D alone, once a picture: its mean colour and least cover along the border, its mean cover there and the share of the picture it covers.
# Then how much of the picture, or of its border if that is more, the 2D made black, and the least cover anywhere (at.y 1: the 2D is in the picture, base is the scene before it).
LOOK = r"""#version 450
layout(local_size_x = 1) in;
layout(set = 0, binding = 0) uniform sampler2D hud;
layout(set = 0, binding = 2) writeonly buffer Out { vec4 v[]; };
layout(set = 0, binding = 3) uniform sampler2D base;
layout(push_constant) uniform P { vec2 zmap; vec2 ab; ivec2 at; } pc;
float top(vec3 c) { return max(c.r, max(c.g, c.b)); }
float black(vec4 c, vec2 at) { return top(c.rgb) < 0.01 && (pc.at.y > 0 ? top(textureLod(base, at, 0.0).rgb) > 0.05 : c.a > 0.95) ? 1.0 : 0.0; }
void main() {
    vec4 sum = vec4(0.0);
    float least = 1.0, over = 0.0, edge = 0.0, all = 0.0, veil = 1.0;
    for (int i = 0; i < 96; ++i) {
        float t = (float(i >> 2) + 0.5) / 24.0, e = (i & 1) == 0 ? 0.01 : 0.99;
        vec2 at = (i & 2) == 0 ? vec2(t, e) : vec2(e, t);
        vec4 c = textureLod(hud, at, 0.0);
        sum += c;
        edge += black(c, at);
        least = min(least, c.a);
    }
    for (int i = 0; i < 144; ++i) {
        vec2 at = (vec2(i & 15, i >> 4) + 0.5) / vec2(16.0, 9.0);
        vec4 c = textureLod(hud, at, 0.0);
        over += step(0.5, c.a);
        veil = min(veil, c.a);
        all += black(c, at);
    }
    v[pc.at.x * 2] = vec4(sum.rgb / 96.0, least);
    v[pc.at.x * 2 + 1] = vec4(sum.a / 96.0, over / 144.0, max(edge / 96.0, all / 144.0), min(veil, least));
}
"""

# Which cells of the 2D's own layer show something, and between which of their places: for the eyes' thread, which hands the headset only that (extras/hud_tight.h).
PARTS = r"""#version 450
layout(local_size_x = 64) in;
layout(set = 0, binding = 0) uniform sampler2D hud;
layout(set = 0, binding = 2) writeonly buffer Out { uint cell[]; };
layout(push_constant) uniform P { vec2 zmap; vec2 ab; ivec2 at; } pc;   // at.x: the first cell of this picture's in the buffer
const int kSteps = 10;
void main() {
    ivec2 lo = ivec2(kSteps), hi = ivec2(-1), id = ivec2(gl_GlobalInvocationID.xy);
    for (int y = 0; y < kSteps; ++y)
        for (int x = 0; x < kSteps; ++x) {
            ivec2 at = id * kSteps + ivec2(x, y);   // each a third of a place aside by the other's number, so that no thin line lies between them
            vec4 c = textureLod(hud, (vec2(at) + 0.5 + (vec2(at.yx % 3) - 1.0) / 3.0) / (vec2(64.0, 36.0) * float(kSteps)), 0.0);
            if (max(c.a, max(c.r, max(c.g, c.b))) > 0.006) lo = min(lo, ivec2(x, y)), hi = max(hi, ivec2(x, y));
        }
    cell[pc.at.x + id.y * 64 + id.x] = hi.x < 0 ? 0u : uint(1 | lo.x << 4 | hi.x << 8 | lo.y << 12 | hi.y << 16);
}
"""

RIM = r"""#version 450
layout(local_size_x = 6, local_size_y = 6) in;
layout(set = 0, binding = 0) uniform sampler2D scene;
layout(set = 0, binding = 2) buffer Focus { float focus; vec4 rim[36]; };
void main() {
    uvec2 t = gl_GlobalInvocationID.xy;
    vec3 sum = vec3(0.0);
    for (int j = 0; j < 9; ++j) sum += textureLod(scene, clamp((vec2(t) + 0.5 + 0.33 * (vec2(j % 3, j / 3) - 1.0)) / 6.0, 0.01, 0.99), 0.0).rgb;
    rim[t.y * 6u + t.x] = vec4(sum / 9.0, 1.0);
}
"""

VERT = r"""#version 450
layout(location = 0) out vec2 uv;
void main() { uv = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2); gl_Position = vec4(uv * 2.0 - 1.0, 0.0, 1.0); }
"""

# One eye (drawn twice, the viewport picks the half). What stands at nearness w is found in the picture at b + e * w; per pixel w is walked from
# near to far until it meets the surface that lands there. On the screen: w in units of the screen plane's nearness, e = the eye beside the middle
# in screen sizes, b = the pixel - e. Inside the world: w = 1 / metres, b where the pixel's ray points in the picture, e from the eye's place.
# The Table view (inside 4) shows only what is in the model's box and is transparent around it: colours come out times alpha.
EYES = r"""#version 450
// What a pipeline is for alone, 99: pc says it. The driver keeps what only a push constant switches off, and every pixel pays for its registers.
layout(constant_id = 0) const int HUD = 99;
layout(constant_id = 1) const int INSIDE = 99;
layout(constant_id = 2) const int ON = 99;
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 o;
layout(set = 0, binding = 0) uniform sampler2D full;      // the finished picture, or the 2D alone (hud 3)
layout(set = 0, binding = 1) uniform sampler2D scene;     // before the HUD
layout(set = 0, binding = 2) uniform sampler2D near_img;
layout(set = 0, binding = 3) uniform sampler2D tiles;     // least and greatest nearness around
layout(set = 0, binding = 4) uniform sampler2D base;      // what the HUD was drawn over: scene
layout(set = 0, binding = 5) uniform sampler2D sharp;     // scene enlarged to square pixels (UP), or scene
layout(set = 0, binding = 6) readonly buffer Focus { float focus; vec4 rim[36]; };   // rim: RIM
layout(set = 0, binding = 7) readonly buffer Sides { uvec4 solid[800]; };   // inside 4: vr::TableSides
layout(push_constant) uniform P {
    vec2 eye;                 // screen: the eye (beside the place the picture was drawn from)
    vec2 jitter;              // the depth beside the picture
    float hud, on, inside, width;   // hud: 0 none, 1 what differs from scene, 3 a layer with its cover in alpha, -1 shown by the headset over this, -2 this is that layer (on: opaque), -3 the same from what differs; inside: 2 = with the soft edges (DEPTH wide); width: of the picture shown, in the pixels of the eye
    vec4 fov;                 // inside: the eye's reach left, right, down, up
    vec4 cam[3];              // the picture's camera: its right, up, forward along the eye's axes; w: the eye's place along them, metres
    vec4 panel[3];            // the same for the panel the HUD is on
    vec2 reach; float unit, fade;   // half the picture's reach; the nearness of one metre, on the big screen 1: a narrow one costs no more; 1 = all light
    vec4 cut[3];              // else 1: xy, with z 1 the light goes out everywhere and comes back from this place on (tangents of the eye). inside 4: the model's box along the eye's axes, w: the eye in it: x, z from -1 to 1, y in blocks from its foot
    vec4 around;              // inside: what the 2D is past its panel's border (a fade, a menu's backdrop), and how much it covers
    float cols;               // below 0: near things keep their shape
    float open;               // inside: the tangent from the eye's middle where the vignette begins; 4: how much of a ghost the model still is
    float dim;                // inside: the world's light behind a menu, 1 = all
    float dark_rim;           // 1 = past the picture's border the light goes out
} pc;
#define hud_is (HUD == 99 ? pc.hud : float(HUD))
#define inside_is (INSIDE == 99 ? pc.inside : float(INSIDE))
#define on_is (ON == 99 ? pc.on : float(ON))
float scale;   // of the nearness image
// The least and greatest nearness of what can land on this pixel. A block knows its things up to 16 texels to the sides (TILES), and a near thing comes from
// farther: so the blocks along its way too, each asked only for what lands from there. When even they do not reach: the whole range.
// The least along the way too, and a block knows only 8 texels up and down.
#define near_reach (pc.cols < -0.5)
// On the big screen the blocks along the way too where one alone does not reach (a narrow screen, a fine picture), not the whole range.
#define narrow_screen (inside_is < 0.5 && pc.unit > 0.5)
vec2 blocks(vec2 b, vec2 e, float mid, float R, float px) {
    float saw = 16.0 * pc.width / float(textureSize(near_img, 0).x) / px;   // in nearness
    bool narrow = narrow_screen;
    if (narrow) saw = min(saw, 8.0 / max(abs(e.y) * float(textureSize(near_img, 0).y), 1e-3)), narrow = mid > saw;
    if (narrow) mid = min(mid, saw);   // the thing is very near
    vec2 lh = min(textureLod(tiles, b + e * mid + pc.jitter, 0.0).rg * scale, vec2(R));
    if (near_reach) saw = min(saw, 8.0 / max(abs(e.y) * float(textureSize(near_img, 0).y), 1e-3));
    if (mid > saw || R > mid + (narrow ? 24.0 : 7.0) * saw) return vec2(0.0, R);
    for (float r = mid + 2.0 * saw; r - saw < R; r += 2.0 * saw) {
        vec2 t = min(textureLod(tiles, b + e * r + pc.jitter, 0.0).rg * scale, vec2(R));
        if (t.y > r - saw) {
            lh.y = max(lh.y, t.y);
            if (near_reach || narrow) lh.x = min(lh.x, max(t.x, r - saw));
        }
    }
    return lh;
}
// The nearness at p. Across an edge it is one side's or the other's, never a mix, and the line between them runs smoothly between the texels
// (the depth has fewer than the picture), a little outside the near thing, so its soft edge in the picture moves with it.
float near_at(vec2 p) {
    p += pc.jitter;
    vec4 g = textureGather(near_img, p);
    vec2 f = fract(p * vec2(textureSize(near_img, 0)) - 0.5);
    float lo = min(min(g.x, g.y), min(g.z, g.w)), hi = max(max(g.x, g.y), max(g.z, g.w));
    float b = mix(mix(g.w, g.z, f.x), mix(g.x, g.y, f.x), f.y);
    return (hi - lo < 0.1 * hi ? b : b > mix(lo, hi, inside_is > 1.5 && inside_is < 2.5 ? 0.5 : 0.12) ? hi : lo) * scale;
}
vec4 hud_at(vec2 h) {   // the HUD's colour and how much of it is there
    vec3 f = textureLod(full, h, 0.0).rgb, df = abs(f - textureLod(base, h, 0.0).rgb);
    return vec4(f, smoothstep(0.008, 0.04, max(df.r, max(df.g, df.b))));
}
// A spot of a menu that happens to have the world's colour differs in nothing: it is the menu's if the menu lies on all four sides of it, close by.
bool enclosed(vec2 h) {
    for (int k = 0; k < 4; ++k) {
        vec2 s = (k < 2 ? vec2(1.0, 0.0) : vec2(0.0, 1.0)) * ((k & 1) == 0 ? 0.03 : -0.03);
        int i = 1;
        while (i <= 12 && hud_at(h + s * float(i)).a < 0.5) ++i;
        if (i > 12) return false;
    }
    return true;
}
// t over c. The game blends light, not the stored values; a square is close enough to the curve between them, and exact where t covers all or nothing.
vec3 over(vec3 c, vec4 t) { return sqrt(t.rgb * t.rgb + (1.0 - t.a) * c * c); }
vec4 along;   // inside 4: metres ahead of the eye where its ray enters and leaves the box; metres ahead = (1 / w - z) / w of these
bool beyond(float w) { return (1.0 / max(w, 1e-4) - along.z) / along.w > along.y; }   // what stands at nearness w is behind the box
// The model's cut side at `at`: what of the pixel is solid there, and its colour. px: the pixel in blocks, along the side and up.
vec4 side_at(vec3 at, float blocks, vec2 px) {
    bool x = abs(at.x) > abs(at.z);
    vec2 q = vec2(((x ? at.z : at.x) * 0.5 + 0.5) * blocks, at.y);
    int row = ((x ? 0 : 2) + ((x ? at.x : at.z) > 0.0 ? 1 : 0)) * 200;
    float cover = 0.0;
    for (int k = 0; k < 4; ++k) {
        ivec2 c = ivec2(floor(q + (vec2(k & 1, k >> 1) - 0.5) * 0.5 * px));
        c.x = clamp(c.x, 0, int(blocks) - 1);
        if (c.y >= 0 && c.y < 128) cover += 0.25 * float((solid[row + c.x][c.y >> 5] >> (c.y & 31)) & 1u);
    }
    if (cover <= 0.0) return vec4(0.0);
    ivec2 c = ivec2(clamp(int(q.x), 0, int(blocks) - 1), clamp(int(q.y), 0, 123));
    float deep = 1.0 - fract(q.y);   // blocks under the open air, up to four
    for (int k = 1; k < 4 && ((solid[row + c.x][(c.y + k) >> 5] >> ((c.y + k) & 31)) & 1u) != 0u; ++k) deep += 1.0;
    // like a slice of cake: a light layer that follows the ground, soft bands under it, level all along the side
    float soft_ = max(px.y, 0.04), wave = q.y + 0.18 * sin(q.x * 0.55 + float(row)) + 0.07 * sin(q.x * 1.7);
    vec3 col = mix(vec3(0.55, 0.40, 0.27), vec3(0.45, 0.32, 0.22), smoothstep(-soft_, soft_, 0.9 - abs(mod(wave, 4.0) - 2.0)));
    col = mix(col, vec3(0.34, 0.25, 0.18), smoothstep(soft_, -soft_, wave - 1.2));
    col = mix(vec3(0.80, 0.68, 0.49), col, smoothstep(-soft_, soft_, deep - 0.45 - 0.08 * sin(q.x * 0.9)));
    return vec4(col * (x ? 0.82 : 1.0), cover);
}
// The plate the model stands on, and its shadow on the player's table (premultiplied): half a block wider, h blocks high.
vec4 plate_at(vec3 box, vec3 to, float blocks, float pixel) {
    const float H = 0.7;
    vec3 half_ = vec3(1.0 + 1.0 / blocks, 0.5 * H, 1.0 + 1.0 / blocks), from = box + vec3(0.0, 0.5 * H, 0.0);
    vec3 s = (-half_ - from) / to, t = (half_ - from) / to, near = min(s, t), far = max(s, t);
    float in_t = max(max(near.x, near.z), near.y), out_t = min(min(far.x, far.z), far.y);
    vec4 c = vec4(0.0);
    if (in_t > 0.0 && out_t > in_t) {
        vec3 col = in_t == near.y ? vec3(0.62, 0.47, 0.32) : in_t == near.x ? vec3(0.34, 0.25, 0.18) : vec3(0.41, 0.30, 0.21);   // the wood of the sides' lowest layer
        vec3 p = from + to * in_t;
        if (in_t == near.y && max(abs(p.x), abs(p.z)) <= 1.0) {   // where the world has no ground, dark stained wood with soft, faint clouds in it: the land is the bright part
            vec2 q = p.xz * blocks * 0.5;
            vec2 w = q + 1.3 * sin(q.yx * 0.31 + vec2(1.0, 4.0));
            float puff = 0.5 + 0.3 * sin(w.x * 0.42) * sin(w.y * 0.47) + 0.2 * sin(w.x * 0.93 + 2.0) * sin(w.y * 0.88);
            col = mix(vec3(0.17, 0.15, 0.14), vec3(0.23, 0.20, 0.18), smoothstep(0.15, 0.8, puff));
        }
        if (in_t != near.y || max(abs(p.x), abs(p.z)) > 1.0) col = mix(col, vec3(0.45, 0.85, 1.0), pc.open);   // to be put down
        float there = in_t == near.y && max(abs(p.x), abs(p.z)) <= 1.0 ? 1.0 - 0.85 * pc.open : 1.0;   // a ghost lets the real table through
        c = vec4(col, 1.0) * there * clamp((out_t - in_t) * max(abs(to.x), abs(to.z)) / max(pixel * in_t, 1e-5), 0.0, 1.0);
    }
    float down = -(box.y + H) / to.y;
    if (box.y > 0.0 && down > 0.0) {
        float d = length(max(abs(box.xz + to.xz * down) - half_.xz, 0.0));
        float dark = 1.0 - smoothstep(0.0, 0.14, d);
        c.a += 0.5 * dark * dark * (1.0 - c.a);
    }
    return c;
}
void main() {
    if (hud_is < -1.5) {   // the 2D's own layer, or a whole picture on it
        vec4 t = hud_is < -2.5 ? hud_at(uv) : textureLod(full, uv, 0.0);
        if (hud_is < -2.5 && on_is > 1.5 && t.a < 1.0 && enclosed(uv)) t.a = 1.0;
        o = hud_is < -2.5 ? vec4(t.rgb * t.a, t.a) : vec4(t.rgb, on_is > 0.5 ? 1.0 : t.a);
        if (pc.around.a > 0.0) {   // without the veil under all of it, which is over the whole view
            float part = clamp((o.a - pc.around.a) / max(1.0 - pc.around.a, 0.01), 0.0, 1.0);
            o = vec4(sqrt(max(o.rgb * o.rgb - (1.0 - part) * pc.around.rgb * pc.around.rgb, 0.0)) * step(0.01, part), part);
        }
        if (pc.dim > 0.0) o.a = min(o.a * pc.dim, 1.0);   // a see-through card made solid
        return;
    }
    bool inside = inside_is > 0.5, table = inside_is > 3.5, soft = inside_is > 1.5 && inside_is < 2.5;
    if (!inside && (on_is < 0.5 || focus <= 0.0)) {
        vec4 t = textureLod(full, uv, 0.0);
        o = vec4((hud_is > 2.5 ? over(textureLod(scene, uv, 0.0).rgb, t) : t.rgb) * pc.fade, 1.0);
        return;
    }
    scale = inside ? 1.0 / pc.unit : 1.0 / focus;
    float R = 2.5, mid = 1.0, light = 1.0, past = 0.0, rim_light = 1.0, a = 1.0;   // nothing comes closer than R; what lies at mid is where the blocks are looked up
    vec2 b = uv - pc.eye, e = pc.eye;
    vec3 ray = vec3(mix(pc.fov.x, pc.fov.y, uv.x), mix(pc.fov.w, pc.fov.z, uv.y), 1.0);
    if (inside) {
        vec3 d = vec3(dot(pc.cam[0].xyz, ray), dot(pc.cam[1].xyz, ray), dot(pc.cam[2].xyz, ray)), at = vec3(pc.cam[0].w, pc.cam[1].w, pc.cam[2].w);
        vec2 size = vec2(0.5, -0.5) / pc.reach;
        d.xy /= max(d.z, 0.05);
        b = 0.5 + d.xy * size;
        e = (at.xy - d.xy * at.z) * size;
        mid = 0.4;
        vec2 out_by = abs(b - 0.5) - 0.5;
        if (d.z <= 0.05) out_by = vec2(1.0);
        past = smoothstep(-0.08, 0.01, max(out_by.x, out_by.y));   // past the picture: only the colours around
        rim_light = 1.0 - pc.dark_rim * smoothstep(0.0, 0.14, length(max(out_by + 0.06, 0.0)));   // round at the corners
        light = mix(1.0 - smoothstep(0.35, 0.8, length(ray.xy)), 1.0, pc.fade);   // a jump darkens what is around, not what the player looks at
        if (!table && pc.cut[1].z > 0.5) light = pc.fade >= 1.0 ? 1.0 : 1.0 - smoothstep(2.6 * pc.fade - 0.3, 2.6 * pc.fade, length(ray.xy - pc.cut[1].xy));   // all of it, and round the character first
        light *= pc.dim * (1.0 - smoothstep(pc.open, pc.open + 0.25, length(ray.xy)));
        if (table) light = pc.fade * pc.dim * (d.z > 0.05 ? 1.0 - smoothstep(0.0, 0.06, max(out_by.x, out_by.y)) : 0.0), past = 0.0;   // past the picture: the room
        along = vec4(0.0, 0.0, at.z, d.z);
    }
    vec3 box = vec3(pc.cut[0].w, pc.cut[1].w, pc.cut[2].w), to = vec3(dot(pc.cut[0].xyz, ray), dot(pc.cut[1].xyz, ray), dot(pc.cut[2].xyz, ray));
    float pixel = 0.0, many = 0.0, down = 1e6;   // the pixel's size in the box, one metre away; a side in blocks; to the foot
    vec4 side = vec4(0.0), plate = vec4(0.0);
    if (table) {
        to = mix(to, vec3(1e-5), lessThan(abs(to), vec3(1e-5)));
        vec2 s = (-1.0 - box.xz) / to.xz, t = (1.0 - box.xz) / to.xz, near = min(s, t), far = max(s, t);
        along.xy = vec2(max(max(near.x, near.y), 0.0), min(far.x, far.y));
        pixel = length(pc.cut[0].xyz) * (pc.fov.y - pc.fov.x) * abs(dFdx(uv.x));
        many = round(2.0 * length(pc.cut[1].xyz) / length(pc.cut[0].xyz));
        if (to.y < 0.0) down = -box.y / to.y;
        plate = plate_at(box, to, many, pixel) * pc.fade;
        if (along.y <= along.x || box.y + to.y * along.x < 0.0) light = 0.0;   // beside the model, or under its foot
        else if (along.x > 0.0) {
            vec3 at = box + to * along.x;
            float px = pixel * along.x * many * 0.5, flat_ = abs(at.x) > abs(at.z) ? abs(to.x) : abs(to.z);
            side = side_at(at, many, px * vec2(length(to.xz) / max(flat_, 0.1 * length(to.xz)), 1.0));
            if (side.a > 0.99) light = 0.0;   // nothing else shows
        }
        a = light / max(pc.dim, 1e-3), mid = 1.1;   // dim: darker, not clearer
        R = min(5.0, 1.5 / max(along.z + along.w * along.x, 0.05));   // what is much nearer than the model is left out anyway
    }
    vec3 c = vec3(0.0);
    if (light > 0.0 && past < 1.0) {
    float px = max(length(e) * pc.width, 1e-3);
    vec2 lh = blocks(b, e, mid, R, px);
    float span = lh.y - lh.x, n = clamp(ceil(px * span * 0.5), 1.0, 14.0), dr = max(span / n, 1e-4);
    float r = lh.y, pw = 0.0, best = lh.x, far = lh.x, hit = -1.0;
    if (px * span < 0.75) hit = lh.y;   // everything around moves alike
    else
    for (float i = 0.0; i <= n; i += 1.0) {
        r = lh.y - i * dr;
        float w = min(near_at(b + e * r), R);
        if (i > 0.0 && w < pw - 0.06 && pw >= r) {   // over a near thing's edge in this step: it may still be what lands here
            float t = near_at(b + e * pw);
            if (abs(t - pw) < 0.05) { hit = min(t, R); break; }
        }
        pw = w;
        if (w >= r - 1e-3) {   // the last step ends on the farthest surface: rounding must not put the ray in front of it
            if (w - r <= 2.0 * dr) {   // far above the ray: it passes behind a nearer thing's edge
                float t = min(near_at(b + e * w), R);   // just above it: a hit only when that surface is what lands here, not the edge beside
                if (abs(t - w) < 0.05) { hit = t; break; }
            }
        } else { far = w; best = r; }   // the last seen before an edge hides the ray: what goes on behind that edge
    }
    // Behind a nearer thing's edge (uncovered), and up to C pixels beside it, where the picture has the edge's own blend: there
    // the colour C pixels from the edge goes on, mirrored.
    bool edges = px * span >= 0.75 && span > 0.06;
    if ((near_reach || narrow_screen) && !edges && hit < 0.0) hit = best;   // nothing met on a nearly even surface: the last place, not one behind the eye
    if (edges) {
        float C = soft ? 1.5 : inside ? 3.0 : 6.0;   // the screen: the edge's blend is wider there, 3 left a thin line of it standing
        float a = best, z = best - dr;
        bool beside = hit < 0.0;
        if (!beside) { a = hit; z = hit - C / px; beside = near_at(b + e * z) > hit + 0.06; far = hit; }
        if (beside) {
            for (int k = 0; k < 3; ++k) { float m = 0.5 * (a + z); if (near_at(b + e * m) > far + 0.06) z = m; else a = m; }
            hit = a + C / px;
            float q = 2.0 * hit - far;
            if (near_at(b + e * q) <= far + 0.06) hit = q;
        }
    }
    if (inside) for (int k = 0; k < 2; ++k) {   // the steps end up to half a pixel off: on a smooth surface go the rest of the way, or it ripples
        float m = textureLod(near_img, b + e * hit + pc.jitter, 0.0).r * scale;
        if (abs(m - hit) < 0.05) hit = m;
    }
    vec2 p = b + e * hit;
    c = textureLod(sharp, p, 0.0).rgb;
    if (table) {
        vec2 out_by = abs(p - 0.5) - 0.5;
        a *= 1.0 - smoothstep(-0.03, 0.0, max(out_by.x, out_by.y));   // where it lands past the picture there are only its border's texels, drawn out into lines: the room
        float t = (1.0 / max(near_at(p), 1e-4) - along.z) / along.w;
        float per = max(abs(to.x), abs(to.z));
        float slack = 1.0 / (many * per);   // half a block: what lies on the borders, and what overhangs them a little, is of the model
        if (t < along.x - slack) a = 0.0;
        else a *= clamp((min(along.y + slack, down) - t) * per / max(pixel * t, 1e-5), 0.0, 1.0);   // the far border and the foot, one pixel soft
    }
    if (edges && soft) {   // the rim of a near thing, a texel wider than it is (DEPTH): into what is behind, by how far the pixel lies inside
        vec2 q = p + pc.jitter, f = fract(q * vec2(textureSize(near_img, 0)) - 0.5);
        vec4 g = textureGather(near_img, q) * scale;
        float lo = min(min(g.x, g.y), min(g.z, g.w)), hi = max(max(g.x, g.y), max(g.z, g.w));
        if (hi - lo > 0.06 && hit > mix(lo, hi, 0.5)) {
            vec4 m = smoothstep(vec4(lo), vec4(hi), g);
            float part = mix(mix(m.w, m.z, f.x), mix(m.x, m.y, f.x), f.y);
            vec2 back = b + e * lo, dir = -vec2(mix(m.z - m.w, m.y - m.x, f.y), mix(m.x - m.w, m.y - m.z, f.x));
            if (near_at(back) > lo + 0.06) back = p + normalize(dir + 1e-5) * 2.5 / vec2(textureSize(near_img, 0));
            c = mix(textureLod(sharp, back, 0.0).rgb, c, smoothstep(0.5, 1.0, part));
        }
    }
    if (table && span > 0.06 && a > 0.0) {   // beside nothing: the picture's own edge has the sky's colour in it for some pixels, so the colour comes from further in
        vec2 one = 1.0 / vec2(textureSize(full, 0)), dir = vec2(0.0);
        for (int k = 0; k < 8; ++k) {
            vec2 q = vec2(cos(float(k) * 0.7854), sin(float(k) * 0.7854));
            if (beyond(near_at(p + q * 3.0 * one))) dir += q;
        }
        if (dot(dir, dir) > 0.01) {
            vec2 in_by = p - normalize(dir) * 3.5 * one;
            if (!beyond(near_at(in_by))) c = textureLod(sharp, in_by, 0.0).rgb;
        }
    }
    vec4 g = edges && !soft ? textureGather(near_img, p + pc.jitter) * scale : vec4(0.0);
    if (edges && !soft && max(max(g.x, g.y), max(g.z, g.w)) - min(min(g.x, g.y), min(g.z, g.w)) > 0.06) {   // the outline's own pixels: part of what is behind, by how much of the pixel the near thing covers
        vec2 one = 1.0 / vec2(textureSize(full, 0)), dir = vec2(0.0);
        float own = near_at(p) - 0.06, cover = 0.0;
        for (int k = 0; k < 4; ++k) {
            vec2 q = vec2((k & 1) * 2 - 1, (k & 2) - 1);
            if (near_at(p + q * 0.6 * one) >= own) cover += 0.25; else dir += q;
        }
        if (cover < 1.0 && dot(dir, dir) > 0.0) {
            dir = normalize(dir) * one;
            if (table && beyond(near_at(p + dir * 3.5))) c = textureLod(sharp, p - dir * 1.5, 0.0).rgb, a *= 0.25 + 0.75 * cover;   // nothing behind it
            else c = mix(textureLod(sharp, p + dir * 3.5, 0.0).rgb, c, 0.25 + 0.75 * cover);
        }
    }
    }
    if (light > 0.0 && past > 0.0 && rim_light > 0.0) {   // no picture there: the colours beside it, from fixed places in the picture, so that nothing is drawn out into lines
        const float N = 6.0;
        vec2 at = clamp(b * N - 0.5, 0.0, N - 1.001), cell = floor(at), f = smoothstep(0.0, 1.0, at - cell);
        vec3 sum = vec3(0.0);
        for (int k = 0; k < 4; ++k) {
            vec2 q = vec2(k & 1, k >> 1), w = mix(1.0 - f, f, q);
            sum += rim[int(cell.y + q.y) * 6 + int(cell.x + q.x)].rgb * w.x * w.y;
        }
        c = mix(c, sum, past);
    }
    c *= table ? a * pc.dim : light * rim_light;
    if (table) {   // the cut side over it, the plate under it
        c = mix(c, side.rgb * pc.fade * pc.dim, side.a), a = mix(a, pc.fade, side.a);
        c *= 1.0 - 0.45 * pc.open, a *= 1.0 - 0.45 * pc.open;
        c += plate.rgb * pc.dim * (1.0 - a), a += plate.a * (1.0 - a);
    }
    if ((inside && any(greaterThan(pc.around, vec4(1e-3)))) || hud_is > 0.5) {   // the HUD: on the screen plane, or on its panel
        vec2 h = uv;
        bool there = true;
        if (inside) {
            vec3 d = vec3(dot(pc.panel[0].xyz, ray), dot(pc.panel[1].xyz, ray), dot(pc.panel[2].xyz, ray)), at = vec3(pc.panel[0].w, pc.panel[1].w, pc.panel[2].w);
            vec2 q = at.xy + d.xy * (at.z / max(d.z, 0.05));   // at.z: from the eye to the panel; both in the panel's half sizes
            h = 0.5 + vec2(0.5, -0.5) * q;
            there = d.z > 0.05 && all(lessThan(abs(q), vec2(1.0)));
        }
        if (!there) c = over(c, pc.around), a += pc.around.a * (1.0 - a);
        else if (hud_is > 0.5) {
            vec4 t = hud_is > 2.5 ? textureLod(full, h, 0.0) : hud_at(h);
            c = hud_is > 2.5 ? over(c, t) : table ? t.rgb * t.a + c * (1.0 - t.a) : mix(c, t.rgb, t.a);
            a += t.a * (1.0 - a);
        }
    }
    o = vec4(inside ? c : c * pc.fade, table ? a : 1.0);
}
"""

# The same picture in cells of 24 x 24 pixels: one draw takes the cells where every block around moves alike (the short shader), one the others.
# pick: 1 = the cells to search; + 2: only those within 42 degrees of the middle, + 4: only those past it (shaded coarsely).
# The game's picture for the views inside the world, from its render size straight to an image of square pixels there (SGSR 1).
# A masked part of the 2D over the rest of it (cut_out_over): its colours are times the mask already, below 0 where nothing was drawn.
CUT = r"""#version 450
layout(location = 0) out vec4 o;
layout(set = 0, binding = 0) uniform sampler2D part;
void main() {
    o = texelFetch(part, ivec2(gl_FragCoord.xy), 0);
    if (o.r < 0.0) discard;
}
"""

UP = r"""#version 450
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 o;
layout(set = 0, binding = 0) uniform sampler2D src;
layout(push_constant) uniform P { vec2 part; float linear; } pc;   // the picture's part of src; linear: src is read as linear light
SGSR_HERE
void main() {
    vec2 z = vec2(textureSize(src, 0));
    vp_info[0] = vec4(1.0 / z, z);
    vec3 c = sgsr_pixel(vec4(min(uv * pc.part, pc.part - 0.5 / z), 0.0, 0.0)).rgb;
    if (pc.linear > 0.5) c = mix(12.92 * c, 1.055 * pow(max(c, 1e-5), vec3(1.0 / 2.4)) - 0.055, step(0.0031308, c));
    o = vec4(c, 1.0);
}
"""
sspec = importlib.util.spec_from_file_location("sg", os.path.join(here, "gen_sgsr_shaders.py"))
sg = importlib.util.module_from_spec(sspec)
sspec.loader.exec_module(sg)
_t = sg.sgsr_glsl()
_t = _t[_t.index("vec4 vp_info[1];"):_t.index("void main()")]
UP = UP.replace("SGSR_HERE", _t.replace("sampler2D(u_in, u_smp)", "src").replace("vp_info[0] = pc.vp;", "").replace("pc.clip.z > 0.5", "false"))


# Before UP, which makes stairs only sharper: a step is taken out where it is an outline (a jump or a fold in the nearness, two texels to each
# side: soft outlines have moved it by one) or goes on for more than four texels on one surface, as a trim, a window frame or a tile's border does. Lettering
# and small patterns have shorter ones and stay as they are. The pixel is read as far into its neighbour as the way to the ends of the step says (the edge
# search of FXAA 3.11, public domain, without its blur).
EDGE = r"""#version 450
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 o;
layout(set = 0, binding = 0) uniform sampler2D src;
layout(set = 0, binding = 2) uniform sampler2D near_img;
layout(push_constant) uniform P { vec2 part; float linear; } pc;   // as in UP
vec2 one, most;
vec3 at(vec2 p) { return textureLod(src, min(p, most), 0.0).rgb; }
float tone(float g) { return pc.linear > 0.5 ? sqrt(g) : g; }   // green stands for the light, as in FXAA
float g_at(vec2 p) { return tone(textureLod(src, min(p, most), 0.0).g); }
vec4 g_four(vec2 p) { vec4 g = textureGather(src, min(p, most), 1); return pc.linear > 0.5 ? sqrt(g) : g; }
bool outline() {
    vec2 z = 1.0 / vec2(textureSize(near_img, 0));
    float n = textureLod(near_img, uv, 0.0).r, d = 0.0;
    for (float k = 1.0; k < 2.5; k += 1.0) {
        vec4 a = vec4(textureLod(near_img, uv + vec2(k * z.x, 0.0), 0.0).r, textureLod(near_img, uv - vec2(k * z.x, 0.0), 0.0).r,
                      textureLod(near_img, uv + vec2(0.0, k * z.y), 0.0).r, textureLod(near_img, uv - vec2(0.0, k * z.y), 0.0).r);
        d = max(d, max(abs(a.x + a.y - 2.0 * n), abs(a.z + a.w - 2.0 * n)) / k);
    }
    return d > 0.02 * n + 0.001;
}
vec3 smoothed(vec2 p) {
    vec4 ul = g_four(p - 0.5 * one), dr = g_four(p + 0.5 * one);   // x: down left, y: down right, z: up right, w: up left
    float w = ul.x, m = ul.y, n = ul.z, nw = ul.w, s = dr.x, se = dr.y, e = dr.z, ne = g_at(p + vec2(one.x, -one.y)), sw = g_at(p + vec2(-one.x, one.y));
    float hi = max(m, max(max(n, s), max(e, w))), lo = min(m, min(min(n, s), min(e, w))), top = max(hi, max(max(nw, ne), max(sw, se))), low = min(lo, min(min(nw, ne), min(sw, se)));
    vec3 c = at(p);
    if (top - low < max(0.04, top * 0.1)) return c;
    if (hi - lo < max(0.04, hi * 0.1)) return c;
    bool flat_edge = abs(nw + sw - 2.0 * w) + 2.0 * abs(n + s - 2.0 * m) + abs(ne + se - 2.0 * e) >= abs(sw + se - 2.0 * s) + 2.0 * abs(w + e - 2.0 * m) + abs(nw + ne - 2.0 * n);
    float a = flat_edge ? n : w, b = flat_edge ? s : e, ga = abs(a - m), gb = abs(b - m), side = ga >= gb ? -1.0 : 1.0;
    vec2 over = flat_edge ? vec2(0.0, one.y) : vec2(one.x, 0.0), along = flat_edge ? vec2(one.x, 0.0) : vec2(0.0, one.y);
    float mean = 0.5 * ((ga >= gb ? a : b) + m), stop = 0.25 * max(ga, gb), l0 = 0.0, l1 = 0.0, d0 = 0.0, d1 = 0.0;
    vec2 q = p + 0.5 * side * over;
    const float kStep[6] = float[](1.0, 1.0, 1.5, 2.0, 4.0, 8.0);
    bool end0 = false, end1 = false;
    for (int i = 0; i < 6 && !(end0 && end1); ++i) {
        if (!end0) d0 += kStep[i], l0 = g_at(q - d0 * along) - mean, end0 = abs(l0) >= stop;
        if (!end1) d1 += kStep[i], l1 = g_at(q + d1 * along) - mean, end1 = abs(l1) >= stop;
    }
    if (d0 + d1 < 4.5 && !outline()) return c;   // short steps on one surface: a pattern, or lettering
    bool own = m < mean, good = d0 < d1 ? (l0 < 0.0) != own : (l1 < 0.0) != own;   // the nearer end turns away from this pixel's side
    return good ? at(p + side * (0.5 - min(d0, d1) / (d0 + d1)) * over) : c;
}
void main() {
    one = 1.0 / vec2(textureSize(src, 0));
    most = pc.part - 0.5 * one;
    vec3 c = smoothed(min(uv * pc.part, most));
    if (pc.linear > 0.5) c = mix(12.92 * c, 1.055 * pow(max(c, 1e-5), vec3(1.0 / 2.4)) - 0.055, step(0.0031308, c));
    o = vec4(c, 1.0);
}
"""

lines = ["// Generated by scripts/gen_stereo_shaders.py: do not edit."]
with tempfile.TemporaryDirectory() as tmp:
    for sym, name, src in (("kStereoDepthComp", "d.comp", DEPTH), ("kStereoTilesComp", "t.comp", TILES), ("kStereoLookComp", "l.comp", LOOK), ("kStereoPartsComp", "p.comp", PARTS), ("kStereoRimComp", "r.comp", RIM), ("kStereoVert", "v.vert", VERT), ("kStereoEyesFrag", "e.frag", EYES), ("kStereoUpFrag", "u.frag", UP), ("kStereoEdgeFrag", "edge.frag", EDGE), ("kStereoCutFrag", "cut.frag", CUT)):
        w = fg.compile_one(fg.tool("GLSLC", "glslc"), fg.tool("SPIRV_VAL", "spirv-val"), tmp, name, src)
        lines.append("static const uint32_t %s[] = {" % sym)
        lines += ["    " + ", ".join("0x%08x" % x for x in w[i:i + 8]) + "," for i in range(0, len(w), 8)]
        lines.append("};")
with open(out_path, "w", newline="\n") as f:
    f.write("\n".join(lines) + "\n")
print("wrote", out_path)
