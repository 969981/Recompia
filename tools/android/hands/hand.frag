// The controller: two-tone light, painted highlights, the signs on its buttons, and the face. One pass over the mesh.
layout(location = 0) in vec3 vP;
layout(location = 1) in vec3 vN;
layout(location = 2) flat in ivec2 vIs;
layout(location = 3) in float vFar;
layout(location = 0) out vec4 o;
#define uM uCol.w
const vec3 INK = vec3(.085, .055, .06);
#define SKIN uSkin.rgb
#define SHADE (uSkin.rgb * vec3(.74, .66, .66))
#define SHINE mix(uSkin.rgb, vec3(1.), .62)
float aa;
float on(float d) { return clamp(.5 - d / (2. * aa), 0., 1.); }

float seg(vec2 p, vec2 a, vec2 b) { p -= a; b -= a; return length(p - b * clamp(dot(p, b) / dot(b, b), 0., 1.)); }
float glyph(vec2 p, int c) {                        // 0 A, 1 B, 2 X, 3 Y, 4 three lines, 5 the two loops
    vec2 s = vec2(abs(p.x), p.y);
    if (c == 0) return min(seg(s, vec2(0., .5), vec2(.4, -.5)), seg(s, vec2(0., -.2), vec2(.26, -.2)));
    if (c == 1) {
        float d = seg(p, vec2(-.3, -.5), vec2(-.3, .5));
        vec2 u = p - vec2(.05, .25), l = p - vec2(.07, -.25);
        d = min(d, u.x > 0. ? abs(length(u) - .25) : max(abs(abs(u.y) - .25), -.35 - u.x));
        return min(d, l.x > 0. ? abs(length(l) - .25) : max(abs(abs(l.y) - .25), -.37 - l.x));
    }
    if (c == 2) return seg(vec2(s.x, abs(p.y)), vec2(0.), vec2(.36, .5));
    if (c == 3) return min(seg(s, vec2(0., -.02), vec2(.38, .5)), seg(p, vec2(0.), vec2(0., -.5)));
    if (c == 4) return min(seg(s, vec2(0.), vec2(.42, 0.)), seg(vec2(s.x, abs(p.y)), vec2(0., .34), vec2(.42, .34)));
    return abs(length(s - vec2(.3, 0.)) - .27);
}

vec4 art(int i, vec2 uv) { return textureLod(uArt, mix(uFace[i].xy, uFace[i].zw, uv), 0.); }
// The face: pictures out of uArt, only the lids are drawn here. p in cm of the face's own plane.
vec3 face(vec2 p, vec3 c) {
    float sd = p.x < 0. ? -1. : 1.;
    vec2 e = vec2(abs(p.x) - 1.0 - uGaze.x * sd * .08, p.y - .30 - uGaze.y * .08);
    if (uEyes.z < .5 && uEyes.x < .93) {
        vec2 uv = vec2(.53 - e.x / 1.45, .5 - e.y / 1.45);
        float lid = e.y - mix(.95, -.80, uEyes.x) - uEyes.y * .5 * (e.x + .1);                  // > 0: under the lid
        vec4 t = all(lessThan(abs(uv - .5), vec2(.5))) ? art(0, uv) : vec4(0.);
        c = mix(c, t.rgb, t.a * on(lid));
        c = mix(c, INK, on(abs(lid) - .045) * t.a * step(.02, uEyes.x + abs(uEyes.y)));
    } else {
        vec2 s = vec2(e.x, e.y * (uEyes.z > .5 ? 1. : -1.) + .35);                              // shut: down asleep, up when glad
        c = mix(c, INK, on(max(abs(length(s) - .52) - .065, .1 - s.y)));
    }
    vec2 n = (p - vec2(uGaze.x * .06, -.62)) / vec2(1.40, .80) + .5;
    if (all(lessThan(abs(n - .5), vec2(.5)))) {
        vec4 t = art(1, vec2(n.x, 1. - n.y));
        c = mix(c, t.rgb, t.a);
        vec2 b = (n - vec2(.13, .16)) / vec2(.74, .52);                                         // the meter: seven columns of four cells, their heights are the mood
        if (all(lessThan(abs(b - .5), vec2(.5))) && uEyes.x < .93) {
            float i = floor(b.x * 7.), x = (i - 3.) / 3., w = clamp(.35 + uMouth.y * (x * x - .5) * 3. + uMouth.x * (1.2 + .9 * sin(i * 2.4 + 3. * uGaze.w)), .2, 1.);
            if (floor(b.y * 4.) < ceil(w * 4. - .01)) c = mix(c, art(2, vec2(fract(b.x * 7.), 1. - fract(b.y * 4.))).rgb, .95);
        }
    }
    return c;
}

void main() {
    vec3 N = normalize(vN), V = normalize(uEye.xyz - vP); aa = max(length(dFdx(vP)), length(dFdy(vP))) * .5;
    aa = min(aa, .2); int cls = vIs.x, part = vIs.y;
    float l = dot(N, uSun.xyz), s = dot(N, normalize(uSun.xyz + V)), soft = fwidth(l) + .02 + uSun.w;
    float lit = smoothstep(-soft, soft, l - .12), hi = smoothstep(.965, .975, s), under = smoothstep(.3, .36, dot(N, normalize(vec3(uM * .4, -.6, -.7)))) * (1. - lit);
    vec3 blk = mix(vec3(.10, .10, .125), vec3(.185, .185, .22), lit), c;
    vec3 gp = vec3(dot(uGrip[0], vec4(vP, 1.)), dot(uGrip[1], vec4(vP, 1.)), dot(uGrip[2], vec4(vP, 1.)));                                                            // along the handle
    float line = 9.;
    if (cls == 0) {
        if (part == 6) hi *= 1. - step(.3, dot(N, uFN.xyz)) * (1. - smoothstep(.8, 1., abs(vP.x)));     // no shine between the eyes
        c = mix(SHADE, SKIN, lit); c = mix(c, mix(SHADE, SKIN, .45), under); c = mix(c, SHINE, hi * .85);
        if (part == 6) {
            line = abs(vFar) - .06;
        } else {
            vec2 g = abs(vec2(gp.x - uM * 1.12, gp.z - 3.55)) - vec2(.98, 1.75) + .72;           // the black inlay on the handle's back
            float gr = gp.y > .3 && uFC.w > .9 ? length(max(g, 0.)) + min(max(g.x, g.y), 0.) - .72 : 9.;
            if (gr < 0.) { c = blk + hi * .3; line = gr < -.2 ? abs(fract((gp.z - .05) / .5) - .5) * .5 - .028 : 9.; }
            line = min(line, abs(gr) - .035);
            line = min(line, abs(gp.z - 5.95 - .06 * gp.y) - .03);                              // panel line before the end cap
        }
        vec3 fu = normalize(cross(uFN.xyz, vec3(1., 0., 0.))); vec3 v = vP - uFC.xyz; vec2 f = vec2(v.x, dot(v, fu)) / uFC.w;
        if (dot(N, uFN.xyz) > .3 && abs(f.x) < 2. && abs(f.y) < 1.5) { aa /= uFC.w; c = face(f, c); aa *= uFC.w; }
    } else if (cls == 1) {
        c = blk + hi * .35;
        if (part == 0) {                                                                       // the plate: one broad painted shine, the sign, the stick's ring
            c = mix(vec3(.105, .105, .13), vec3(.17, .17, .205), smoothstep(-.05, .05, dot(vP.xy, vec2(-.5, .86)) - .5));
            c = mix(c, uCol.rgb, on(abs(length(vP.xy - uStick.xy) - 1.0) - .05));
            vec2 k = (vP.xy - uSys.xy) / .62; float r = length(k) * .62;
            c = mix(c, uCol.rgb, on(r - .40) * uSys.w); c = mix(c, INK, on(abs(r - .41) - .03));
            c = mix(c, mix(vec3(.8, .8, .84), INK, uSys.w), on((glyph(k, uM > 0. ? 5 : 4) - .075) * .62));
        }
        if (part == 4) c = mix(c, uCol.rgb, .0 + .55 * uMouth.w * (1. - lit * .3));
        if (part == 5) c = mix(c, uCol.rgb, .7 * uGaze.z);
    } else if (cls == 2) {
        bool up = part == 1; float press = up ? uHi.w : uLo.w; vec2 k = (vP.xy - (up ? uHi.xy : uLo.xy)) / .84;
        bool top = N.z > .75; vec3 w = vec3(.235, .235, .275); c = mix(w * .62, w, top ? 1. : lit * .5);                // dark at rest: two white discs on black looked like a second pair of eyes
        c = mix(c, mix(uCol.rgb, vec3(1.), top ? .1 : 0.) * (top ? 1. : .7), press);
        if (top) c = mix(c, vec3(.42, .42, .48), on(abs(length(k) * .84 - .40) - .025) * (1. - press));
        if (top) c = mix(c, mix(vec3(.96, .95, .92), INK, press), on((glyph(k, uM > 0. ? (up ? 1 : 0) : (up ? 3 : 2)) - .10) * .84));
    } else {
        c = mix(vec3(.17, .17, .20), vec3(.31, .31, .36), lit) + hi * .3; c = mix(c, uCol.rgb, uStick.w * .6);
    }
    c = mix(c, INK, on(line));
    o = vec4(pow(c * uTint.rgb, vec3(2.2)), 1.) * uTint.w;   // the picture is stored as sRGB
}
