#version 120
#extension GL_ARB_texture_rectangle : enable
uniform sampler2D tex; uniform sampler2DRect rect;
varying vec3 normal;
void main() {
    float fog = clamp((gl_Fog.end - gl_FogFragCoord) * gl_Fog.scale, 0.0, 1.0);
    vec4 c = gl_Color * texture2D(tex, gl_TexCoord[0].st) + gl_SecondaryColor + texture2D(tex, gl_TexCoord[3].st);
    gl_FragColor = vec4(mix(gl_Fog.color.rgb, c.rgb * abs(normal), fog), c.a);
}
