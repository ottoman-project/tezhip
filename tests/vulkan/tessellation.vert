#version 450
// A control point at its position, a patch's instance a quadrant lower, tagged by its attribute
// and instance.
layout(location = 0) in vec2 position;
layout(location = 1) in uint tag;
layout(location = 0) flat out uint vtag;
void main() {
    gl_Position = vec4(position + vec2(0.0, 0.5 * float(gl_InstanceIndex)), 0.0, 1.0);
    vtag = tag + 100u * uint(gl_InstanceIndex);
}
