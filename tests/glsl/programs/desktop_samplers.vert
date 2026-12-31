#version 150
// Desktop GLSL's sampler kinds lowered: 1D and 1D arrays, rectangles, buffers and multisample textures (sizes and
// fetches without levels, a sample index), shadows of each dimension, and the deprecated functions (their shadow
// forms' vec4).
in vec4 position;
uniform sampler1D line;
uniform isampler1DArray lines;
uniform samplerBuffer values;
uniform usampler2DMS samples;
uniform sampler1DShadow line_depth;
out vec4 v_value;
void main() {
    vec4 v = texture(line, position.x) + textureLod(line, position.y, 1.0) + textureProj(line, position) + textureProj(line, position.xy);
    v += vec4(texelFetch(lines, ivec2(3, 1), 0)) + texelFetch(values, 7) + vec4(texelFetch(samples, ivec2(1, 2), 3));
    v += vec4(textureSize(line, 0), textureSize(lines, 0), textureSize(values)) + vec4(textureSize(samples), 0.0, 0.0);
    v += vec4(texture(line_depth, position.xyz)) + vec4(textureProj(line_depth, position)) + texture1D(line, position.z);
    v_value = v;
    gl_Position = position;
}
