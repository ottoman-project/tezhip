// #pragma STDGL invariant(all) makes every vertex output invariant, matching the fragment's invariant varying
// (dEQP-GLES2 shaders.preprocessor.pragmas.pragma_vertex).
#pragma
#pragma STDGL invariant(all)
#pragma debug(off)
#pragma optimize(off)
attribute vec4 position;
varying float v_val;
void main() { v_val = 1.0; gl_Position = position; }
