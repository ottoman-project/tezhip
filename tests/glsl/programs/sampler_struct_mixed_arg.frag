// Structs holding samplers and plain members as parameters, passed on, from different array elements.
varying mediump vec4 v_coords;
struct T { mediump float scale; sampler2D tex; mediump vec2 offset; };
mediump vec4 sample_with(T t, sampler2D other) { return texture2D(t.tex, v_coords.xy * t.scale + t.offset) + texture2D(other, vec2(0.25)); }
mediump vec4 forward(T t) { return sample_with(t, t.tex); }
uniform T ts[2];
uniform sampler2D extra;
void main (void) { gl_FragColor = forward(ts[1]) + sample_with(ts[0], extra); }
