#version 450
// The tile's vertex stage with its texture coordinates through GLSL's refract(), for the
// tile scene's pixel check. Each vertex refracts a direction made from its position through
// a tilted normal, as a vector and lane by lane as scalars, and compares the results with
// Vulkan's formula written out: k = 1 - eta²(1 - dot(N, I)²), the result 0 when k < 0, else
// eta·I - (eta·dot(N, I) + sqrt(k))·N. A grazing direction with eta 1.5 must refract to 0
// (total internal reflection). Any difference, scaled by 1,000, moves the texture
// coordinates by whole texels; the inputs depend on the vertex, so nothing folds away.
layout(location=0) in vec2 position;
layout(location=0) out vec2 uv;
vec3 written_out(vec3 i, vec3 n, float eta) {
    float d = dot(n, i);
    float k = 1.0 - eta * eta * (1.0 - d * d);
    return k < 0.0 ? vec3(0.0) : eta * i - (eta * d + sqrt(k)) * n;
}
void main() {
    vec3 i = normalize(vec3(position * 0.5, -2.0));
    vec3 n = normalize(vec3(0.3, -0.2 + position.y * 0.01, 1.0));
    float eta = 0.75 + position.x * 0.01;
    vec3 error = refract(i, n, eta) - written_out(i, n, eta);
    // Scalars: a unit "direction" of -1 against a normal of 1, refracted lane by lane.
    float scalar = refract(-0.6 - position.x * 0.1, 1.0, 0.8) - written_out(vec3(-0.6 - position.x * 0.1, 0.0, 0.0), vec3(1.0, 0.0, 0.0), 0.8).x;
    // Grazing: nearly perpendicular to the normal, so k < 0 at eta 1.5.
    vec3 grazing = normalize(vec3(1.0, position.y * 0.01, -0.05));
    vec3 reflected = refract(grazing, vec3(0.0, 0.0, 1.0), 1.5);
    gl_Position = vec4(position, 0.0, 1.0);
    uv = position * 0.5 + 0.5 + (error.xy + error.z + scalar + reflected.xy + reflected.z) * 1000.0;
}
