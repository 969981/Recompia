// The pictures of uArt that stand in the room, two triangles each.
layout(location = 0) out vec2 vUV;
layout(location = 1) out vec2 vAt;   // -1..1
layout(location = 2) flat out int vCard;
void main() {
    vec2 q = vec2[6](vec2(-1., -1.), vec2(1., -1.), vec2(1., 1.), vec2(-1., -1.), vec2(1., 1.), vec2(-1., 1.))[gl_VertexIndex % 6];
    int i = gl_VertexIndex / 6 * 4;
    vUV = mix(uCard[i + 3].xy, uCard[i + 3].zw, vec2(q.x, -q.y) * .5 + .5), vAt = q, vCard = i;
    gl_Position = uVP * vec4(uCard[i].xyz + uCard[i + 1].xyz * q.x + uCard[i + 2].xyz * q.y + uLag.xyz, 1.);
}
