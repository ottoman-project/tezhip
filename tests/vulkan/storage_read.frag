#version 450
// tests/vulkan/storage.c: reads what the pass before wrote: red its position record's low
// byte, green whether every fragment counted itself.
layout(set = 0, binding = 0, std430) readonly buffer Ids { uint count; uint ids[]; };
layout(location = 0) out vec4 color;
void main() {
    ivec2 at = ivec2(gl_FragCoord.xy);
    color = vec4(float(ids[at.y * 32 + at.x] % 256u) / 255.0, count == 1024u ? 1.0 : 0.0, 0.0, 1.0);
}
