// Integers and booleans: arithmetic, division, comparisons, conversions both ways, bvec from vec.
attribute vec4 position;
uniform ivec3 counts;
uniform bvec2 switches;
varying vec4 v_color;
void main() {
    ivec3 c = counts * 2 + ivec3(1) - counts / ivec3(2, 3, 4);
    int n = c.x * c.y / (c.z > 1 ? c.z : 1);
    n = -n + int(position.x * 4.0);
    bool even = n / 2 * 2 == n;
    bvec2 any_on = bvec2(position.xy);
    float f = float(n) + float(even) + float(switches.x && !switches.y) + float(any_on.y);
    v_color = vec4(f, float(c.y), float(ivec2(position.zw).x), float(bool(n)));
    gl_Position = position;
}
