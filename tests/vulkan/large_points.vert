#version 450
// tests/vulkan/large_points.c's vertex stage: a point at the attribute's position (x, y), as wide
// as its z.
layout(location = 0) in vec4 point;
void main() {
    gl_Position = vec4(point.xy, 0.0, 1.0);
    gl_PointSize = point.z;
}
