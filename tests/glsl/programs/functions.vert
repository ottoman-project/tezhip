// Functions: inout and out parameters, overloads, arrays and structs passed and returned.
attribute vec4 position;
struct Pair { float a; vec2 b; };
varying vec4 v_color;
void grow(inout vec2 v, float by) { v *= by; }
void split(vec4 x, out vec2 low, out vec2 high) { low = x.xy; high = x.zw; }
float sum(float values[4]) { float s = 0.0; for (int i = 0; i < 4; i++) s += values[i]; return s; }
float twice(float x) { return x * 2.0; }
vec2 twice(vec2 x) { return x * 2.0; }
Pair make(float a) { return Pair(a, vec2(a, -a)); }
void main() {
    vec2 low; vec2 high;
    split(position, low, high);
    grow(low, 3.0);
    float values[4];
    values[0] = 1.0; values[1] = 2.0; values[2] = low.x; values[3] = high.y;
    Pair p = make(sum(values));
    grow(p.b, twice(0.5));
    v_color = vec4(twice(low), p.b);
    gl_Position = position;
}
