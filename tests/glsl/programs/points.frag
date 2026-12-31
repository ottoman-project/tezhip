precision mediump float;
uniform vec2 viewport;
void main() {
    vec2 centered = gl_PointCoord - vec2(0.5);
    if (dot(centered, centered) > 0.25) discard;
    gl_FragColor = vec4(gl_FragCoord.xy / viewport, gl_FrontFacing ? 1.0 : 0.0, gl_DepthRange.far - gl_DepthRange.near);
}
