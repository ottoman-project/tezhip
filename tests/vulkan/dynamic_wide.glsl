// tests/vulkan/dynamic_wide.c's set: eight dynamic uniform buffers (bindings 0-7), an array of
// two dynamic storage buffers (binding 8) and two more (bindings 9, 10): twelve offsets in one set.
layout(set = 0, binding = 0) uniform U0 { uint v; } u0;
layout(set = 0, binding = 1) uniform U1 { uint v; } u1;
layout(set = 0, binding = 2) uniform U2 { uint v; } u2;
layout(set = 0, binding = 3) uniform U3 { uint v; } u3;
layout(set = 0, binding = 4) uniform U4 { uint v; } u4;
layout(set = 0, binding = 5) uniform U5 { uint v; } u5;
layout(set = 0, binding = 6) uniform U6 { uint v; } u6;
layout(set = 0, binding = 7) uniform U7 { uint v; } u7;
layout(set = 0, binding = 8) buffer Pair { uint v[4]; } pair[2];
layout(set = 0, binding = 9) buffer S9 { uint v[4]; } s9;
layout(set = 0, binding = 10) buffer S10 { uint v[4]; } s10;

// Each uniform value into the storage buffers, and a sum and marker after them. A macro, not a
// function: MoltenVK 1.4.1's MSL cannot pass the array of storage buffers to one.
#define COPY_ALL(marker) \
    pair[0].v[0] = u0.v; pair[0].v[1] = u1.v; pair[0].v[2] = u2.v; pair[0].v[3] = u3.v; \
    pair[1].v[0] = u4.v; pair[1].v[1] = u5.v; pair[1].v[2] = u6.v; pair[1].v[3] = u7.v; \
    s9.v[0] = u0.v + u1.v + u2.v + u3.v + u4.v + u5.v + u6.v + u7.v; \
    s10.v[0] = (marker)
