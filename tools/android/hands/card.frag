// A picture that stands in the room; its edge comes from the distance in uArt's alpha, so it is sharp at every size, and the glow goes round it as round the shell.
// uFlat.w, the layer: 0 the glow's rim, 1 its body, 2 its light inside and the picture itself, 3 the picture alone. uEye.w: how far out this layer of the glow is, cm.
layout(location = 0) in vec2 vUV;
layout(location = 1) in vec2 vAt;
layout(location = 2) flat in int vCard;
layout(location = 0) out vec4 o;
const vec3 INK = vec3(.085, .055, .06);
float aa;
float on(float d) { return clamp(.5 - d / aa, 0., 1.); }
void main() {
    vec4 mid = uCard[vCard], x = uCard[vCard + 1], y = uCard[vCard + 2], t = textureLod(uArt, vUV, 0.);
    float d = (.5 - t.a) * y.w, g = uEye.w;
    int layer = int(uFlat.w + .5), kind = int(mid.w + .5);
    aa = max(length(vec2(dFdx(d), dFdy(d))), 1e-4);
    vec3 col = uCol.rgb, c; float a;
    if (kind == 0) {                                  // a round body: how far across it a place is says which way it looks
        if (layer < 2) c = uFlat.rgb, a = on(d - g);
        else {
            float most = max((textureLod(uArt, vec2((uCard[vCard + 3].x + uCard[vCard + 3].z) * .5, vUV.y), 0.).a - .5) * y.w, 1e-3), s = clamp(1. + d / most, 0., 1.) * sign(vAt.x);
            vec3 X = normalize(x.xyz), Y = normalize(y.xyz), F = normalize(cross(X, Y)), N = normalize(X * s + F * sqrt(max(1. - s * s, 0.)) + Y * .25);
            float l = dot(N, uSun.xyz), soft = fwidth(l) + .03 + uSun.w;
            c = mix(uSkin.rgb * vec3(.74, .66, .66), uSkin.rgb, smoothstep(-soft, soft, l - .38));
            c = mix(c, mix(uSkin.rgb, vec3(1.), .62), .85 * smoothstep(.10, .06, abs(s + .42)) * smoothstep(-.55, -.45, vAt.y) * smoothstep(.62, .52, vAt.y));   // one painted shine along it
            c = mix(c, INK, on(-d)); a = on(d - x.w);
            if (layer == 2 && g > 0.) c = mix(uFlat.rgb, c, a), a = on(d - g);
        }
    } else if (kind == 1) {                            // flat: rim, colour, white
        vec3 body = col * .86 + .14, rim = col * vec3(.42, .48, .55),
        inside = mix(col * .45 + .55, vec3(1.), smoothstep(.76, .84, t.r));   // its own lights
        c = mix(rim, body, on(d)); c = mix(c, inside, on(d + x.w) * uMouth.z);
        a = layer == 0 ? on(d - .075) : layer == 1 ? on(d) : layer == 2 ? on(d + x.w) * uMouth.z : on(d - .075);
        if (layer == 0) c = rim; else if (layer == 1) c = body; else if (layer == 2) c = inside;
    } else {
        if (layer < 2) discard;
        c = kind == 2 ? t.rgb : mix(col, vec3(1.), clamp((dot(t.rgb, vec3(.333)) - .45) * 1.6, 0., .9));
        c = mix(c, mix(INK, col * .45, .5), on(-d - .02)); a = on(d - .04);
    }
    if (a <= 0.) discard;
    o = vec4(pow(c * (kind == 0 ? uTint.rgb : vec3(1.)), vec3(2.2)), 1.) * a * uTint.w;
}
