#version 450
// tests/vulkan/texture.c with a border-color sampler: pixel (x, y) of a 7x19 target samples
// level x of
//  - rows 0-11: layer y, through a 2D-array view of the whole image;
//  - rows 12-17: face y - 12, through a cube view of layers 6-11;
//  - row 18: outside a 2D view of one level and layer, which reads the border color.
layout(set = 0, binding = 0) uniform sampler2DArray layers;
layout(set = 0, binding = 1) uniform samplerCube cube;
layout(set = 0, binding = 2) uniform sampler2D single;
layout(location = 0) out vec4 color;
const vec3 faces[6] = vec3[](vec3(1, 0, 0), vec3(-1, 0, 0), vec3(0, 1, 0), vec3(0, -1, 0), vec3(0, 0, 1), vec3(0, 0, -1));
void main() {
    int x = int(gl_FragCoord.x);
    int y = int(gl_FragCoord.y);
    if (y < 12) color = textureLod(layers, vec3(0.5, 0.5, float(y)), float(x));
    else if (y < 18) color = textureLod(cube, faces[y - 12], float(x));
    else color = textureLod(single, vec2(-0.5, 0.5), 0.0);
}
