precision highp float;
struct Light { vec3 direction; vec3 color; float intensity; bool enabled; };
uniform Light lights[3];
uniform vec3 eye;
uniform float shininess;
varying vec3 v_normal;
varying vec3 v_position;
vec3 shade(Light light, vec3 n, vec3 v) {
    if (!light.enabled) return vec3(0.0);
    vec3 l = normalize(-light.direction);
    float diffuse = max(dot(n, l), 0.0);
    vec3 r = reflect(-l, n);
    float specular = pow(max(dot(r, v), 0.0), shininess);
    return light.color * light.intensity * (diffuse + specular);
}
void main() {
    vec3 n = normalize(v_normal);
    vec3 v = normalize(eye - v_position);
    vec3 total = vec3(0.0);
    for (int i = 0; i < 3; i++) { total += shade(lights[i], n, v); }
    gl_FragColor = vec4(clamp(total, 0.0, 1.0), 1.0);
}
