#version 150 compatibility
void main() {
    vec4 c = vec4(float(gl_PrimitiveID), gl_FragCoord.xy, 1.0);
    gl_FragData[0] = c;
    gl_FragData[1] = c.yxzw;
    gl_FragData[3] = vec4(1.0);
}
