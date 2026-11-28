// Licensed under the MIT License
#pragma once
#include <algorithm>
#include <array>
#include <cmath>

namespace orbiter::graphics {
struct OrbitalAppearance {
    std::array<float,4> haze{}, fog{}, parameters{}; // blend, haze extent
    std::array<float,4> dayBase{}, dayHaze{};
};

inline OrbitalAppearance EarthAppearance(OBJHANDLE body, double radius, double altitude,
    double sunElevationCosine, bool hazeEnabled, bool fogEnabled)
{
    OrbitalAppearance result;
    const auto* atmosphere = oapiGetPlanetAtmConstants(body);
    const double top = atmosphere->horizonalt;
    if (top <= 0) return result;
    if (altitude <= top) {
        if (hazeEnabled && sunElevationCosine > 0 && atmosphere->rho0 > 0) {
            const auto smooth = [](double x) {
                x = std::clamp(x, 0., 1.);
                return x*x*(3.-2.*x);
            };
            // Stock OpenGL sky colour and low-altitude haze palette. Fade back
            // to each client's twilight and upper-atmosphere passes continuously.
            ATMPARAM air{};
            oapiGetPlanetAtmParams(body, radius+std::max(0.,altitude), &air);
            const double density = std::sqrt(std::max(0.,air.rho/atmosphere->rho0));
            const double light = std::min(1.,1.0839*sunElevationCosine+0.4581)*density;
            const VECTOR3 haze = *static_cast<const VECTOR3*>(oapiGetObjectParam(body,OBJPRM_PLANET_HAZECOLOUR));
            for (int i=0; i<3; ++i) {
                result.dayBase[i] = float(std::min(1.,atmosphere->color0.data[i]*light));
                result.dayHaze[i] = float(std::min(1.,1.4*haze.data[i])*std::min(1.,light));
            }
            result.dayBase[3] = float(smooth(sunElevationCosine/0.17)*(1.-smooth((altitude/top-0.25)/0.75)));
            result.dayHaze[3] = float(std::clamp(top/64000. *
                *static_cast<const double*>(oapiGetObjectParam(body,OBJPRM_PLANET_HAZEDENSITY)),0.,1.));
        }
        return result;
    }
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
