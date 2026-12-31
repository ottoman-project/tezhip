#version 450
// The inputs as one block with its members' own locations and interpolation.
layout(location = 0) in Block {
    vec4 a;
    layout(location = 4) flat ivec2 ids;
    vec2 b;
    layout(location = 2) noperspective float c;
} block;
layout(location = 0) out vec4 color;
void main() { color = vec4(block.a.x, float(block.ids.x + block.ids.y), block.b.y, block.c); }
