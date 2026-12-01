#version 450
layout(location=0) in vec3 position;
layout(location=1) in vec3 normal;
layout(location=2) in vec2 uv;
layout(set=1,binding=0,std140) uniform Scene {
    mat4 modelViewProjection;
    vec4 light;
    vec4 eye;
    mat4 shadowTransform;
    vec4 lighting;
    vec4 sunColor;
    vec4 hazeColor;
    vec4 maskUv;
} scene;
layout(location=0) out vec2 texcoord;
layout(location=1) out vec3 surfaceNormal;
layout(location=2) out float distanceAlongView;
layout(location=3) out vec3 toEye;
layout(location=4) flat out vec3 toLight;
layout(location=5) out vec3 shadowCoord;
layout(location=6) flat out float airless;
layout(location=7) flat out vec2 lightingParams;
layout(location=8) out vec3 localPos;
layout(location=9) flat out vec3 sunRgb;
layout(location=10) flat out vec3 hazeRgb;
layout(location=11) out vec2 maskTexcoord;
void main() {
    shadowCoord = (scene.shadowTransform * vec4(position, 1.0)).xyz;
    gl_Position = scene.modelViewProjection * vec4(position, 1.0);
    airless = scene.light.w;
    lightingParams = scene.lighting.xy;
    sunRgb = scene.sunColor.rgb;
    hazeRgb = scene.hazeColor.rgb;
    localPos = position;
    distanceAlongView = gl_Position.w;
    surfaceNormal = normal;
    toEye = scene.eye.xyz - position;
    toLight = scene.light.xyz;
    texcoord = uv;
    maskTexcoord = uv * scene.maskUv.xy + scene.maskUv.zw;
}
