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
    float cloudTransmission = 1.0;
    if (air.clouds.w > 0.0) {
        vec3 groundPoint = air.eyeRadius.xyz + rangeKm*ray;
        float distanceToCloud = cloudRange(groundPoint, air.sunlight.xyz);
        if (distanceToCloud > 0.0 && day > 0.0)
            cloudTransmission -= air.clouds.w * cloudDensity(groundPoint + distanceToCloud*air.sunlight.xyz);
    }
    ground *= cloudTransmission;
    vec3 orbitalGround = vec3(0);
    if (air.orbital.x > 0.0)
        orbitalGround = earthGround(texture(surfaceTile,texcoord).rgb*cloudTransmission,surfaceNormal,air.sunlight.xyz,
                                    air.fog,rangeKm*dot(ray,air.forward.xyz));
    ground = LitByVessels(ground, toEye, surfaceNormal, texture(surfaceTile,texcoord).rgb, vec3(0), 0);
    vec3 lit = vec3(0);
    if (air.orbital.x < 1.0) lit = cloudView(ray, rangeKm, aerialColor(ray,rangeKm,ground));
    if (air.orbital.x > 0.0) {
        orbitalGround = LitByVessels(orbitalGround,toEye,surfaceNormal,texture(surfaceTile,texcoord).rgb,vec3(0),0);
        lit = mix(lit,discHaze(ray,orbitalClouds(ray,rangeKm,orbitalGround)),air.orbital.x);
    }
    lit += air.distantBg.rgb;
    color = vec4(lit,1.0);
}
