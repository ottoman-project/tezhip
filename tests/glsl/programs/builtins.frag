// Every common function, with vector and scalar arguments where GLSL ES has both.
precision highp float;
varying vec4 v_a;
varying vec4 v_b;
void main() {
    vec4 a = v_a; vec4 b = v_b;
    vec4 r = radians(a) + degrees(b) + sin(a) + cos(b) + tan(a) + asin(a * 0.1) + acos(b * 0.1) + atan(a, b) + atan(a);
    r += pow(abs(a), b) + exp(a) + log(abs(a) + 1.0) + exp2(b) + log2(abs(b) + 1.0) + sqrt(abs(a)) + inversesqrt(abs(b) + 1.0);
    r += abs(a) + sign(b) + floor(a) + ceil(b) + fract(a) + mod(a, b + 1.0) + mod(a, 2.0) + min(a, b) + min(a, 0.5) + max(a, b) + max(b, 0.5);
    r += clamp(a, b, b + 1.0) + clamp(a, 0.0, 1.0) + mix(a, b, 0.25) + mix(a, b, b) + step(a, b) + step(0.5, b);
    r += smoothstep(a, b + 1.0, b) + smoothstep(0.0, 1.0, a);
    float s = length(a) + distance(a, b) + dot(a, b) + length(a.x) + dot(a.y, b.y);
    vec3 c = cross(a.xyz, b.xyz) + faceforward(a.xyz, b.xyz, a.zyx) + reflect(a.xyz, b.xyz) + refract(a.xyz, b.xyz, 0.5);
    bvec4 lt = lessThan(a, b); bvec4 le = lessThanEqual(a, b); bvec4 gt = greaterThan(a, b); bvec4 ge = greaterThanEqual(a, b);
    bvec4 eq = equal(a, b); bvec4 ne = notEqual(a, b);
    bool any_all = any(lt) || all(not(le)) || any(equal(gt, ge)) || all(notEqual(eq, ne));
    ivec2 i = ivec2(a.xy * 10.0);
    bvec2 ib = lessThan(i, ivec2(3)) ;
    gl_FragColor = r + vec4(c, s) + vec4(any_all ? 1.0 : 0.0) + vec4(ib.x ? 1.0 : 0.0);
}
