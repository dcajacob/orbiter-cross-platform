// Object lighting from OVP VPlanetAtmo.cpp, LGPL v3.
// Copyright (C) 2006-2026 Martin Schweiger and 2010-2022 Jarmo Nikkanen.
#pragma once
#include "TerrainProfile.h"

namespace orbiter::vulkan {

struct VesselAtmosphere {
    Vector direct, ambient;
    Vector transmission{1, 1, 1}, inscatter;
};

enum class AirSampling { Object, SkyShader };

inline Vector AirTransmission(const TerrainProfile::Constants& c, double r, double outward,
                          double distance, double scale = 1., AirSampling sampling = AirSampling::Object)
{
    const double base = c[3][0];
    const Vector rayWave(c[0][0], c[0][1], c[0][2]), mieWave(c[1][0], c[1][1], c[1][2]);
    constexpr double objectNodes[] = {.0254465, .1292345, .2970775, .5, .7029225, .8707655, .9745535};
    constexpr double objectWeights[] = {.129485, .279705, .381830, .417959, .381830, .279705, .129485};
    // Scatter.hlsl::Gauss7 uses equidistant abscissae, unlike the CPU
    // object-lighting integral in vPlanet::Gauss7.
    constexpr double skyNodes[] = {.0714, .21428, .35714, .5, .64285, .78571, .92857};
    constexpr double skyWeights[] = {.1295, .27971, .38183, .41796, .38183, .27971, .1295};
    const auto* nodes = sampling == AirSampling::SkyShader ? skyNodes : objectNodes;
    const auto* weights = sampling == AirSampling::SkyShader ? skyWeights : objectWeights;
    double ray = 0, mie = 0;
    for (unsigned i = 0; i < 7; ++i) {
        const double d = nodes[i] * distance;
        const double altitude = std::sqrt(std::max(0., r*r + d*(2*r*outward + d))) - base;
        ray += weights[i] * std::exp(-std::clamp(altitude*c[0][3], -20., 20.));
        mie += weights[i] * std::exp(-std::clamp(altitude*c[1][3], -20., 20.));
    }
    const Vector depth = (rayWave*(ray*c[2][0]) + mieWave*(mie*c[2][1])) * (.5*distance*scale);
    return Vector(std::exp(-depth.x), std::exp(-depth.y), std::exp(-depth.z));
}

inline Vector AirSunlight(const TerrainProfile::Constants& c, double radius, double outward,
                      double chordScale = 1., AirSampling sampling = AirSampling::Object)
{
    const double top = c[3][1];
    const double b = radius*outward;
    const double exit = std::sqrt(std::max(0., b*b + (top-radius)*(top+radius))) - b;
    return AirTransmission(c, radius, outward, std::max(0., exit), chordScale, sampling);
}

// The CPU path in GetObjectAtmoParams uses Gauss-Legendre abscissae and
// integrates the actual ray to the Sun. The land texture lookup uses a
// different set of abscissae and clamps its angular domain.
inline VesselAtmosphere ObjectLight(const TerrainProfile::Constants& c, double sunIntensity,
    double planetRadius, const Vector& position, const Vector& camera, const Vector& sun,
    double visibility)
{
    const double base = c[3][0], top = c[3][1];
    const Vector rayWave(c[0][0], c[0][1], c[0][2]), mieWave(c[1][0], c[1][1], c[1][2]);
    const auto normalizeSun = [&](Vector beam) {
        beam *= c[3][2];
        return beam / std::max({1., beam.x, beam.y, beam.z});
    };

    const double r = position.length(), alt = r - planetRadius;
    const double outward = std::clamp((position & sun) / std::max(1., r), -1., 1.);
    const double closest = r * std::sqrt(1. - outward*outward);
    const double height = top - base;
    const double objectR = base + alt; // donor SunLightColor accepts height above mean radius
    Vector beam{1, 1, 1};
    if (alt <= height) beam = AirSunlight(c, objectR, outward);
    else if (outward < 0 && closest < planetRadius + height)
        beam = AirSunlight(c, base + closest - planetRadius, 0., 2.);
    VesselAtmosphere result;
    result.direct = normalizeSun(beam) * (sunIntensity*visibility);
    const double global = c[4][3] * (255.*.0039);
    result.ambient.Set(global, global, global);
    if (alt > .5*height) return result;

    const Vector sky(c[6][0], c[6][1], c[6][2]);
    const double t = std::clamp(-outward / c[5][0], 0., 1.);
    const double twilight = 1. - t*t*(3.-2.*t);
    const Vector mixed = sky + normalizeSun(beam)*2.;
    const double ambient = twilight*c[6][3]*sky.y*std::exp(-alt*c[0][3])*c[2][2]*6e5;
    result.ambient += mixed * (ambient / std::max(1e-10, mixed.length()));

    // The community client applies view attenuation and six-step in-scattering
    // only to vessels more than 1 km away and below half the atmosphere height.
    const Vector toCamera = camera - position;
    const double range = toCamera.length();
    if (range <= 1000.) return result;
    const Vector view = toCamera / range;
    result.transmission = AirTransmission(c, r, (position & view)/r, range);
    Vector ray, mie;
    for (unsigned i = 0; i < 6; ++i) {
        const double d = range*(i + .5)/6.;
        const Vector sample = position + view*d;
        const double sr = sample.length();
        const Vector normal = sample/std::max(1., sr);
        const Vector light = AirSunlight(c, sr, normal & sun) * AirTransmission(c, sr, normal & view, range-d);
        ray += light * std::exp(-std::clamp((sr-base)*c[0][3], -20., 20.));
        mie += light * std::exp(-std::clamp((sr-base)*c[1][3], -20., 20.));
    }
    const double phase = -(view & sun), g = c[5][2];
    const double rayPhase = .25*(4. + phase*phase);
    const double miePhase = 8.*std::pow(1.-g*g, .75)/std::max(1e-8,1.-g*phase) + c[5][3];
    const Vector scatter = (ray*rayWave*(rayPhase*c[2][2]) + mie*mieWave*(miePhase*c[2][3])) *
                           (range*c[3][2]*c[4][2]/6.);
    result.inscatter.Set(-std::expm1(-scatter.x), -std::expm1(-scatter.y), -std::expm1(-scatter.z));
    return result;
}
} // namespace orbiter::vulkan
