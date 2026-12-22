# Compiles the scene upscaler shaders of extras/sgsr_spatial.cpp and writes src/gfx/extras/sgsr_shaders.inc (uint32 arrays; the .inc is
# committed, so building the runtime does not need a shader compiler).
#   sgsr     Snapdragon Game Super Resolution 1 (Qualcomm, BSD-3-Clause, third_party/qualcomm_sgsr, unmodified), the mobile single-pass
#            version with edge direction: its functions and main() are wrapped into a compute shader (one invocation per output pixel), with an HDR-safe output range.
#   bicubic  Catmull-Rom (16 texels as 9 bilinear taps), for comparison.
#   sgsr2    Snapdragon Game Super Resolution 2 (same source and licence, third_party/qualcomm_sgsr/v2, unmodified), the 2-pass compute
#            version (convert, upscale) for extras/temporal_sgsr2.cpp. Edited here, at generation time: Vulkan bindings in one set (the
#            ES files number samplers and images separately), the velocity input is the temporal input pass's motion (UV units, previous
#            minus current, not SGSR's encoded clip-space velocity) and a reversed-Z depth is flipped to forward Z as it is gathered.
# Run: python -I scripts/gen_sgsr_shaders.py   (glslc or glslangValidator, and spirv-val: env GLSLC / GLSLANG / SPIRV_VAL, else PATH)
# The committed files: sgsr2_shaders.inc is glslc -O output, the Android NDK's (r28: GLSLC=<ndk>/shader-tools/linux-x86_64/glslc
# python -I scripts/gen_sgsr_shaders.py); sgsr_shaders.inc is glslangValidator -V output (GLSLANG=glslangValidator, no GLSLC). Each run
# writes both: keep the other file as committed.
import os, re, shutil, struct, subprocess, sys, tempfile

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sgsr_src = os.path.join(root, "third_party", "qualcomm_sgsr", "sgsr1_shader_mobile_edge_direction.frag")
out_path = os.path.join(root, "src", "gfx", "extras", "sgsr_shaders.inc")

HEAD = """#version 450
layout(local_size_x = 8, local_size_y = 8) in;
layout(set = 0, binding = 0) uniform sampler u_smp;
layout(set = 0, binding = 1) uniform texture2D u_in;
layout(set = 0, binding = 2, rgba16f) uniform writeonly image2D u_out;
// vp: 1 / input size (xy), input size (zw), as SGSR's ViewportInfo[0]; out: output size (xy), 1 / output size (zw)
// clip: largest input UV for the pixel centre (xy); z enables extended linear HDR for SGSR.
layout(push_constant) uniform PC { vec4 vp; vec4 out_size; vec4 clip; } pc;
"""


def sgsr_glsl():
    src = open(sgsr_src).read()
    i = src.index("float fastLanczos2")
    body = src[i:]
    body = body.replace("void main()", "vec4 sgsr_pixel(vec4 in_TEXCOORD0)")
    body = body.replace("out_Target0.xyzw = color;", "return color;")
    sdr_clamp = "\n\t\t\t".join(
        f"color.{c} = clamp((color.{c}+deltaY),0.0,1.0);" for c in "xyz"
    )
    assert sdr_clamp in body, "SGSR output clamp changed"
    body = body.replace(sdr_clamp, """
            if (pc.clip.z > 0.5) {
                // Ease in the bounded correction at the edge threshold and preserve values above paper white.
                float edgeStrength = smoothstep(EdgeThreshold, 2.0 * EdgeThreshold, edgeVote);
                color.xyz = max(color.xyz + vec3(deltaY * edgeStrength), vec3(0.0));
            } else {
                color.xyz = clamp(color.xyz + vec3(deltaY), 0.0, 1.0);
            }""")
    body = re.sub(r"\bhighp\s+|\bmediump\s+|\blowp\s+", "", body)
    defs = ("#define UseEdgeDirection\n#define OperationMode 1\n#define EdgeThreshold (8.0/255.0)\n#define EdgeSharpness 2.0\n"
            "#define ps0 sampler2D(u_in, u_smp)\n#define ViewportInfo vp_info\n")
    main = """
void main() {
    ivec2 p = ivec2(gl_GlobalInvocationID.xy);
    if (p.x >= int(pc.out_size.x) || p.y >= int(pc.out_size.y)) return;
    imageStore(u_out, p, sgsr_pixel(vec4(min((vec2(p) + 0.5) * pc.out_size.zw, pc.clip.xy), 0.0, 0.0)));
}
"""
    note = ("// Snapdragon Game Super Resolution 1, mobile, edge direction: Copyright (c) 2025, Qualcomm Innovation Center, Inc.\n"
            "// SPDX-License-Identifier: BSD-3-Clause (third_party/qualcomm_sgsr/LICENSE); adapted to compute and HDR at generation time.\n")
    return HEAD + note + "vec4 vp_info[1];\n" + defs + body.replace("vec4 sgsr_pixel(vec4 in_TEXCOORD0)\n{", "vec4 sgsr_pixel(vec4 in_TEXCOORD0)\n{\n\tvp_info[0] = pc.vp;") + main


BICUBIC = HEAD + """
// Catmull-Rom over 4x4 texels with 9 bilinear taps (the weights of each pair folded into one tap).
vec3 catmull_rom(vec2 uv) {
    vec2 pos = uv * pc.vp.zw;
    vec2 tc = floor(pos - 0.5) + 0.5;
    vec2 f = pos - tc;
    vec2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f));
    vec2 w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
    vec2 w2 = f * (0.5 + f * (2.0 - 1.5 * f));
    vec2 w3 = f * f * (-0.5 + 0.5 * f);
    vec2 w12 = w1 + w2;
    vec2 o12 = w2 / w12;
    vec2 t0 = (tc - 1.0) * pc.vp.xy, t3 = (tc + 2.0) * pc.vp.xy, t12 = (tc + o12) * pc.vp.xy;
    vec3 c = vec3(0.0);
    c += textureLod(sampler2D(u_in, u_smp), vec2(t0.x, t0.y), 0.0).rgb * w0.x * w0.y;
    c += textureLod(sampler2D(u_in, u_smp), vec2(t12.x, t0.y), 0.0).rgb * w12.x * w0.y;
    c += textureLod(sampler2D(u_in, u_smp), vec2(t3.x, t0.y), 0.0).rgb * w3.x * w0.y;
    c += textureLod(sampler2D(u_in, u_smp), vec2(t0.x, t12.y), 0.0).rgb * w0.x * w12.y;
    c += textureLod(sampler2D(u_in, u_smp), vec2(t12.x, t12.y), 0.0).rgb * w12.x * w12.y;
    c += textureLod(sampler2D(u_in, u_smp), vec2(t3.x, t12.y), 0.0).rgb * w3.x * w12.y;
    c += textureLod(sampler2D(u_in, u_smp), vec2(t0.x, t3.y), 0.0).rgb * w0.x * w3.y;
    c += textureLod(sampler2D(u_in, u_smp), vec2(t12.x, t3.y), 0.0).rgb * w12.x * w3.y;
    c += textureLod(sampler2D(u_in, u_smp), vec2(t3.x, t3.y), 0.0).rgb * w3.x * w3.y;
    return max(c, vec3(0.0));
}
void main() {
    ivec2 p = ivec2(gl_GlobalInvocationID.xy);
    if (p.x >= int(pc.out_size.x) || p.y >= int(pc.out_size.y)) return;
    imageStore(u_out, p, vec4(catmull_rom(min((vec2(p) + 0.5) * pc.out_size.zw, pc.clip.xy)), 1.0));
}
"""


sgsr2_dir = os.path.join(root, "third_party", "qualcomm_sgsr", "v2")
# The parameter block of both passes (std140), SGSR 2's field order; ours: inputScale (in the padding after jitterOffset: the render size
# over the size of the render-size images, which may be larger, a sub-rect; read by the UV edits below) and depthInverted (appended).
SGSR2_PARAMS = """layout(set = 0, binding = 0, std140) uniform Params {
    uvec2 renderSize;
    uvec2 displaySize;
    vec2 %s;
    vec2 displaySizeRcp;
    vec2 jitterOffset;
    vec2 inputScale;
    vec4 clipToPrevClip[4];
    float preExposure;
    float cameraFovAngleHor;
    float cameraNear;
    float MinLerpContribution;
    uint %s;
    uint reset;
    uint depthInverted;
    uint flags;          // ours: 1 a still camera's motion is exactly zero, 2 fused (convert reads the game's colour and depth and makes the motion),
                         // 4 the output stored in SGSR2_RCAS_PRE's space
    vec4 reproj[4];      // fused: the input pass's push constants (gen_temporal_shaders.py): current jittered NDC -> previous clip
    vec2 jitNdc;
    vec2 zmap;
    vec2 depthScale;     // fused: the render size over the game's depth image's size
    float rcasInvPeak;   // flags 4: 1 / the RCAS peak; the scene output is stored as sqrt(max(x, 0) / peak) for SGSR2_RCAS_PRE
} params;
"""
SGSR2_CONVERT_DECL = """layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;
""" + SGSR2_PARAMS % ("ViewportSizeInverse", "bSameCamera") + """layout(set = 0, binding = 1) uniform highp sampler2D InputColor;
layout(set = 0, binding = 2) uniform highp sampler2D InputDepth;
layout(set = 0, binding = 3) uniform highp sampler2D InputVelocity;
layout(set = 0, binding = 4, rgba16f) uniform writeonly mediump image2D MotionDepthClipAlphaBuffer;
layout(set = 0, binding = 5, r32ui) uniform writeonly highp uimage2D YCoCgColor;
"""
SGSR2_UPSCALE_DECL = """layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;
""" + SGSR2_PARAMS % ("renderSizeRcp", "sameCameraFrmNum") + """layout(set = 0, binding = 1) uniform highp sampler2D PrevHistoryOutput;
layout(set = 0, binding = 2) uniform highp sampler2D MotionDepthClipAlphaBuffer;
layout(set = 0, binding = 3) uniform highp usampler2D YCoCgColor;
layout(set = 0, binding = 4, rgba16f) uniform writeonly mediump image2D SceneColorOutput;
layout(set = 0, binding = 5, rgba16f) uniform writeonly mediump image2D HistoryOutput;
"""


# SGSR 2's sharpening (temporal.cpp, [upscale] sgsr2_rcas): FSR 1's RCAS (MIT, the SDK's FsrRcasF arithmetic, no denoise) on
# c = sqrt(max(x, 0) / peak), back with peak * c * c. In that space the 0..1 limits of RCAS hold for SDR and for linear HDR up to the peak
# (linear-light RCAS lost half its strength on dark and mid tones and none was left on a highlight edge), and nothing can blow up as the
# x / (1 + x) curves did near 1: the result lies between the darkest and brightest of the five taps (the centre is in the ring's min and max
# here). One pixel per invocation, 8 x 8.
# SGSR2_RCAS_PRE ([upscale] sgsr2_rcas_pre): the same with sqrt(max(x, 0) / peak) already stored by sgsr2_upscale (flags 4):
# the five loads need no sqrt or divide; the final divide by 4 lobe + 1 is one scalar reciprocal.
SGSR2_RCAS = """#version 450
#extension GL_EXT_samplerless_texture_functions : require
layout(local_size_x = 8, local_size_y = 8) in;
layout(set = 0, binding = 0) uniform texture2D u_src;
layout(set = 0, binding = 1, rgba16f) uniform writeonly image2D u_dst;
layout(push_constant) uniform PC { vec4 p; } pc;   // x: sharpness (linear, exp2(-stops)), y: peak, z, w: the size
vec3 ld(ivec2 q) { q = clamp(q, ivec2(0), ivec2(pc.p.zw) - 1); return sqrt(max(texelFetch(u_src, q, 0).rgb, vec3(0.0)) / pc.p.y); }
void main() {
    ivec2 p = ivec2(gl_GlobalInvocationID.xy);
    if (p.x >= int(pc.p.z) || p.y >= int(pc.p.w)) return;
    vec3 b = ld(p + ivec2(0, -1)), d = ld(p + ivec2(-1, 0)), e = ld(p), f = ld(p + ivec2(1, 0)), h = ld(p + ivec2(0, 1));
    vec3 mn = min(min(min(b, d), min(f, h)), e), mx = max(max(max(b, d), max(f, h)), e);
    vec3 hitMin = mn / max(4.0 * mx, vec3(1e-6));
    vec3 hitMax = (vec3(1.0) - mx) / min(4.0 * mn - vec3(4.0), vec3(-1e-6));
    vec3 l3 = max(-hitMin, hitMax);
    float lobe = max(-(0.25 - 1.0 / 16.0), min(max(max(l3.r, l3.g), l3.b), 0.0)) * pc.p.x;
    vec3 c = (lobe * (b + d + f + h) + e) / (4.0 * lobe + 1.0);
    imageStore(u_dst, p, vec4(pc.p.y * c * c, 1.0));
}
"""


SGSR2_RCAS_PRE = SGSR2_RCAS.replace(
    "return sqrt(max(texelFetch(u_src, q, 0).rgb, vec3(0.0)) / pc.p.y); }", "return texelFetch(u_src, q, 0).rgb; }").replace(
    "vec3 c = (lobe * (b + d + f + h) + e) / (4.0 * lobe + 1.0);", "vec3 c = (lobe * (b + d + f + h) + e) * (1.0 / (4.0 * lobe + 1.0));")
assert SGSR2_RCAS_PRE.count("texelFetch(u_src, q, 0).rgb; }") == 1 and SGSR2_RCAS_PRE.count("(1.0 / (4.0 * lobe + 1.0))") == 1


def edit(text, old, new):
    if text.count(old) != 1:
        sys.stderr.write("SGSR 2 source changed: %r found %d times\n" % (old, text.count(old)))
        sys.exit(1)
    return text.replace(old, new)


def sgsr2_glsl(name, decl, fused=False):
    src = open(os.path.join(sgsr2_dir, name)).read().replace("\r\n", "\n")
    src = edit(src, "#version 320 es", "#version 450")
    i = src.index("layout(local_size_x")
    j = src.index("} params;", i) + len("} params;")
    src = src[:i] + decl + src[j:]
    if name == "sgsr2_convert.comp":
        src = edit(src, "\tvec4 bottomRight = textureGather(InputDepth,(gatherCoord+v14), 0);\n",
                   "\tvec4 bottomRight = textureGather(InputDepth,(gatherCoord+v14), 0);\n"
                   "    if (params.depthInverted != 0u) { topleft = 1.0 - topleft; topRight = 1.0 - topRight; bottomLeft = 1.0 - bottomLeft; bottomRight = 1.0 - bottomRight; }\n")
        src = edit(src, "if (EncodedVelocity.x > 0.0)", "if (true)")
        src = edit(src, "motion = decodeVelocityFromTexture(EncodedVelocity.xy);", "motion = -2.0 * EncodedVelocity.xy;   // ours: UV, previous minus current")
        # the inputs may be larger than the render size (a sub-rect, kept across render size changes): gathers in image UV, clamped to it
        src = edit(src, "    vec2 ViewportUV = gatherCoord + vec2(0.5) * ViewportSizeInverse;\n",
                   "    vec2 ViewportUV = gatherCoord + vec2(0.5) * ViewportSizeInverse;\n"
                   "    vec2 texInv = ViewportSizeInverse * params.inputScale;\n"
                   "    vec2 texMax = (vec2(params.renderSize) - vec2(1.0)) * texInv;\n"
                   "    gatherCoord = vec2(gl_GlobalInvocationID.xy) * texInv;\n")
        src = edit(src, "vec2 v10 = vec2(ViewportSizeInverse.x*2.0, 0.0);", "vec2 v10 = vec2(texInv.x*2.0, 0.0);")
        src = edit(src, "vec2 v12 = vec2(0.0, ViewportSizeInverse.y*2.0);", "vec2 v12 = vec2(0.0, texInv.y*2.0);")
        src = edit(src, "vec2 v14 = vec2(ViewportSizeInverse.x*2.0, ViewportSizeInverse.y*2.0);", "vec2 v14 = vec2(texInv.x*2.0, texInv.y*2.0);")
        for v in ("v10", "v12", "v14"):
            src = edit(src, "textureGather(InputDepth,(gatherCoord+%s), 0)" % v, "textureGather(InputDepth, min(gatherCoord+%s, texMax), 0)" % v)
        # [upscale] sgsr2_still: a still camera (bSameCamera) has no motion; float rounding of the reprojection left ~1e-6, which switched off
        # SGSR 2's MinLerpContribution (its still-camera anti-shimmer blend, upscale: |motion| > 1e-6)
        src = edit(src, "    ////////////compute luma\n",
                   "    if ((params.flags & 1u) != 0u && params.bSameCamera != 0u) motion = vec2(0.0);\n    ////////////compute luma\n")
        if fused:   # [upscale] sgsr2_fuse: the input pass (gen_temporal_shaders.py) folded in: the game's depth and colour, the motion made here
            src = edit(src, "    vec2 texInv = ViewportSizeInverse * params.inputScale;\n", "    vec2 texInv = ViewportSizeInverse * params.depthScale;\n")
            src = edit(src, "    vec4 EncodedVelocity = texelFetch(InputVelocity, ivec2(gl_GlobalInvocationID.xy), 0);\n",
                       "    vec4 EncodedVelocity = vec4(0.0);\n"
                       "    {\n"
                       "        ivec2 fp = ivec2(gl_GlobalInvocationID.xy);\n"
                       "        vec2 fsz = vec2(params.renderSize);\n"
                       "        float fd = texelFetch(InputDepth, fp, 0).r;\n"
                       "        vec2 ndc = vec2((float(fp.x) + 0.5) / fsz.x * 2.0 - 1.0, 1.0 - (float(fp.y) + 0.5) / fsz.y * 2.0);\n"
                       "        vec4 fh = mat4(params.reproj[0], params.reproj[1], params.reproj[2], params.reproj[3]) * vec4(ndc, fd * params.zmap.x + params.zmap.y, 1.0);\n"
                       "        if (abs(fh.w) > 1e-7) { vec2 dn = fh.xy / fh.w - (ndc - params.jitNdc); EncodedVelocity.xy = vec2(dn.x * 0.5, -dn.y * 0.5); }\n"
                       "    }\n")
            src = edit(src, "    mediump vec3 Colorrgb = texelFetch(InputColor, ivec2(InputPos), 0).xyz;\n",
                       "    mediump vec3 Colorrgb = max(texelFetch(InputColor, ivec2(InputPos), 0).xyz, vec3(0.0));\n")
    if name == "sgsr2_upscale.comp":   # the same sub-rect for the render-size inputs (mda, YCoCg)
        # The moving five-tap signed filter can sum to nearly zero at some jitter phases.
        # Limit its bias so the color normalization has a positive denominator across the pixel.
        src = edit(src, "    kernelbias *= 0.5f;\n",
                   "    kernelbias *= 0.5f;\n"
                   "    if (params.sameCameraFrmNum == 0u) kernelbias = min(kernelbias, 0.65);\n")
        src = edit(src, "textureLod(MotionDepthClipAlphaBuffer, Jitteruv, 0.0)",
                   "textureLod(MotionDepthClipAlphaBuffer, min(Jitteruv * params.inputScale, (vec2(params.renderSize) - vec2(0.5)) * params.renderSizeRcp * params.inputScale), 0.0)")
        src = edit(src, "    ivec2 InputPosBtmRight = ivec2(1) + InputPos;\n", "    ivec2 InputPosBtmRight = min(ivec2(1) + InputPos, ivec2(params.renderSize) - ivec2(1));\n")
        # flags 4: the scene output already in SGSR2_RCAS_PRE's peak-normalised sqrt space (only while that RCAS reads it)
        src = edit(src, "    imageStore(SceneColorOutput, ivec2(gl_GlobalInvocationID.xy), Upsampledcw);\n",
                   "    if ((params.flags & 4u) != 0u) Upsampledcw.xyz = sqrt(max(Upsampledcw.xyz, vec3(0.0)) * params.rcasInvPeak);\n"
                   "    imageStore(SceneColorOutput, ivec2(gl_GlobalInvocationID.xy), Upsampledcw);\n")
        src = edit(src, "    vec2 gatherCoord = vec2(InputPos) * params.renderSizeRcp;\n",
                   "    vec2 texRcp = params.renderSizeRcp * params.inputScale;\n"
                   "    vec2 texMax = (vec2(params.renderSize) - vec2(1.0)) * texRcp;\n"
                   "    vec2 gatherCoord = min(vec2(InputPos) * texRcp, texMax);\n")
        src = edit(src, "gatherCoord + vec2(params.renderSizeRcp.x, 0.0)", "min(gatherCoord + vec2(texRcp.x, 0.0), texMax)")
        src = edit(src, "gatherCoord + vec2(0.0, params.renderSizeRcp.y)", "min(gatherCoord + vec2(0.0, texRcp.y), texMax)")
        src = edit(src, "gatherCoord + vec2(params.renderSizeRcp.x, params.renderSizeRcp.y)", "min(gatherCoord + texRcp, texMax)")
    note = ("// Snapdragon Game Super Resolution 2, 2-pass compute: Copyright (c) 2024, Qualcomm Innovation Center, Inc.\n"
            "// SPDX-License-Identifier: BSD-3-Clause (third_party/qualcomm_sgsr/v2/LICENSE); edited by scripts/gen_sgsr_shaders.py.\n")
    return src.replace("#version 450\n", "#version 450\n" + note, 1)


def tool(env, *names):
    if os.environ.get(env):
        return os.environ[env]
    for n in names:
        f = shutil.which(n)
        if f:
            return f
    sys.stderr.write("none of %s found (set %s)\n" % (", ".join(names), env))
    sys.exit(1)


def compile_glsl(name, text, tmp):
    src = os.path.join(tmp, name + ".comp")
    spv = os.path.join(tmp, name + ".spv")
    open(src, "w").write(text)
    glslc = shutil.which("glslc") if not os.environ.get("GLSLANG") else None
    if os.environ.get("GLSLC") or glslc:
        cmd = [os.environ.get("GLSLC") or glslc, "-O", "--target-env=vulkan1.3", "-o", spv, src]
    else:
        cmd = [tool("GLSLANG", "glslangValidator"), "-V", "--target-env", "vulkan1.3", "-o", spv, src]
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode != 0:
        sys.stderr.write("%s failed:\n%s%s" % (name, r.stdout, r.stderr))
        sys.exit(1)
    r = subprocess.run([tool("SPIRV_VAL", "spirv-val"), "--target-env", "vulkan1.3", spv], capture_output=True, text=True)
    if r.returncode != 0:
        sys.stderr.write("%s does not validate:\n%s%s" % (name, r.stdout, r.stderr))
        sys.exit(1)
    data = open(spv, "rb").read()
    return struct.unpack("<%dI" % (len(data) // 4), data)


def main():
    with tempfile.TemporaryDirectory() as tmp:
        shaders = [("kSgsrComp", compile_glsl("sgsr", sgsr_glsl(), tmp)), ("kBicubicComp", compile_glsl("bicubic", BICUBIC, tmp))]
        sgsr2 = [("kSgsr2ConvertComp", compile_glsl("sgsr2_convert", sgsr2_glsl("sgsr2_convert.comp", SGSR2_CONVERT_DECL), tmp)),
                 ("kSgsr2ConvertFusedComp", compile_glsl("sgsr2_convert_fused", sgsr2_glsl("sgsr2_convert.comp", SGSR2_CONVERT_DECL, True), tmp)),
                 ("kSgsr2UpscaleComp", compile_glsl("sgsr2_upscale", sgsr2_glsl("sgsr2_upscale.comp", SGSR2_UPSCALE_DECL), tmp)),
                 ("kSgsr2RcasComp", compile_glsl("sgsr2_rcas", SGSR2_RCAS, tmp)),
                 ("kSgsr2RcasPreComp", compile_glsl("sgsr2_rcas_pre", SGSR2_RCAS_PRE, tmp))]
    lines = ["// Generated by scripts/gen_sgsr_shaders.py: do not edit. SGSR 1: Copyright (c) 2025, Qualcomm Innovation Center, Inc.,",
             "// BSD-3-Clause (third_party/qualcomm_sgsr/LICENSE)."]
    for name, words in shaders:
        lines.append("static const uint32_t %s[] = {" % name)
        for i in range(0, len(words), 10):
            lines.append("    " + ", ".join("0x%08x" % w for w in words[i:i + 10]) + ",")
        lines.append("};")
    open(out_path, "w", newline="\n").write("\n".join(lines) + "\n")
    print("wrote %s (%s)" % (out_path, ", ".join("%s %d words" % (n, len(w)) for n, w in shaders)))
    lines = ["// Generated by scripts/gen_sgsr_shaders.py: do not edit. SGSR 2: Copyright (c) 2024, Qualcomm Innovation Center, Inc.,",
             "// BSD-3-Clause (third_party/qualcomm_sgsr/v2/LICENSE). 2-pass compute, both: local size 8 x 8; set 0, binding 0 the std140",
             "// parameter block (Sgsr2Params in temporal_sgsr2.cpp). Convert: 1 colour, 2 depth, 3 motion (combined image samplers), 4 rgba16f",
             "// motion / depth clip / alpha, 5 r32ui YCoCg (storage). Upscale: 1 previous history, 2 motion / depth clip / alpha, 3 YCoCg (combined",
             "// image samplers), 4 rgba16f output, 5 rgba16f history (storage). ConvertFused: convert with 1 the game's colour, 2 its depth",
             "// (3 unused). Rcas: local size 8 x 8, its own layout: 0 sampled image, 1 rgba16f storage, push constant vec4."]
    for name, words in sgsr2:
        lines.append("static const uint32_t %s[] = {" % name)
        for i in range(0, len(words), 10):
            lines.append("    " + ", ".join("0x%08x" % w for w in words[i:i + 10]) + ",")
        lines.append("};")
    out2 = os.path.join(root, "src", "gfx", "extras", "sgsr2_shaders.inc")
    open(out2, "w", newline="\n").write("\n".join(lines) + "\n")
    print("wrote %s (%s)" % (out2, ", ".join("%s %d words" % (n, len(w)) for n, w in sgsr2)))


if __name__ == "__main__":
    main()
