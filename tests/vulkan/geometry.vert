#version 450
// A point at its position, scaled by push constant 0, carrying its tag.
layout(location = 0) in vec2 position;
layout(location = 1) in uint tag;
layout(location = 0) flat out uint vtag;
layout(push_constant) uniform Push { float scale; float half_size; } push;
void main() {
    gl_Position = vec4(position * push.scale, 0.0, 1.0);
    vtag = tag;
}
