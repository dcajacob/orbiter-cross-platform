// Earth terrain parameters derived from OVP VPlanetAtmo.cpp, LGPL v3.
// Copyright (C) 2006-2026 Martin Schweiger and 2010-2022 Jarmo Nikkanen.
#pragma once
#include "ConfigFile.h"
#include "Production/ResourceResolver.h"
#include "Production/Text.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <optional>
#include <stdexcept>
#include <string>

namespace orbiter::vulkan {

struct TerrainProfile {
    struct Band {
        double rayPower, miePower, exposure, gamma, slope, twilightDistance, green, twilightBrightness;
        double rayStrength, rayRatio, rayHeight, mieStrength, mieRatio, mieHeight, miePhase, hdrExposure, phaseBias;
        double objectTwilight = 0;
    };
    std::array<Band, 3> levels{};
    double orbitAltitude, visualAltitude, red, blue, sunIntensity;
    Vector ambient;
    bool highQuality = true;
    double objectSunIntensity = 1.2;

    static std::optional<TerrainProfile> Load(const production::ResourceResolver* configs,
        const production::ResourceResolver* program, const std::string& bodyName = "Earth")
    {
        if (!configs) return std::nullopt;
        int atmoQuality = 1;
        double intensity = 1.2;
        char filename[512] = {};
        if (program && program->Contains("D3D9Client.cfg")) {
            std::ifstream options(program->Resolve("D3D9Client.cfg"));
            if (bodyName == "Earth") GetItemString(options, "EarthAtmoCfg", filename);
            GetItemInt(options, "AtmoQuality", atmoQuality);
            GetItemReal(options, "GFXSunIntensity", intensity);
        }
        if (!filename[0]) {
            const std::string fallback = bodyName + ".atm.cfg";
            std::snprintf(filename, sizeof(filename), "%s", fallback.c_str());
        }
        try {
            const auto name = "GC/" + production::ResourceResolver::Normalize(filename);
            if (configs->Contains(name)) {
                std::ifstream file(configs->Resolve(name));
                auto profile = Read(file);
                if (profile) {
                    profile->highQuality = atmoQuality > 0;
                    if (std::isfinite(intensity)) profile->objectSunIntensity = std::clamp(intensity, .5, 2.5);
                }
                return profile;
            }
        } catch (const std::invalid_argument&) {
            // An invalid user-selected path is equivalent to an unavailable profile.
        }
        return std::nullopt;
    }

    static std::optional<TerrainProfile> Read(std::istream& file)
    {
        char shader[512]{};
        if (GetItemString(file, "Shader", shader) &&
            production::CompareText(shader, "Earth") &&
            production::CompareText(shader, "Mars") &&
            production::CompareText(shader, "Moon") &&
            production::CompareText(shader, "Giant") &&
            production::CompareText(shader, "Auto")) return {};

        TerrainProfile profile{};
        const auto read = [&](const std::string& key, double& value) {
            return GetItemReal(file,key.c_str(), value) && std::isfinite(value);
        };
        if (!read("OrbitAlt", profile.orbitAltitude) || !read("AtmoVisualAlt", profile.visualAltitude) ||
            !read("Red", profile.red) || !read("Blue", profile.blue) || !read("SunI", profile.sunIntensity) ||
            !GetItemVector(file, "acolor", profile.ambient) || profile.orbitAltitude <= 0 ||
            profile.visualAltitude <= 0 || profile.red <= 0 || profile.blue <= 0 || profile.sunIntensity < 0 ||
            !std::isfinite(profile.ambient.x) || !std::isfinite(profile.ambient.y) || !std::isfinite(profile.ambient.z))
            return {};
        struct Field { const char* name; double Band::*member; };
        constexpr Field fields[] = {
            {"RPwr", &Band::rayPower}, {"MPwr", &Band::miePower}, {"Expo", &Band::exposure},
            {"TGamma", &Band::gamma}, {"TWDst", &Band::twilightDistance},
            {"Green", &Band::green}, {"TWBri", &Band::twilightBrightness}, {"RayO", &Band::rayStrength},
            {"RayI", &Band::rayRatio}, {"RayH", &Band::rayHeight}, {"MieO", &Band::mieStrength},
            {"MieI", &Band::mieRatio}, {"MieH", &Band::mieHeight}, {"MieP", &Band::miePhase},
            {"Aux3", &Band::hdrExposure}, {"Aux4", &Band::phaseBias}
        };
        constexpr const char* prefixes[] = {"Srf_", "Low_", "Hig_"};
        for (unsigned i = 0; i < profile.levels.size(); ++i) {
            auto& band = profile.levels[i];
            // Profiles predating Tr3D use the donor's unit slope multiplier.
            band.slope = 1.0;
            GetItemReal(file, (std::string(prefixes[i]) + "Tr3D").c_str(), band.slope);
            if (!std::isfinite(band.slope) || band.slope < 0) return {};
            GetItemReal(file, (std::string(prefixes[i]) + "TWBld").c_str(), band.objectTwilight);
            if (!std::isfinite(band.objectTwilight) || band.objectTwilight < 0) return {};
            for (const auto& field : fields)
                if (!read(std::string(prefixes[i]) + field.name, band.*field.member)) return {};
            if (band.gamma <= 0 || band.rayHeight <= 0 || band.mieHeight <= 0 || band.green <= 0 ||
                band.twilightDistance <= 0 || band.rayStrength < 0 || band.mieStrength < 0 ||
                band.rayRatio < 0 || band.mieRatio < 0) return {};
        }
        return profile;
    }

    // VPlanetAtmo blends surface -> low over OrbitAlt, then low -> high over ten times that span.
    using Constants = std::array<std::array<float, 4>, 7>;
    Constants Uniforms(double cameraAltitude, double minimumRadius, float globalAmbient) const
    {
        const unsigned i = cameraAltitude >= orbitAltitude ? 1 : 0;
        const double blend = std::clamp(i ? (cameraAltitude - orbitAltitude) / (10 * orbitAltitude)
                                          : cameraAltitude / orbitAltitude, 0., 1.);
        const auto value = [&](double Band::*member) {
            return (levels[i].*member) * (1 - blend) + (levels[i + 1].*member) * blend;
        };
        const auto wave = [&](double power, double height) {
            const double r = std::pow(red, -power);
            const double g = std::pow(value(&Band::green), -power);
            const double b = std::pow(blue, -power);
            const double len = std::hypot(r, g, b);
            return std::array<float, 4>{float(r / len), float(g / len), float(b / len), float(.001 / height)};
        };
        const double rayIn = value(&Band::rayStrength) * 1.6e-6;
        const double mieIn = value(&Band::mieStrength) * 1e-6;
        const double ph = value(&Band::miePhase) * 200.;
        return {{
            wave(value(&Band::rayPower), value(&Band::rayHeight)),
            wave(value(&Band::miePower), value(&Band::mieHeight)),
            {float(rayIn * value(&Band::rayRatio) * 4 * Pi), float(mieIn * value(&Band::mieRatio) * 4 * Pi),
             float(rayIn), float(mieIn)},
            {float(minimumRadius), float(minimumRadius + visualAltitude), float(sunIntensity), float(value(&Band::slope))},
            {float(1. / value(&Band::gamma)), float(value(&Band::exposure)), float(value(&Band::hdrExposure)), globalAmbient},
            {float(value(&Band::twilightDistance)), float(value(&Band::twilightBrightness)),
             float(ph / std::hypot(1., ph)), float(value(&Band::phaseBias))},
            {float(ambient.x), float(ambient.y), float(ambient.z), float(value(&Band::objectTwilight))}
        }};
    }
};
} // namespace orbiter::vulkan
