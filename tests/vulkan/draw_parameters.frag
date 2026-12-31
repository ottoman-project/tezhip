#version 460
layout(location = 0) flat in uvec4 values;
layout(location = 0) out uvec4 color;
void main() { color = values; }
