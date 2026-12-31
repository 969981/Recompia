layout(location = 0) out vec2 vAt;   // -1..1 over the tile
void main() { vAt = vec2(gl_VertexIndex == 1 ? 3. : -1., gl_VertexIndex == 2 ? 3. : -1.); gl_Position = vec4(vAt, 0., 1.); }
