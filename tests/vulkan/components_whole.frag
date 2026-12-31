#version 450
// tests/vulkan/varying_widths.c with components.vert: as components.frag, but reading location 0's
// two packed floats as one vec2 (Vulkan matches them by component; MoltenVK 1.4.1 refuses to link
// them, so only Tezhip Metal runs this one).
layout(location = 0) in vec2 xy;
layout(location = 1, component = 0) flat in int b;
layout(location = 1, component = 1) flat in int other;
layout(location = 2) in float c;
layout(location = 0, component = 0) out vec2 rg;
layout(location = 0, component = 2) out float blue;
layout(location = 0, component = 3) out float alpha;
void main() {
    rg = xy;
    blue = float(b + other - 99) / 255.0;
    alpha = c;
}
