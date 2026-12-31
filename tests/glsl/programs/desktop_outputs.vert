#version 150
// Desktop GLSL's builtin outputs and inputs lowered: gl_ClipDistance (the enabled distances reaching the target, a
// `clip` variant), gl_PrimitiveID, gl_FragData's elements (a `colors` variant, four draw buffers).
in vec4 position;
uniform vec4 planes[3];
out float gl_ClipDistance[3];
void main() {
    for (int i = 0; i < 3; ++i) gl_ClipDistance[i] = dot(position, planes[i]);
    gl_Position = position;
}
