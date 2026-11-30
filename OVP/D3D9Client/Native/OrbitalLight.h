// Licensed under the MIT License
#pragma once
#include <algorithm>
#include <cmath>

namespace orbiter::vulkan {

// Visible fraction of a finite solar disk above a spherical body's apparent
// limb. Angles are radians. With a distant observer the body can transit
// entirely inside the solar disk (annular eclipse).
inline double SolarVisibility(double radius, double distance, double solarAngle, double zenithCos)
{
    constexpr double pi = 3.14159265358979323846;
    const double bodyAngle = std::asin(std::clamp(radius / std::max(radius, distance), 0., 1.));
    const double separation = std::acos(std::clamp(-zenithCos, -1., 1.));
    if (separation >= bodyAngle + solarAngle) return 1.;
    if (bodyAngle >= separation + solarAngle) return 0.;
    if (solarAngle >= separation + bodyAngle)
        return 1. - (bodyAngle / solarAngle) * (bodyAngle / solarAngle);

    // Area of overlap between the two apparent disks in angular coordinates.
    const double d2 = separation * separation;
    const double r2 = solarAngle * solarAngle, R2 = bodyAngle * bodyAngle;
    const auto acosSafe = [](double x) { return std::acos(std::clamp(x, -1., 1.)); };
    const double alpha = acosSafe((d2 + r2 - R2) / (2 * separation * solarAngle));
    const double beta = acosSafe((d2 + R2 - r2) / (2 * separation * bodyAngle));
    const double overlap = r2 * alpha + R2 * beta - separation * solarAngle * std::sin(alpha);
    return std::clamp(1. - overlap / (pi * r2), 0., 1.);
}
} // namespace orbiter::vulkan
