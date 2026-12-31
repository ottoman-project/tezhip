#version 450
// tests/vulkan/patch_points.c's fragment stage: red the patch's size in 32nds.
layout(location = 0) flat in float size;
layout(location = 0) out vec4 color;
void main() { color = vec4(size * 32.0 / 255.0, 0.0, 0.0, 1.0); }
