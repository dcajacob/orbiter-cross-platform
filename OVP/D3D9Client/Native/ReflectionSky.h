// Atmospheric environment radiance from OVP Scatter.hlsl and NewPlanet.hlsl, LGPL v2.
#pragma once
#include "VesselAtmosphere.h"

namespace orbiter::vulkan {

// Evaluate the community sky-dome lighting for the local cubemap. Integration
// begins at entry into the atmosphere for a spacecraft above the horizon.
inline Vector ReflectionSky(const TerrainProfile::Constants& c, const Vector& eye, const Vector& dir,
                            const Vector& sun, double maxLandAltitude)
{
    const double r = eye.length(), b = eye & dir, base = c[3][0], top = c[3][1];
    const double h2 = std::max(0., r*r - b*b);
    if (h2 >= top*top || (b >= 0 && r >= top)) return {};
    const double chord = std::sqrt(top*top - h2);
    const double begin = std::max(0., -b-chord);
    double end = -b + chord;
    if (b < 0 && h2 < base*base) end = std::min(end, -b - std::sqrt(base*base-h2));
    if (end <= begin) return {};
    const Vector origin = eye + dir*begin;
    const double radius = origin.length(), outward = (origin & dir)/std::max(1.,radius);
    const Vector rayWave(c[0][0],c[0][1],c[0][2]), mieWave(c[1][0],c[1][1],c[1][2]);
    constexpr double nodes[] = {.05, .25, .5, .75, .95};
    constexpr double weights[] = {.125, .25, .25, .25, .125};
    Vector ray, mie;
    const double length = end-begin;
    for (int segment = 0; segment < 2; ++segment) {
        for (unsigned i = 0; i < std::size(nodes); ++i) {
            const double d = length*.5*(segment + nodes[i]);
            const Vector sample = origin + dir*d;
            const double sr = sample.length(), solarElevation = (sample & sun)/sr;
            if (solarElevation < 0 && sr*sr*(1.-solarElevation*solarElevation) < base*base) continue;
            // GetSunColor looks up a bounded range of elevations in the Sun table.
            const Vector beam = AirSunlight(c, std::min(sr,base+maxLandAltitude),
                                             std::clamp(solarElevation,-.33,.25), 1., AirSampling::SkyShader);
            const Vector light = beam*AirTransmission(c,radius,outward,d,1.,AirSampling::SkyShader) * (weights[i]*length*.5);
            const double alt = std::max(0., sr-base);
            ray += light * std::exp(-alt*c[0][3]);
            mie += light * std::exp(-alt*c[1][3]);
        }
    }
    const double phase = dir & sun, g = c[5][2];
    const double rayPhase = .25*(4.+phase*phase);
    const double miePhase = 8.*std::pow(1.-g*g,.75)/std::max(1e-8,1.-g*phase) + c[5][3];
    const double t = std::clamp(-(eye & sun)/(r*c[5][0]),0.,1.);
    const double day = 1.-t*t*(3.-2.*t);
    const double density = std::exp(-std::max(0., r-base)*c[0][3]);
    ray = ray*rayWave*(c[2][2]*c[3][2]) +
          rayWave*AirTransmission(c,radius,outward,length,1.,AirSampling::SkyShader)*(day*density);
    mie = mie*mieWave*(c[2][3]*c[3][2]) + Vector(.0008,.0008,.0008);
    const Vector raw = (ray*rayPhase + mie*(.75*miePhase))*c[4][2];
    return {-std::expm1(-raw.x), -std::expm1(-raw.y), -std::expm1(-raw.z)};
}
} // namespace orbiter::vulkan
