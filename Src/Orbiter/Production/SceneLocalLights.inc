// Licensed under the MIT License
// Shared GLSL / Shader Model 3 lighting for camera-relative receiver geometry.
#ifdef ORBITER_LIGHTS_GLSL
#define float3 vec3
#define float4 vec4
#endif
struct SceneLamp {
    float4 positionRange, directionOuterCos, attenuationConeScale, diffuse, specular;
};
#ifdef ORBITER_LIGHTS_GLSL
layout(set=3, binding=1, std140) uniform LocalLighting { vec4 lampCount; SceneLamp lamps[7]; };
#else
float4 lampCount : register(c64);
SceneLamp lamps[7] : register(c65);
#endif

float3 LampLight(SceneLamp lamp, float3 toEye, float3 normal, float3 albedo, float3 gloss, float power) {
    float3 delta = lamp.positionRange.xyz + toEye;
    float d = max(length(delta), 0.001);
    if (d > lamp.positionRange.w) return float3(0,0,0);
    float3 direction = delta/d;
    float incidence = max(0.0, dot(normal, direction));
    float cone = 1.0;
    if (lamp.attenuationConeScale.w > 0.0)
        cone = clamp((-dot(direction,lamp.directionOuterCos.xyz)-lamp.directionOuterCos.w) *
                     lamp.attenuationConeScale.w, 0.0, 1.0);
    float attenuation = max(0.0001, dot(lamp.attenuationConeScale.xyz,float3(1,d,d*d)));
    float highlight = 0.0;
    if (incidence > 0.0 && power > 0.0)
        highlight = pow(max(0.0,dot(normalize(toEye),reflect(-direction,normal))), power);
    return (albedo*lamp.diffuse.rgb*incidence + gloss*lamp.specular.rgb*highlight) * (cone/attenuation);
}

float3 LitByVessels(float3 base, float3 toEye, float3 normal, float3 albedo, float3 gloss, float power) {
    if (lampCount.x < 0.5) return base;
    float3 added = float3(0,0,0);
    normal = normalize(normal);
    // Shader Model 3 requires statically addressed pixel constants.
#ifndef ORBITER_LIGHTS_GLSL
    [unroll]
#endif
    for (int i=0; i<7; ++i)
        if (i < int(lampCount.x)) added += LampLight(lamps[i], toEye, normal, albedo, gloss, power);
    if (dot(added,added) == 0.0) return base;
    // Apply the reference OpenGL highlight rolloff to the added radiance.
    // Invert it at the receiver's existing exposure to preserve its unlit colour.
    float3 luma = float3(0.2126,0.7152,0.0722);
    float3 radiance = base/max(0.001,1.3-dot(base,luma)) + added;
    return 1.3*radiance/(1.0+dot(radiance,luma));
}
#ifdef ORBITER_LIGHTS_GLSL
#undef float3
#undef float4
#endif
