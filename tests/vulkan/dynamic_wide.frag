#version 450
#extension GL_GOOGLE_include_directive : require
// tests/vulkan/dynamic_wide.c's draw, over a 1x1 target.
#include "dynamic_wide.glsl"
layout(location = 0) out vec4 color;
void main() {
    COPY_ALL(0xf00du);
    color = vec4(1.0);
}
