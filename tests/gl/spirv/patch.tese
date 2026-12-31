#version 460 core
layout(quads, equal_spacing, ccw) in;
layout(location = 0) in vec3 passed[];
layout(location = 4) patch in vec4 share;
layout(location = 2) out Surface { vec3 color; float share; } surface;
void main() {
    vec2 t = gl_TessCoord.xy;
    gl_Position = mix(mix(gl_in[0].gl_Position, gl_in[1].gl_Position, t.x), mix(gl_in[2].gl_Position, gl_in[3].gl_Position, t.x), t.y);
    surface.color = mix(mix(passed[0], passed[1], t.x), mix(passed[2], passed[3], t.x), t.y);
    surface.share = share.w;
}
