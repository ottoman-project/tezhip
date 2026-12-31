#version 110
varying vec3 normal;
void main() {
    vec3 n = normalize(gl_NormalMatrix * gl_Normal);
    vec4 eye = gl_ModelViewMatrix * gl_Vertex;
    vec4 color = gl_FrontLightModelProduct.sceneColor;
    for (int i = 0; i < 2; i++) {
        vec3 l = normalize(gl_LightSource[i].position.xyz - eye.xyz);
        color += gl_FrontLightProduct[i].ambient + gl_FrontLightProduct[i].diffuse * max(dot(n, l), 0.0);
        color += gl_FrontMaterial.specular * gl_LightSource[i].specular * pow(max(dot(n, normalize(gl_LightSource[i].halfVector.xyz)), 0.0), gl_FrontMaterial.shininess);
    }
    gl_FrontColor = color; gl_BackColor = color * 0.5;
    gl_FrontSecondaryColor = gl_SecondaryColor;
    gl_TexCoord[0] = gl_TextureMatrix[0] * gl_MultiTexCoord0;
    gl_TexCoord[1].s = dot(eye, gl_EyePlaneS[1]);
    gl_FogFragCoord = -eye.z;
    normal = n;
    gl_Position = ftransform();
}
