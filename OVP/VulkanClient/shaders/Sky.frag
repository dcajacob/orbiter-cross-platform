#version 450
#extension GL_GOOGLE_include_directive : require
#include "EarthAir.glsl"
#define CLOUD_SLOT 0
#include "CloudView.glsl"
layout(location=0) in vec2 screen;
layout(location=0) out vec4 color;
void main() {
    vec3 ray = normalize(air.forward.xyz + screen.x*air.right.xyz + screen.y*air.up.xyz);
    vec3 sky = vec3(0);
    if (air.orbital.x < 1.0) {
        sky = aerialColor(ray,1e10,vec3(0));
        sky = mix(sky,earthDaySky(sky,air.dayBase,air.dayHaze),air.dayBase.a);
        sky = cloudView(ray,1e10,sky);
    }
    if (air.orbital.x > 0.0 && dot(air.eyeRadius.xyz,ray)<0.0) {
        vec3 edge = vec3(0);
        if (air.haze.w>0.0)
            edge = earthLimb(air.eyeRadius,air.sunlight.xyz,ray,air.haze,air.orbital.y).rgb;
        vec3 clouds = orbitalClouds(ray,1e10,edge);
        // Clouds above the solid horizon are veiled by the same radial column.
        if (cloudRange(air.eyeRadius.xyz,ray)>0.0 && air.haze.w>0.0) {
            float h = length(cross(air.eyeRadius.xyz,ray))-air.eyeRadius.w;
            clouds = mix(discHaze(ray,clouds),edge,smoothstep(0.0,air.clouds.x,h));
        }
        sky = mix(sky,clouds,air.orbital.x);
    }
    if (dot(air.eyeRadius.xyz,ray)>=0.0) sky *= 1.0-air.orbital.x;
    color = vec4(sky,1);
}
