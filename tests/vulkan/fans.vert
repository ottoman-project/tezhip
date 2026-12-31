#version 450
// tests/vulkan/fans.c's vertex stage: each vertex's position, already in normalized coordinates,
// and its color, which the fragment stage takes flat (its triangle's provoking vertex's).
layout(location = 0) in vec2 position;
layout(location = 1) in vec4 color;
layout(location = 0) flat out vec4 provoked;
void main() {
    provoked = color;
    gl_Position = vec4(position, 0.0, 1.0);
}
