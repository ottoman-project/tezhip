#version 450
// The block's members as separate inputs at their locations.
layout(location = 0) in vec4 a;
layout(location = 4) flat in ivec2 ids;
layout(location = 5) in vec2 b;
layout(location = 2) noperspective in float c;
layout(location = 0) out vec4 color;
void main() { color = vec4(a.x, float(ids.x + ids.y), b.y, c); }
