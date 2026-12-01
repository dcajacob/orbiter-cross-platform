// Body-fixed positions in kilometres. Integrate the same density profile
// along surface and sky rays so both sides of the limb share one atmosphere.
layout(set=3,binding=0,std140) uniform Atmosphere {
    vec4 eyeRadius;
    vec4 sunlight;
    vec4 right, up, forward, clouds, cloudWindow, haze, fog, orbital, dayBase, dayHaze;
    vec4 scatter;  // rgb = extinction per km at sea level, w = topKm
    vec4 airColor; // rgb = body atm color0, w = scaleHeightKm
    vec4 distantBg; // rgb = foreground daytime sky veil for distant bodies
    vec4 surfaceFlags; // x = nightLightBrt (0 if disabled), y = waterReflect (0 or 1)
} air;
#include "OrbitalEarth.inc"

vec4 planetAirRaw(vec4 eye, vec3 sun, vec3 ray, float distanceKm, vec3 background) {
    if (air.scatter.w <= 0.0) return vec4(background, 0.0);
    // Keep Earth's calibrated earthAir curve exact.
    if (abs(air.scatter.w - 80.0) < 0.05 && abs(air.scatter.z - 0.0331) < 0.0005)
        return earthAir(eye, sun, ray, distanceKm, background);
    float b = dot(eye.xyz, ray);
    float impact = length(cross(eye.xyz, ray));
    float top = eye.w + air.scatter.w;
    if (impact >= top) return vec4(background, 0.0);
    float chord = sqrt((top - impact) * (top + impact));
    float start = max(0.0, -b - chord);
    float finish = min(distanceKm, -b + chord);
    if (finish <= start) return vec4(background, 0.0);
    float stepKm = (finish - start) / 8.0;
    float hScale = max(1.0, air.airColor.w);
    float dustScale = max(0.5, 0.25 * hScale);
    vec3 transmission = vec3(1.0), scatterSum = vec3(0.0);
    for (int i = 0; i < 8; ++i) {
        vec3 p = eye.xyz + ray * (start + (float(i) + 0.5) * stepKm);
        float h = max(0.0, length(p) - eye.w);
        float day = smoothstep(-0.09, 0.10, dot(normalize(p), sun) + sqrt(2.0 * h / eye.w));
        vec3 depth = air.scatter.rgb * exp(-h / hScale) + 0.35 * air.scatter.rgb * exp(-h / dustScale);
        vec3 atten = exp(-depth * stepKm);
        scatterSum += transmission * (1.0 - atten) * day;
        transmission *= atten;
    }
    float mu = dot(ray, sun);
    return vec4(background * transmission + scatterSum * 0.77 * (0.78 + 0.22 * mu * mu),
                1.0 - min(transmission.x, min(transmission.y, transmission.z)));
}

vec3 aerialColor(vec3 ray, float distanceKm, vec3 background) {
    if (air.sunlight.w == 0.0) return background;
    return planetAirRaw(air.eyeRadius, air.sunlight.xyz, ray, distanceKm, background).rgb;
}
vec3 discHaze(vec3 ray, vec3 background) {
    vec4 h = earthDiscHaze(air.eyeRadius, air.sunlight.xyz, ray, air.haze, air.orbital.y);
    return mix(background, h.rgb, h.a);
}
vec4 planetLimb(vec3 ray) {
    if (abs(air.scatter.w - 80.0) < 0.05 && abs(air.scatter.z - 0.0331) < 0.0005)
        return earthLimb(air.eyeRadius, air.sunlight.xyz, ray, air.haze, air.orbital.y);
    vec4 sky = planetAirRaw(air.eyeRadius, air.sunlight.xyz, ray, 1e10, vec3(0.0));
    float height = length(cross(air.eyeRadius.xyz, ray)) - air.eyeRadius.w;
    float transition = smoothstep(0.0, max(4.0, air.scatter.w * 0.2), height);
    vec4 rim = earthDiscHaze(air.eyeRadius, air.sunlight.xyz, ray, air.haze, air.orbital.y);
    return mix(vec4(rim.rgb * rim.a, rim.a), sky, transition);
}
