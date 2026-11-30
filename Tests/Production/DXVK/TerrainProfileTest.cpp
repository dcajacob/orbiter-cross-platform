// Licensed under the MIT License
#include "ReflectionSky.h"
#include "VesselMaterials.h"

#include <iostream>
#include <sstream>
#include <stdexcept>

using orbiter::vulkan::TerrainProfile;
using orbiter::vulkan::ObjectLight;

static void Require(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}

static bool Near(double a, double b)
{
    return std::abs(a - b) <= 1e-5 * std::abs(b);
}

int main(int argc, char** argv)
try {
    Require(argc == 3, "Expected the stock Earth and DG-S configuration paths");
    std::ifstream file(argv[1]);
    Require(bool(file), "Could not open the stock Earth configuration");
    std::ostringstream contents;
    contents << file.rdbuf();
    auto parse = [&](const std::string& text) {
        std::istringstream in(text);
        return TerrainProfile::Read(in);
    };
    const auto stock = contents.str();
    const auto profile = parse(stock);
    Require(profile.has_value(), "Stock Earth configuration was rejected");

    // Exercise both transitions as well as cameras below and above the profile.
    constexpr double radius = 6370590;
    auto at = [&](double altitude) { return profile->Uniforms(altitude, radius, .05f); };
    const auto surface = at(0.);
    Require(at(-1) == surface, "Negative altitude must clamp to the surface band");
    Require(Near(surface[0][3], 1. / (8.53045 * 1000)), "Rayleigh scale height must use metres");
    Require(Near(surface[1][3], 1. / (1.01133 * 1000)), "Mie scale height must use metres");
    Require(Near(surface[2][0], 4 * Pi * .532438 * 1.54449 * 1.6e-6), "Rayleigh extinction mismatch");
    Require(surface[3][0] == radius && surface[3][1] == radius + 90000, "Atmospheric shell radii mismatch");
    Require(Near(surface[4][0], 1. / .6446) && Near(surface[4][3], .05), "Terrain gamma or ambient mismatch");
    Require(Near(at(125000)[4][1], (1.29544 + .8543) / 2), "Incorrect surface/orbit blend");
    Require(Near(at(250000)[4][1], .8543), "Incorrect low-orbit band");
    Require(Near(at(1500000)[4][1], (.8543 + 1.07884) / 2), "Incorrect low/high orbit blend");
    Require(Near(at(5000000)[4][1], 1.07884), "Incorrect high-orbit limit");

    // GetItemString uses the first matching key, allowing an override before the stock fields.
    Require(parse("Shader = Mars\n" + stock).has_value(), "Mars shader profile should load");
    Require(!parse("Shader = Unknown\n" + stock), "Unsupported shader should use the legacy terrain path");
    Require(!parse("Srf_TGamma = 0\n" + stock), "Zero terrain gamma must fail profile loading");
    Require(!parse("acolor = nan 1 1\n" + stock), "Non-finite ambient color must fail profile loading");
    Require(!parse("Shader = Auto\n"), "Incomplete profile must fail profile loading");
    auto legacy = stock;
    const auto slope = legacy.find("Srf_Tr3D");
    Require(slope != std::string::npos, "Stock terrain slope missing");
    legacy.erase(slope, legacy.find('\n', slope) - slope + 1);
    const auto older = parse(legacy);
    Require(older && older->Uniforms(0, radius, 0)[3][3] == 1, "Pre-Tr3D profile requires unit slope");
    const double planet = radius + 420.;
    const Vector position(planet + 4., 0., 0.), camera = position + Vector(28., 0., 0.);
    const Vector sun(.75, std::sqrt(1. - .75*.75), 0.);
    const auto lit = ObjectLight(surface, 1.2, planet, position, camera, sun, 1.);
    Require(Near(lit.direct.x, 1.2) && lit.direct.x > lit.direct.y && lit.direct.y > lit.direct.z,
            "Vessel direct light must use the profile wavelengths and GFXSunIntensity");
    Require(lit.ambient.x > lit.ambient.z && lit.ambient.z > .05,
            "Daytime vessel ambient must include the atmosphere");
    Require(lit.transmission.x == 1 && lit.inscatter.x == 0, "Near-field vessel must have clear transmission");
    const auto distant = ObjectLight(surface, 1.2, planet, position, camera + Vector(0,15000,0), sun, 1.);
    Require(distant.transmission.z < distant.transmission.x && distant.transmission.x < 1. &&
            distant.inscatter.z > 0., "A distant aircraft must have atmospheric transmission and in-scatter");
    const Vector orbitalPosition(planet+400000.,0,0);
    const auto eclipse = ObjectLight(at(400000), 1.2, planet, orbitalPosition, orbitalPosition, -sun, 0.);
    Require(eclipse.direct.length2() == 0. && Near(eclipse.ambient.x,.05*255.*.0039),
            "An eclipsed orbital vessel must retain only global ambient");

    const Vector zenith(1,0,0);
    const auto sky = orbiter::vulkan::ReflectionSky(surface, position, zenith, sun, 9000);
    Require(sky.x > 0 && sky.x < sky.y && sky.y < sky.z && sky.z < 1,
            "A daylight cubemap must receive finite blue zenith radiance");
    const auto space = orbiter::vulkan::ReflectionSky(at(400000), orbitalPosition, zenith, sun, 9000);
    Require(space.length2() == 0., "An orbital ray away from the atmosphere must leave the cubemap black");

    std::ifstream config(argv[2]);
    const auto materials = orbiter::vulkan::VesselMaterials::Read(config);
    std::vector<orbiter::vulkan::Group> groups(4);
    groups[1].sourceMaterial = 0;
    groups[2].sourceMaterial = 10;
    groups[3].sourceMaterial = 24;
    materials.Apply("DG/deltaglider", 27, groups, 1);
    Require(!groups[0].pbr && groups[1].pbr && groups[2].pbr && groups[3].pbr,
            "PBR shader selection must span only the configured source mesh");
    Require(Near(groups[2].material.specular[0], 2.292319) && groups[2].material.specular[3] == 25,
            "DG skin specular override did not reach its mesh group");
    Require(Near(groups[3].reflect[0], .129412) && Near(groups[3].fresnel[0],3.035294) &&
            groups[3].fresnel[1] == 1 && groups[3].fresnel[2] == 1024, "Canopy Fresnel or reflection mismatch");
    Require(groups[3].smoothness[0] == 1 && !groups[3].convertReflectivity,
            "Stock canopy uses the smooth environment level and retains its explicit specular power");
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
