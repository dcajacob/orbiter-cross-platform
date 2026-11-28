#version 330 core
#include OrbitalEarth.inc
uniform vec4 eye, haze;
uniform vec3 sun, cameraRight, cameraUp, cameraForward;
uniform float extent, weight;
in vec2 screen;
out vec4 color;
void main() {
    vec3 ray = normalize(cameraForward + screen.x*cameraRight + screen.y*cameraUp);
    float h = length(cross(eye.xyz,ray))-eye.w;
    if (dot(ray,eye.xyz)>=0.0 || h < -2.0 || h>=80.0) discard;
    vec4 limb = earthLimb(eye,sun,ray,haze,extent);
    color = vec4(limb.rgb/max(0.00001,limb.a),limb.a*weight);
}
