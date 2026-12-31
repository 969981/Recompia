// The pointer's two small pictures. uEye.x 0: the beam, from the hand (left) to what it meets (right); 1: the mark there, a plain ring that becomes a cross.
// uEye.y: the pull, 0..1, as a zigzag; z: a bright drop at 0..1, below 0 none; w: refused, 0..1. uVP[0].x: how many zigzags fit in. uFlat: colour, w how much of it.
layout(location = 0) in vec2 vAt;
layout(location = 0) out vec4 o;
float on(float d) { return clamp(.5 - d, 0., 1.); }
void main() {
    float d, core, rim;
    if (uEye.x < .5) {
        float s = vAt.x * .5 + .5, n = max(uVP[0].x, 1.), aa = fwidth(vAt.y);
        float zig = (abs(fract(s * n) - .5) * 4. - 1.) * sqrt(max(sin(3.14159 * s), 0.)) * .5 * uEye.y;
        float drop = uEye.z >= 0. ? exp(-pow((s - uEye.z) * 9., 2.)) : 0.;
        float wide = .30 * (1. + .9 * drop) * mix(.4, 1., smoothstep(0., .4, s * n)) * smoothstep(1., .90, s) * (1. - uEye.w * exp(-pow((s - .62) * 6., 2.)));
        d = abs(vAt.y - zig) - wide;
        core = (d + wide * (.62 - .4 * drop)) / aa, rim = (d - .10 * step(.02, wide)) / aa, d /= aa;
    } else {
        float aa = fwidth(vAt.x), c = uEye.w;
        vec2 q = abs(vec2(vAt.x + vAt.y, vAt.x - vAt.y)) * .70711;
        float ring = abs(length(vAt) - .74) - .12 * (1. - c), x = max(min(q.x, q.y) - .13 * c, max(q.x, q.y) - .80 * c);
        d = c < .02 ? ring : c > .98 ? x : min(ring, x);
        core = (d + .07) / aa, rim = (d - .08) / aa, d /= aa;
    }
    vec3 col = uFlat.rgb, c = mix(mix(col * .42, col, on(d)), col * .15 + .85, on(core));
    o = vec4(pow(c, vec3(2.2)), 1.) * on(rim) * uFlat.w;
}
