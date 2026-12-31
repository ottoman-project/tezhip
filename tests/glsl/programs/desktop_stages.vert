#version 150
// Several shaders of one stage (desktop GL): this one's main calls a function another vertex shader defines
// (desktop_stages_lib.vert), both declaring the uniform and struct they share; their macros and versions are their own.
struct Light { vec3 direction; float strength; };
uniform Light light;
uniform mat4 transform;
in vec4 position;
in vec3 normal;
out float v_shade;
float shade(vec3 n);
#define SCALE 2.0
void main() {
    v_shade = shade(normal) * SCALE;
    gl_Position = transform * position;
}
