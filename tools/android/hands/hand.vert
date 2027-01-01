layout(location = 0) in vec4 aP;   // / 16 cm; w: the distance to the machine; of the glow (class 9) how much it goes with its part
layout(location = 1) in vec4 aN;   // w: class; of a line its other end
layout(location = 2) in vec4 aH;   // the way outwards; w: part; of a line x its side
layout(location = 0) out vec3 vP;
layout(location = 1) out vec3 vN;
layout(location = 2) flat out ivec2 vIs;
layout(location = 3) out float vFar;
void main() {
    int part = int(aH.w * 32.767 + .5);
    mat4 m = uPart[part];
    vec3 p = aP.xyz * 16.;
    if (uFlat.w < 0.) {   // a line: a thin strip that faces the eye, a hair before the surface
        vec3 a = (m * vec4(p, 1.)).xyz, b = (m * vec4(aN.xyz * 16., 1.)).xyz, c = normalize(uEye.xyz - (a + b) * .5), d = normalize(b - a), r = cross(c, d);
        vP = a + c * .03 - d * uEye.w * .3 + r / max(length(r), 1e-4) * uEye.w * .5 * sign(aH.x);
        vN = c;
    } else {
        float g = uEye.w + uFlat.w * (sin(uGaze.w + p.y * 1.9 + p.x * 2.3) + sin(uGaze.w * 2. - p.y * 1.1 + p.z * 2.7));
        vec3 q = p + aH.xyz * g, t = (m * vec4(q, 1.)).xyz;
        vP = aN.w * 32.767 > 8.5 ? mix(q, t, aP.w * 16.) + uLag.xyz : t; vN = mat3(m) * aN.xyz;
    }
    vIs = ivec2(aN.w * 32.767 + .5, part); vFar = aP.w * 16.;
    gl_Position = uVP * vec4(vP, 1.);
}
