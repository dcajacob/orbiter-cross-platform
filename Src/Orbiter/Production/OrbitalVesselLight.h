// Licensed under the MIT License
#pragma once
#include <algorithm>

namespace orbiter::production {

// Indirect diffuse fill on an exterior above a sunlit body. Use the projected
// solid angle, local daylight and height to blend into the surface lighting.
inline double OrbitalVesselFill(double radius, double distance, double solarElevationSine)
{
    if (radius <= 0 || distance <= radius) return 0;
    const double apparentRadius = radius / distance;
    const double orbital = std::clamp(100.0 * (1.0 - apparentRadius), 0.0, 1.0);
    const double daylight = std::clamp(4.0 * solarElevationSine, 0.0, 1.0);
    return 0.45 * apparentRadius * apparentRadius * orbital * daylight;
}

} // namespace orbiter::production
