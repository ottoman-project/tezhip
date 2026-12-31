#version 130
// Desktop GLSL 1.30's implicit conversions lowered: int and uint operands, initializers, arguments (an exact overload
// first, then through conversions), an out argument converted back, returns, struct and array constructors; the
// deprecated attribute and varying; noperspective.
attribute vec4 position;
in ivec2 cell;
uniform int count;
uniform uint level;
varying vec2 v_uv;
noperspective out float v_depth;
struct Sample { float weight; vec2 offset; };
float halve(float x) { return x / 2; }
float pick(int x) { return 1.0; }
float pick(float x) { return 2.0; }
float as_float(int x) { return x; }
void count_into(out int n) { n = count * 2; }
void main() {
    float f = count;
    vec2 v = cell;
    v *= level;
    f += cell.x;
    float written;
    count_into(written);
    Sample s = Sample(1, ivec2(2, 3));
    float weights[3] = float[3](1, level, 3);
    float chosen = f > 2 ? f : count;
    v_uv = v + s.offset * s.weight + vec2(halve(count), pick(1) + pick(1.0)) + max(1, f) * weights[1];
    v_depth = as_float(count) + written + chosen + pow(2, f);
    gl_Position = position + vec4(v, f, 0);
}
