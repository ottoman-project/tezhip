#version 450
// tests/vulkan/depth.c's quads: two triangles over `rect` (x0, y0, x1, y1 in clip space)
// at depth `depth`, without vertex buffers.
layout(push_constant) uniform Push { vec4 rect; vec4 color; float depth; } push;
void main() {
    vec2 corners[6] = vec2[](vec2(0, 0), vec2(1, 0), vec2(0, 1), vec2(1, 0), vec2(1, 1), vec2(0, 1));
    vec2 corner = corners[gl_VertexIndex];
    gl_Position = vec4(mix(push.rect.xy, push.rect.zw, corner), push.depth, 1);
}
