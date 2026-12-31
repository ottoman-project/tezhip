#version 300 es
// GLSL ES 3.00's uniform blocks: a named instance, a nameless block whose members are global names, an array of
// blocks, row-major and column-major matrices (a block's default, a member's own, and a struct's inside a row-major
// member), arrays and bools in blocks, `layout(...) uniform;` defaults, and a block both stages declare.
layout(std140, row_major) uniform;
struct Light {
    vec3 direction;
    mat3 basis;
    bool enabled;
};
layout(std140) uniform Transform {
    mat4 model;                          // row-major (the default set above)
    layout(column_major) mat4 view;
    mat2x3 skew;                         // row-major: 2 rows of 16 bytes
    float weights[3];
} transform;
uniform Lights {
    Light lights[2];                     // their bases row-major
    layout(column_major) Light fill;
    uint count;
};
layout(column_major) uniform Material {
    vec4 tint;
    layout(row_major) mat3x2 uv_matrix;
} materials[2];
uniform Shared {
    highp vec4 fog;                      // one precision in both stages
};
layout(location = 0) in vec4 position;
out vec4 v_color;
void main() {
    vec4 world = transform.model * transform.view * position;
    vec3 shade = vec3(0.0);
    for (int i = 0; i < 2; ++i) {
        if (lights[i].enabled) shade += lights[i].basis * lights[i].direction;
    }
    shade += fill.basis * fill.direction * float(count);
    vec2 uv = materials[1].uv_matrix * vec3(position.xy, 1.0) + (transform.skew * vec2(transform.weights[2])).xy;
    v_color = vec4(shade, 1.0) * materials[0].tint + vec4(uv, 0.0, 0.0) + fog;
    gl_Position = world;
}
