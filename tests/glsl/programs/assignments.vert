// Assignments: swizzle writes, compound operators on swizzles, elements and members, increments, commas,
// and global initializers.
attribute vec4 position;
varying vec4 v_color;
const float scale = 2.0 * 3.0;
vec3 offset = vec3(1.0, 2.0, scale);
struct S { vec2 v; float a[2]; };
void main() {
    vec4 p = position;
    p.xz = p.zx;
    p.yw *= 2.0;
    p.x += offset.z;
    S s;
    s.v = p.xy;
    s.a[0] = 1.0;
    s.a[1] = s.a[0]++;
    s.v.y -= --s.a[1];
    float k = (p.x += 1.0, p.y * 2.0);
    v_color = vec4(s.v, s.a[0] + k, offset.x++);
    gl_Position = p;
}
