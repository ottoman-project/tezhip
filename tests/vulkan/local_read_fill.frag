#version 450
// tests/vulkan/local_read.c: the first draw's color at location 0, which the pipeline's attachment
// locations send to attachment 1, over the left half, at depth 0.25.
layout(location = 0) out vec4 gbuffer;
void main() {
    gbuffer = vec4(0.5, 0.25, 0.75, 1.0);
    gl_FragDepth = 0.25;
}
