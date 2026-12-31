#version 450
// tests/vulkan/texture.c with TEZHIP_SEPARATE: texture.frag, its binding 2 (a combined image
// sampler in the set) read as a separate image and sampler sharing the binding, through a
// function taking both (by value once tests/vulkan/handles_by_value.py rewrites the module).
layout(set = 0, binding = 0) uniform sampler2DArray layers;
layout(set = 0, binding = 1) uniform samplerCube cube;
layout(set = 0, binding = 2) uniform texture2D single_image;
layout(set = 0, binding = 2) uniform sampler single_sampler;
layout(location = 0) out vec4 color;
const vec3 faces[6] = vec3[](vec3(1, 0, 0), vec3(-1, 0, 0), vec3(0, 1, 0), vec3(0, -1, 0), vec3(0, 0, 1), vec3(0, 0, -1));
vec4 read_single(texture2D image, sampler s) { return textureLod(sampler2D(image, s), vec2(0.5, 0.5), 0.0); }
void main() {
    int x = int(gl_FragCoord.x);
    int y = int(gl_FragCoord.y);
    if (y < 12) color = textureLod(layers, vec3(0.5, 0.5, float(y)), float(x));
    else if (y < 18) color = textureLod(cube, faces[y - 12], float(x));
    else color = read_single(single_image, single_sampler);
}
