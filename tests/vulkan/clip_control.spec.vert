#version 450
// tests/vulkan/clip_control.c's vertex stage for its specialized modes (clip_control.vert with a specialization constant): a rectangle (two triangles of a list; NDC x0, y0, x1, y1) at NDC depth z,
// of clip w `w`, so a clip z of [-w, w] (VK_EXT_depth_clip_control) maps z through (z + 1) / 2 and [0, w] through z.
layout(push_constant) uniform Push { vec4 rect; float z; float w; } p;
// A specialization constant left at its default (clip_control.c's specialized modes: Rumi then specializes the stage itself).
layout(constant_id = 0) const float unit = 1.0;
void main() {
    const int corners[6] = int[](0, 1, 2, 2, 1, 3);
    int c = corners[gl_VertexIndex % 6];
    vec2 corner = vec2((c & 1) != 0 ? p.rect.z : p.rect.x, (c & 2) != 0 ? p.rect.w : p.rect.y);
    gl_Position = vec4(corner, p.z, 1.0) * p.w * unit;
}
