# Compiles the shaders of extras/aim_draw.cpp (outlines and previews of building with the controllers) into src/gfx/extras/aim_shaders.inc, with
# gen_framegen_shaders.py's compiler and validator calls. Run: python -I scripts/gen_aim_shaders.py
import importlib.util, os, tempfile
here = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location("fg", os.path.join(here, "gen_framegen_shaders.py"))
fg = importlib.util.module_from_spec(spec)
spec.loader.exec_module(fg)
out_path = os.path.join(os.path.dirname(here), "src", "gfx", "extras", "aim_shaders.inc")

PUSH = r"""#version 450
layout(push_constant) uniform P {
    vec4 cam[3];              // the eye's axes -> the picture's camera; w: the eye's place in it
    vec4 panel[3];            // the same for the panel the HUD is on
    vec4 box[4];              // a corner and three edges, along the eye's axes (right, up, forward); [0].w: nothing is drawn nearer; [1].w: the HUD makes way for it
    vec4 ink;                 // colour, opacity
    vec4 px;                  // picture across = (x * px.x + z * px.y + px.z) / z; w: half a line's width in pixels
    vec4 py;                  // the same down; w: 0 line, 1 dashed, 2 faces, 3 hatched faces, 4 solid faces seen through everything, 5 on one face, the same: an arrow along its first side
    vec2 size, reach;         // the eye's pixels; half the picture's reach
    vec2 jitter;              // the depth beside the picture
    float scale, flags;       // nearness image -> 1 / distance; 1: the HUD is in the eye's picture, 2: also inside the world; + 2: `full` is the HUD alone, its cover in alpha
} pc;
"""

# No vertex data. A line is a rectangle along one of the 12 edges, of the same width in pixels everywhere; a face is one of the six, thrown away
# when it looks away from the eye.
VERT = PUSH + r"""
layout(location = 0) out vec3 pic;                     // the place, along the picture's camera
layout(location = 1) out vec3 eye;                     // in the eye's picture, times z; z
layout(location = 2) noperspective out vec2 local;     // line: pixels along and across it
layout(location = 3) flat out vec2 len;                // line: its pixels; how strong it is, less on the box's far side
layout(location = 4) out vec2 along;                   // 0..1 along an edge or a face's two sides
vec3 edge(int a) { return a == 0 ? pc.box[1].xyz : a == 1 ? pc.box[2].xyz : pc.box[3].xyz; }
vec3 corner(int i) { return pc.box[0].xyz + float(i & 1) * pc.box[1].xyz + float(i >> 1 & 1) * pc.box[2].xyz + float(i >> 2 & 1) * pc.box[3].xyz; }
vec3 to_eye(vec3 p) { return vec3(p.x * pc.px.x + p.z * pc.px.y + pc.px.z, p.y * pc.py.x + p.z * pc.py.y + pc.py.z, p.z); }
vec3 to_pic(vec3 p) { return vec3(dot(pc.cam[0].xyz, p) + pc.cam[0].w, dot(pc.cam[1].xyz, p) + pc.cam[1].w, dot(pc.cam[2].xyz, p) + pc.cam[2].w); }
const vec2 quad[6] = vec2[](vec2(0, 0), vec2(1, 0), vec2(0, 1), vec2(0, 1), vec2(1, 0), vec2(1, 1));
void main() {
    vec2 q = quad[gl_VertexIndex % 6];
    int n = gl_VertexIndex / 6;
    pic = eye = vec3(0.0); local = along = vec2(0.0); len = vec2(1.0);
    gl_Position = vec4(0.0, 0.0, 0.0, 1.0);
    if (pc.py.w < 1.5) {
        int a = n >> 2, from = (n & 1) << (a + 1) % 3 | (n >> 1 & 1) << (a + 2) % 3;
        vec3 A = corner(from), E = edge(a);
        float near = pc.box[0].w, zb = A.z + E.z, t0 = 0.0, t1 = 1.0;
        if (max(A.z, zb) <= near) return;
        if (A.z < near) t0 = (near - A.z) / E.z;
        if (zb < near) t1 = (near - A.z) / E.z;
        float t = mix(t0, t1, q.x);
        vec3 h0 = to_eye(A + E * t0), h1 = to_eye(A + E * t1), p = A + E * t;
        vec2 s0 = h0.xy / h0.z * pc.size, s1 = h1.xy / h1.z * pc.size, d = s1 - s0;
        float l = length(d), ext = pc.px.w + 4.5, side = ext * (q.y * 2.0 - 1.0);
        d = l > 1e-3 ? d / l : vec2(1.0, 0.0);
        vec2 at = (mix(s0, s1, q.x) + d * ext * (q.x * 2.0 - 1.0) + vec2(-d.y, d.x) * side) / pc.size;
        eye = vec3(at * p.z, p.z);
        pic = to_pic(p);
        local = vec2(mix(-ext, l + ext, q.x), side);
        bool front = false;   // one of the two faces it lies between looks at the eye
        for (int i = 1; i < 3; ++i) {
            int c = (a + i) % 3;
            vec3 N = edge(c);
            float far = float(from >> c & 1);
            front = front || dot(N * (far * 2.0 - 1.0), pc.box[0].xyz + far * N) < 0.0;
        }
        len = vec2(l, front ? 1.0 : 0.3);
        along.x = t;
    } else {
        int a = n >> 1;
        float far = float(n & 1);
        vec3 O = pc.box[0].xyz + far * edge(a);
        if (dot(edge(a) * (far * 2.0 - 1.0), O) >= 0.0) return;
        vec3 p = O + q.x * edge((a + 1) % 3) + q.y * edge((a + 2) % 3);
        eye = to_eye(p);
        pic = to_pic(p);
        along = q;
    }
    gl_Position = vec4(eye.xy * 2.0 - eye.z, 0.0, eye.z);
}
"""

HUD = r"""float hud() {   // how much of the HUD is here (gen_stereo_shaders.py has the same places and test): it stays in front
    vec2 h = eye.xy / eye.z;
    if (mod(pc.flags, 2.0) < 0.5) {
        vec3 ray = vec3((h.x - pc.px.y) / pc.px.x, (h.y - pc.py.y) / pc.py.x, 1.0);
        vec3 d = vec3(dot(pc.panel[0].xyz, ray), dot(pc.panel[1].xyz, ray), dot(pc.panel[2].xyz, ray));
        vec2 q = vec2(pc.panel[0].w, pc.panel[1].w) + d.xy * (pc.panel[2].w / max(d.z, 0.05));
        if (d.z <= 0.05 || any(greaterThan(abs(q), vec2(1.0)))) return 0.0;
        h = 0.5 + vec2(0.5, -0.5) * q;
    }
    if (pc.flags > 2.5) return textureLod(full, h, 0.0).a;
    vec3 df = abs(textureLod(full, h, 0.0).rgb - textureLod(scene, h, 0.0).rgb);
    return smoothstep(0.008, 0.04, max(df.r, max(df.g, df.b)));
}
"""

FRAG = PUSH + r"""
layout(location = 0) in vec3 pic;
layout(location = 1) in vec3 eye;
layout(location = 2) noperspective in vec2 local;
layout(location = 3) flat in vec2 len;
layout(location = 4) in vec2 along;
layout(location = 0) out vec4 o;                           // premultiplied
layout(set = 0, binding = 0) uniform sampler2D full;       // the finished picture
layout(set = 0, binding = 1) uniform sampler2D scene;      // before the HUD
layout(set = 0, binding = 2) uniform sampler2D near_img;
""" + HUD + r"""float seg(vec2 p, vec2 a, vec2 b) { vec2 d = b - a; return length(p - a - clamp(dot(p - a, d) / max(dot(d, d), 1e-9), 0.0, 1.0) * d); }
void main() {
    int kind = int(pc.py.w + 0.5);
    if (kind < 2) {
        float d = length(vec2(local.x - clamp(local.x, 0.0, len.x), local.y)), w = pc.px.w;
        float core = 1.0 - smoothstep(w - 0.6, w + 0.6, d);
        float rim = 0.75 * (1.0 - smoothstep(w + 0.6, w + 3.8, d)) * smoothstep(-0.5, 3.0, min(local.x, len.x - local.x));   // a soft dark rim, seen on light ground too; not over the next line at a corner
        if (kind == 1) {   // four dashes to an edge, whole at its corners
            float s = along.x * 4.0, f = max(fwidth(s), 1e-4), on = smoothstep(0.24 - f, 0.24 + f, abs(fract(s) - 0.5));
            core *= on; rim *= on;
        }
        o = vec4(pc.ink.rgb * core, max(core, rim));
    } else if (kind == 5) {   // round strokes, a light edge about them and a soft ink rim: on any ground
        vec2 v = along * 2.0 - 1.0;
        v.y = abs(v.y);
        float aa = max(length(fwidth(along)) * 1.4, 1e-4);
        float d = min(seg(v, vec2(0.02, 0.56), vec2(0.58, 0.0)), seg(v, vec2(-0.62, 0.0), vec2(0.5, 0.0)));
        float ink = 1.0 - smoothstep(0.15 - aa, 0.15 + aa, d), edge = 1.0 - smoothstep(0.24 - aa, 0.24 + aa, d), c = max(edge, 0.55 * (1.0 - smoothstep(0.2, 0.36, d)));
        o = vec4(mix(vec3(0.106, 0.129, 0.251) * (c - edge) + vec3(1.0, 0.965, 0.89) * edge, pc.ink.rgb, ink), c);
    } else {
        vec2 e = min(along, 1.0 - along);
        float a = 0.65 + 0.35 * (1.0 - smoothstep(0.0, 0.16, min(e.x, e.y)));   // fuller towards its borders
        if (kind == 3) {
            float s = (along.x + along.y) * 3.0, f = max(fwidth(s) * 2.0, 1e-4);
            a = mix(0.35, 1.45, smoothstep(0.5 - f, 0.5 + f, abs(fract(s) - 0.5) * 2.0));
        }
        o = vec4(pc.ink.rgb, 1.0) * a;
        if (kind == 4) o = vec4(mix(pc.ink.rgb, vec3(1.0), 1.0 - smoothstep(0.08, 0.12, min(e.x, e.y))), 1.0);   // white edges, on any ground
    }
    float hidden = 0.0;   // behind something in the scene: still there, but faint
    vec2 p = 0.5 + vec2(0.5, -0.5) * pic.xy / (max(pic.z, 1e-3) * pc.reach);
    if (kind < 4 && pic.z > 0.0 && all(lessThan(abs(p - 0.5), vec2(0.5))))
        hidden = dot(smoothstep(vec4(1.025), vec4(1.05), textureGather(near_img, p + pc.jitter) * pc.scale * pic.z), vec4(0.25));
    o *= pc.ink.a * len.y * mix(1.0, 0.28, hidden);
    if (pc.flags > 0.5) o *= 1.0 - hud() * (1.0 - pc.box[1].w);
}
"""

lines = ["// Generated by scripts/gen_aim_shaders.py: do not edit."]
with tempfile.TemporaryDirectory() as tmp:
    for sym, name, src in (("kAimVert", "a.vert", VERT), ("kAimFrag", "a.frag", FRAG)):
        w = fg.compile_one(fg.tool("GLSLC", "glslc"), fg.tool("SPIRV_VAL", "spirv-val"), tmp, name, src)
        lines.append("static const uint32_t %s[] = {" % sym)
        lines += ["    " + ", ".join("0x%08x" % x for x in w[i:i + 8]) + "," for i in range(0, len(w), 8)]
        lines.append("};")
with open(out_path, "w", newline="\n") as f:
    f.write("\n".join(lines) + "\n")
print("wrote", out_path)
