// Points: a size from an attribute.
attribute vec4 position;
attribute float size;
void main() { gl_PointSize = size; gl_Position = position; }
