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
layout(location=11) in vec2 maskTexcoord;
layout(set=2,binding=0) uniform sampler2D surfaceTile;
layout(set=2,binding=3) uniform sampler2D maskTile;
layout(location=0) out vec4 color;
void main() {
    vec4 mask = texture(maskTile, maskTexcoord);
    vec3 up = normalize(surfaceNormal);
    float day = max(0.0, dot(up, air.sunlight.xyz));
    vec3 rawAlbedo = texture(surfaceTile, texcoord).rgb;
    bool isEarth = abs(air.scatter.w - 80.0) < 0.05 && abs(air.scatter.z - 0.0331) < 0.0005;
    vec3 ground;
    if (isEarth) {
        ground = rawAlbedo * (0.012 + 0.988 * sqrt(day));
    } else {
        vec3 raw = rawAlbedo * (0.02 + day);
        ground = 1.3 * raw / (1.0 + dot(raw, vec3(0.2126, 0.7152, 0.0722)));
    }
    vec3 ray = -normalize(toEye);
    float rangeKm = length(toEye) * 0.001;
    float cloudTransmission = 1.0;
    if (air.clouds.w > 0.0) {
        vec3 groundPoint = air.eyeRadius.xyz + rangeKm * ray;
        float distanceToCloud = cloudRange(groundPoint, air.sunlight.xyz);
        if (distanceToCloud > 0.0 && day > 0.0)
            cloudTransmission -= air.clouds.w * cloudDensity(groundPoint + distanceToCloud * air.sunlight.xyz);
    }
    ground *= cloudTransmission;
    vec3 rawGlint = vec3(0.0);
    vec3 glint = vec3(0.0);
    float water = 1.0 - mask.a;
    if (air.surfaceFlags.y > 0.5 && water > 0.0 && day > 0.0) {
        vec3 view = normalize(toEye);
        float nDotV = dot(up, view);
        if (nDotV > 0.0) {
            vec3 halfVec = normalize(view + air.sunlight.xyz);
            float nDotH = dot(up, halfVec);
            if (nDotH >= 0.7) {
                float variance = air.surfaceFlags.z > 0.0 ? air.surfaceFlags.z : 0.030;
                float cos2 = nDotH * nDotH;
                float tan2 = max(0.0, 1.0 / cos2 - 1.0);
                float dist = exp(-tan2 / variance) / (3.14159265 * variance * cos2 * cos2);
                float fresnel = 0.0204 + 0.9796 * pow(clamp(1.0 - dot(view, halfVec), 0.0, 1.0), 5.0);
                float lMask = day + sqrt(variance + (1.0 - variance) * day * day);
                float vMask = nDotV + sqrt(variance + (1.0 - variance) * nDotV * nDotV);
                float refl = dist * fresnel * day / (lMask * vMask);
                vec3 sunTint = exp(-vec3(0.026, 0.055, 0.105) / (day + 0.055));
                rawGlint = water * refl * smoothstep(0.0, 0.012, day) * sunTint * cloudTransmission;
                glint = 1.3 * rawGlint / (1.0 + dot(rawGlint, vec3(0.2126, 0.7152, 0.0722)));
            }
        }
    }
    vec3 cityLights = vec3(0.0);
    if (air.surfaceFlags.x > 0.0) {
        float night = smoothstep(0.10, -0.05, dot(up, air.sunlight.xyz));
        cityLights = mask.rgb * night * air.surfaceFlags.x * mix(1.0, cloudTransmission, 0.5);
    }
    ground += glint + cityLights;
    vec3 orbitalGround = vec3(0);
    if (air.orbital.x > 0.0) {
        orbitalGround = earthGroundLit(rawAlbedo * cloudTransmission, rawGlint + cityLights,
                                       surfaceNormal, air.sunlight.xyz,
                                       air.fog, rangeKm * dot(ray, air.forward.xyz));
    }
    ground = LitByVessels(ground, toEye, surfaceNormal, rawAlbedo, vec3(0), 0);
    vec3 lit = vec3(0);
    if (air.orbital.x < 1.0) lit = cloudView(ray, rangeKm, aerialColor(ray, rangeKm, ground));
    if (air.orbital.x > 0.0) {
        orbitalGround = LitByVessels(orbitalGround, toEye, surfaceNormal, rawAlbedo, vec3(0), 0);
        lit = mix(lit, discHaze(ray, orbitalClouds(ray, rangeKm, orbitalGround)), air.orbital.x);
    }
    lit += air.distantBg.rgb;
    color = vec4(lit, 1.0);
}
