#version 450
#extension GL_GOOGLE_include_directive : require
#define ORBITER_LIGHTS_GLSL
#include "SceneLocalLights.inc"
#include "EarthAir.glsl"
#define CLOUD_SLOT 1
#include "CloudView.glsl"
layout(location=0) in vec2 texcoord;
layout(location=1) in vec3 surfaceNormal;
layout(location=3) in vec3 toEye;
layout(set=2,binding=0) uniform sampler2D surfaceTile;
layout(location=0) out vec4 color;
void main() {
    float day = max(0.0, dot(normalize(surfaceNormal),air.sunlight.xyz));
    vec3 ground = texture(surfaceTile,texcoord).rgb * (0.012+0.988*sqrt(day));
    vec3 ray = -normalize(toEye);
    float rangeKm = length(toEye)*0.001;
    if (air.clouds.w > 0.0) {
        vec3 groundPoint = air.eyeRadius.xyz + rangeKm*ray;
        float distanceToCloud = cloudRange(groundPoint, air.sunlight.xyz);
        if (distanceToCloud > 0.0 && day > 0.0)
            ground *= 1.0 - air.clouds.w * cloudDensity(groundPoint + distanceToCloud*air.sunlight.xyz);
    }
    ground = LitByVessels(ground, toEye, surfaceNormal, texture(surfaceTile,texcoord).rgb, vec3(0), 0);
    color = vec4(cloudView(ray, rangeKm, aerialColor(ray,rangeKm,ground)),1.0);
}
