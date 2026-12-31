#version 450
// tests/vulkan/msaa_layers.c: samples of three layers of a multisampled array: layer 1's
// sample 0 red and sample 3 blue, layer 2's sample 2 blue, layer 0's sample 1 red.
layout(set = 0, binding = 0) uniform sampler2DMSArray layers;
layout(location = 0) out vec4 result;
void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    result = vec4(texelFetch(layers, ivec3(p, 1), 0).r, texelFetch(layers, ivec3(p, 1), 3).b, texelFetch(layers, ivec3(p, 2), 2).b,
                  texelFetch(layers, ivec3(p, 0), 1).r);
}
