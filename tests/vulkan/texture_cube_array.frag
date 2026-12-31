#version 450
// tests/vulkan/texture.c with TEZHIP_CUBE_ARRAY: pixel (x, y) of a 7x19 target samples level x of
//  - rows 0-11: layer y, through a 2D-array view of the whole image;
//  - rows 12-17: face y - 12 of cube 1, through a cube-array view of all 12 layers (layers 6-11);
//  - row 18: through a 2D view of level 2 alone of layer 3 (every x reads level 0 of the view).
layout(set = 0, binding = 0) uniform sampler2DArray layers;
layout(set = 0, binding = 1) uniform samplerCubeArray cube;
layout(set = 0, binding = 2) uniform sampler2D single;
layout(location = 0) out vec4 color;
const vec3 faces[6] = vec3[](vec3(1, 0, 0), vec3(-1, 0, 0), vec3(0, 1, 0), vec3(0, -1, 0), vec3(0, 0, 1), vec3(0, 0, -1));
void main() {
    int x = int(gl_FragCoord.x);
    int y = int(gl_FragCoord.y);
    if (y < 12) color = textureLod(layers, vec3(0.5, 0.5, float(y)), float(x));
    else if (y < 18) color = textureLod(cube, vec4(faces[y - 12], 1.0), float(x));
    else color = textureLod(single, vec2(0.5, 0.5), 0.0);
}
