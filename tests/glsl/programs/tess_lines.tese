#version 320 es
layout(isolines) in;
layout(equal_spacing) in;
out vec2 place;
void main() {
    place = gl_TessCoord.xy;
    gl_Position = mix(mix(gl_in[0].gl_Position, gl_in[1].gl_Position, place.x), mix(gl_in[2].gl_Position, gl_in[3].gl_Position, place.x), place.y);
}
