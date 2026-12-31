#version 450
#extension GL_EXT_shader_explicit_arithmetic_types_int64 : require
// tessellation_quads.tese's quads, tagged as they are when every 64-bit value
// tessellation_wide.tesc carried reads back whole (its last control point's and its patch's),
// else 0xbad.
layout(quads, equal_spacing, cw) in;
layout(location = 0) flat in uint ctag[];
layout(location = 1) flat in i64vec3 wtag[];
layout(location = 3) flat in uint after[];
layout(location = 4) patch in uint ptag;
layout(location = 5) patch in i64vec3 pwide;
layout(location = 0) flat out uint ftag;
layout(push_constant) uniform Push { float level; float scale; } push;
void main() {
    vec4 top = mix(gl_in[0].gl_Position, gl_in[1].gl_Position, gl_TessCoord.x);
    vec4 bottom = mix(gl_in[2].gl_Position, gl_in[3].gl_Position, gl_TessCoord.x);
    gl_Position = mix(top, bottom, gl_TessCoord.y);
    gl_Position.xy *= push.scale;
    int64_t t = int64_t(ctag[3]);
    int64_t p = int64_t(ptag);
    bool good = wtag[3] == i64vec3((t << 33) | 5l, -t - 0x100000000l, t * 0x100000001l) && after[3] == ctag[3] + 7u &&
        pwide == i64vec3(p << 31, -p, p * 0x10001l);
    ftag = good ? ptag + 1000u * ctag[3] : 0xbadu;
}
