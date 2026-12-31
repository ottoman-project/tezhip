#version 450
// The tile's fragment stage behind Vulkan specialization constants whose defaults are
// wrong. The scene client, run with TEZHIP_SPECIALIZE=1, sets invert to false, gain to 1 and
// scale to 2, and leaves shift at its default 3; folded, an OpSpecConstantOp of shift and
// scale, is then 0 and the colour is the tile's exactly. Unapplied data, a lost default or a
// wrong fold changes every pixel.
layout(constant_id = 0) const bool invert = true;
layout(constant_id = 1) const float gain = 0.5;
layout(constant_id = 2) const int shift = 3;
layout(constant_id = 3) const int scale = 7;
const int folded = shift * scale - 6;
layout(set=0, binding=0) uniform sampler2D tile;
layout(location=0) in vec2 uv;
layout(location=0) out vec4 color;
void main() {
    vec4 c = texture(tile, uv);
    if (invert) c = vec4(1.0) - c;
    color = c * gain + vec4(float(folded) / 255.0);
}
