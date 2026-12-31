#version 300 es
precision mediump float;
// The vertex stage's block defaults, so `Shared` matches (packing and matrix order are part of a block's match).
layout(std140, row_major) uniform;
uniform Shared {
    highp vec4 fog;                      // one precision in both stages
};
uniform Fragment {
    highp vec4 scale;
    bvec2 flags;
} fragment;
in vec4 v_color;
out vec4 color;
void main() {
    color = v_color * fragment.scale + (fragment.flags.y ? fog : vec4(0.0));
}
