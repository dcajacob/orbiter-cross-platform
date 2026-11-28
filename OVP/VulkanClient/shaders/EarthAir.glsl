// Earth-fixed positions in kilometres. Integrate the same density profile
// along surface and sky rays so both sides of the limb share one atmosphere.
layout(set=3,binding=0,std140) uniform Atmosphere {
    vec4 eyeRadius;
    vec4 sunlight;
    vec4 right, up, forward, clouds, cloudWindow, haze, fog, orbital, dayBase, dayHaze;
} air;
#include "OrbitalEarth.inc"
vec3 aerialColor(vec3 ray, float distanceKm, vec3 background) {
    if (air.sunlight.w == 0.0) return background;
    return earthAir(air.eyeRadius,air.sunlight.xyz,ray,distanceKm,background).rgb;
}
vec3 discHaze(vec3 ray, vec3 background) {
    vec4 h = earthDiscHaze(air.eyeRadius,air.sunlight.xyz,ray,air.haze,air.orbital.y);
    return mix(background,h.rgb,h.a);
}
