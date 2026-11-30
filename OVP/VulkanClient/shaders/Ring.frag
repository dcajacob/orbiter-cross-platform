#version 450
layout(location=0) in vec2 texcoord;
layout(location=1) in vec3 surfaceNormal;
layout(location=2) in float distanceAlongView;
layout(location=3) in vec3 toEye;
layout(location=4) flat in vec3 toLight;
layout(location=5) in vec3 shadowCoord;
layout(location=6) flat in float airless;
layout(location=7) flat in vec2 lightingParams;
layout(location=8) in vec3 localPos;
layout(set=2,binding=0) uniform sampler2D ringTex;
layout(set=3,binding=0,std140) uniform Material {
    vec4 diffuse;
    vec4 emission;
    vec4 ambient;
    vec4 specular;
} material;
layout(location=0) out vec4 color;
void main() {
    vec4 c = texture(ringTex, texcoord);
    if (c.a < 0.01) discard;
    vec3 sunDir = normalize(toLight);
    float t = dot(localPos, sunDir);
    float shadow = 1.0;
    if (t < 0.0) {
        float d2 = max(0.0, dot(localPos, localPos) - t * t);
        shadow = smoothstep(0.985, 1.015, sqrt(d2));
    }
    float amb = clamp(material.ambient.r, 0.04, 0.5);
    color = vec4(c.rgb * mix(amb, 1.0, shadow), c.a);
}
