#version 300 es
// GLSL ES 3.00's arrays: constructors, sizes from initializers, length(), assignment, comparison, constant arrays,
// arrays returned from functions and passed in, a ternary choosing an array, and arrays of outputs.
layout(location = 0) in vec4 position;
const float weights[3] = float[3](0.25, 0.5, 0.25);
out vec2 v_uv[2];
float[3] scaled(float[3] values, float by) {
    float[3] result = values;
    for (int i = 0; i < result.length(); ++i) result[i] *= by;
    return result;
}
void main() {
    float sizes[] = float[](1.0, 2.0, 3.0);
    float[3] copy = scaled(sizes, position.w);
    vec2 pairs[2] = vec2[2](position.xy, position.zw);
    bool same = copy == sizes;
    float sum = 0.0;
    for (int i = 0; i < copy.length(); ++i) sum += copy[i] * weights[i];
    v_uv = position.w > 0.0 ? pairs : vec2[2](vec2(0.0), vec2(1.0));
    v_uv[1] += vec2(same ? sum : -sum);
    gl_Position = position;
}
