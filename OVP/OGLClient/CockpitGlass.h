// Licensed under the MIT License
#pragma once
#include <array>

namespace orbiter::graphics {
// Match the OpenGL transmission of the stock DG windshield and HUD combiner
// when the client composites the front and back glass in a single pass.
inline bool DeltaGliderGlass(unsigned material, std::array<float,4>& diffuse,
                             const std::array<float,4>& emission)
{
    if (material != 23 && material != 25) return false;
    for (unsigned c=0; c<3; ++c)
        diffuse[c] = 0.30f*diffuse[c] + 0.80f*emission[c];
    const float transmission = 1.f-diffuse[3];
    diffuse[3] = 1.f-transmission*transmission;
    return true;
}
}
