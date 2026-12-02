#version 450
#extension GL_GOOGLE_include_directive : require
#define ORBITER_LIGHTS_GLSL
#include "SceneLocalLights.inc"
layout(location=0) in vec2 texcoord;
layout(location=1) in vec3 surfaceNormal;
layout(location=2) in float distanceAlongView;
layout(location=3) in vec3 toEye;
layout(location=4) flat in vec3 toLight;
layout(set=2,binding=0) uniform sampler2D skin;
layout(set=2,binding=1) uniform sampler2D flightdeckFinish;
layout(set=3,binding=0,std140) uniform Material {
    vec4 diffuse;
    vec4 emission;
    vec4 ambient;
    vec4 specular;
} material;
layout(location=0) out vec4 color;
layout(location=6) flat in float airless;
layout(location=7) flat in vec2 lightingParams;
layout(location=9) flat in vec3 sunRgb;
layout(location=10) flat in vec3 hazeRgb;
void main() {
    vec4 texel = texture(skin, texcoord);
    // Live MFD surfaces already contain the instrument color. The HUD uses
    // black as its transparent background on the combiner glass.
    float cockpit = material.ambient.w;
    if (cockpit < -1.5) {
        color = vec4(texel.rgb, 1.0);
        return;
    }
    if (cockpit < -0.5) {
        color = vec4(texel.rgb, 1.0);
        return;
    }
    float alpha = texel.a * material.diffuse.a;
    if (cockpit == 2.0) {
        color = vec4(material.diffuse.rgb, alpha);
        return;
    }
    if (alpha < 0.01) discard;
    if (cockpit > 5.5) {
        vec3 n = normalize(surfaceNormal);
        vec3 raw = texel.rgb * material.diffuse.rgb * (lightingParams.y + max(dot(n, toLight), 0.0) * sunRgb);
        float luma = dot(raw, vec3(0.2126, 0.7152, 0.0722));
        color = vec4(1.3 * raw / (1.0 + luma), alpha);
        return;
    }
    float sunVis = clamp(lightingParams.x, 0.0, 1.0);
    float ambFill = cockpit > 0.5 ? max(lightingParams.y, 0.22 * sunVis) : lightingParams.y;
    float directGain = cockpit > 0.5 ? 0.55 : 0.85;
    vec3 directLight = directGain * sunVis * sunRgb;
    vec3 lit;
    if (material.emission.a == 0.0) {
        vec3 n = normalize(surfaceNormal);
        float incidence = max(dot(n, toLight), 0.0);
        vec3 lamp = texel.rgb;
        if (cockpit == 3.0 || cockpit == 5.0) {
            float ink = max(max(texel.r, texel.g), texel.b);
            lamp *= mix(0.04, 1.0, smoothstep(0.4, 0.75, ink));
        }
        lit = texel.rgb * (ambFill * material.ambient.rgb + incidence * material.diffuse.rgb * directLight)
            + material.emission.rgb * lamp;
        if (incidence > 0.0 && sunVis > 0.0 && material.specular.w > 0.0) {
            float highlight = max(dot(reflect(-toLight, n), normalize(toEye)), 0.0);
            float power = material.specular.w;
            vec3 reflectance = material.specular.rgb;
            if (cockpit >= 4.0) {
                vec4 finish = texture(flightdeckFinish, texcoord);
                power = clamp(2.0 / max(0.002, pow(finish.b, 4.0)) - 2.0, 1.0, 256.0);
                reflectance = mix(reflectance, texel.rgb, finish.a);
            }
            lit += reflectance * pow(highlight, power) * directLight;
        }
        if (cockpit > 0.5) {
            float luma = dot(lit, vec3(0.2126, 0.7152, 0.0722));
            lit *= 1.15 / (1.0 + luma);
        }
    } else {
        float haze = (1.0-airless) * smoothstep(4000.0, 65000.0, distanceAlongView);
        vec3 illumination = vec3(ambFill) + max(dot(normalize(surfaceNormal), toLight), 0.0) * directLight;
        lit = texel.rgb * material.diffuse.rgb * illumination;
        if (material.emission.a == 1.0) lit = mix(lit, hazeRgb, haze);
        if (material.emission.a == 2.0) alpha *= 1.0 - haze;
    }
    if (material.emission.a < 1.5)
        lit = LitByVessels(lit, toEye, surfaceNormal, texel.rgb*material.diffuse.rgb,
                           material.specular.rgb, material.specular.w);
    color = vec4(lit, alpha);
}
