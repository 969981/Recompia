layout(location = 0) out vec4 o;
void main() { o = vec4(pow(uFlat.rgb, vec3(2.2)), 1.) * uTint.w; }
