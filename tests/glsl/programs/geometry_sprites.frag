#version 150
in vec2 corner;
in FragmentData { vec4 color; } f;
out vec4 color;
layout(std140) uniform Shared { mat4 view; vec4 fade; };
void main() {
    color = f.color * (1.0 - dot(corner, corner) * 0.25) + fade * 0.0;
}
