#version 130
struct Light { vec3 direction; float strength; };
uniform Light light;
#define SCALE 0.5
float shade(vec3 n) { return max(dot(normalize(n), -light.direction), 0) * light.strength * SCALE; }
