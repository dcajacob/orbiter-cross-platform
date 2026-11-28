// Licensed under the MIT License
#pragma once
#include <algorithm>
#include <array>
#include <cmath>

namespace orbiter::graphics {
struct OrbitalAppearance {
    std::array<float,4> haze{}, fog{}, parameters{}; // blend, haze extent
};

inline OrbitalAppearance EarthAppearance(OBJHANDLE body, double radius, double altitude,
    double sunElevationCosine, bool hazeEnabled, bool fogEnabled)
{
    OrbitalAppearance result;
    const double top = oapiGetPlanetAtmConstants(body)->horizonalt;
    if (top <= 0 || altitude <= top) return result;
    const double u = std::clamp((altitude-top)/(0.5*top),0.,1.);
    const auto param = [body](auto field) { return oapiGetObjectParam(body,field); };
    const auto color = *static_cast<const VECTOR3*>(param(OBJPRM_PLANET_HAZECOLOUR));
    const auto density = *static_cast<const double*>(param(OBJPRM_PLANET_HAZEDENSITY));
    result.haze = {float(color.x),float(color.y),float(color.z),
                   hazeEnabled ? float(std::min(1.,top*density/64000.)) : 0.f};
    result.parameters = {float(u*u*(3-2*u)),float(*static_cast<const double*>(param(OBJPRM_PLANET_HAZEEXTENT))),0,0};
    const auto& fog = *static_cast<const FogParam*>(param(OBJPRM_PLANET_FOGPARAM));
    const double hMax = 1.5*radius, hRef = fog.alt_ref, slope = fog.dens_ref-fog.dens_0;
    if (fogEnabled && hRef>0 && altitude<hMax) {
        // Hyperbolic high-altitude branch of the stock OpenGL distance fog.
        const double denominator = fog.dens_ref + slope*(hMax-hRef)/hRef;
        if (std::abs(denominator)>1e-15) {
            const double b = -(fog.dens_ref*hMax+slope*(hMax-hRef))/denominator;
            const double a = fog.dens_ref*(hRef+b)*(hMax+b)/(hMax-hRef);
            const double bright = std::clamp(sunElevationCosine+0.3,0.,1.);
            result.fog = {float(bright*fog.col.x),float(bright*fog.col.y),float(bright*fog.col.z),
                          float(1000.*std::max(0.,a/(altitude+b)-a/(hMax+b)))};
        }
    }
    return result;
}
}
