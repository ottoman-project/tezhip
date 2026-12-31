#version 450
// tests/vulkan/shapes.c: pixel (x, y) of an 8x4 target reads
//  - row 0: level x / 2 of layer x % 2 through a 1D-array view (x < 6);
//  - row 1: depth slice x of level 0 through a 3D view;
//  - row 2: depth slice x of level 1 (x < 4), which vkCmdClearColorImage cleared;
//  - row 3: a 1D view of layer 1 alone (every x).
layout(set = 0, binding = 0) uniform sampler1DArray lines;
layout(set = 0, binding = 1) uniform sampler3D volume;
layout(set = 0, binding = 2) uniform sampler1D line;
layout(location = 0) out vec4 color;
void main() {
    int x = int(gl_FragCoord.x);
    int y = int(gl_FragCoord.y);
    if (y == 0) color = x < 6 ? textureLod(lines, vec2(0.5, float(x % 2)), float(x / 2)) : vec4(0.0);
    else if (y == 1) color = textureLod(volume, vec3(0.5, 0.5, (float(x) + 0.5) / 8.0), 0.0);
    else if (y == 2) color = x < 4 ? textureLod(volume, vec3(0.5, 0.5, (float(x) + 0.5) / 4.0), 1.0) : vec4(0.0);
    else color = textureLod(line, 0.5, 0.0);
}
