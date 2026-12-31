#version 450
// tests/vulkan/mask_lod.c: a quad's corner from its index, and its texture coordinates.
layout(location = 0) out vec2 uv;
void main() {
    const vec2 corners[6] = vec2[](vec2(0, 0), vec2(1, 0), vec2(0, 1), vec2(1, 0), vec2(1, 1), vec2(0, 1));
    uv = corners[gl_VertexIndex];
    gl_Position = vec4(uv * 2.0 - 1.0, 0.0, 1.0);
}
