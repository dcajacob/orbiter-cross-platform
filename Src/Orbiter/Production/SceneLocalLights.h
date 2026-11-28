// Licensed under the MIT License
#pragma once
#ifndef _WIN32
#include "NativeGraphics.h"
#endif
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace orbiter::vulkan {
// Match the OpenGL budget of eight sources, including the Sun.
constexpr unsigned maxVesselLights = 7;
using LightVector = std::array<float, 4>;
struct SceneLamp {
    LightVector positionRange, directionOuterCos, attenuationConeScale, diffuse, specular;
};
struct LightUniform {
    LightVector count{};
    std::array<SceneLamp, maxVesselLights> lamps{};
};
static_assert(sizeof(LightUniform) == (1 + 5 * maxVesselLights) * 16);

class SceneLocalLights {
public:
#ifndef _WIN32
    void Gather(bool enabled, unsigned maxLights) {
        sources_.clear();
        limit_ = maxLights ? std::min(maxVesselLights, maxLights - 1) : maxVesselLights;
        if (!enabled || !limit_) return;
        VECTOR3 eye;
        MATRIX3 camera;
        oapiCameraGlobalPos(&eye);
        oapiCameraRotationMatrix(&camera);
        const bool internal = oapiCameraInternal();
        for (unsigned i = 0; i < oapiGetVesselCount(); ++i) {
            auto* vessel = oapiGetVesselInterface(oapiGetVesselByIndex(i));
            for (unsigned j = 0; j < vessel->LightEmitterCount(); ++j) {
                const auto* emitter = vessel->GetLightEmitter(j);
                const double intensity = emitter->GetIntensity();
                if (!emitter->IsActive() || intensity <= 0) continue;
                const auto visibility = emitter->GetVisibility();
                if ((!internal && visibility == LightEmitter::VIS_COCKPIT) ||
                    (internal && visibility == LightEmitter::VIS_EXTERNAL)) continue;
                const bool cockpitOnly = visibility == LightEmitter::VIS_COCKPIT;
                if (cockpitOnly && vessel->GetHandle() != oapiGetFocusObject()) continue;
                const bool spot = emitter->GetType() == LightEmitter::LT_SPOT;
                if (!spot && emitter->GetType() != LightEmitter::LT_POINT) continue;
                const auto* point = static_cast<const PointLight*>(emitter);
                VECTOR3 origin;
                vessel->Local2Global(emitter->GetPosition(), origin);
                const auto offset = tmul(camera, origin-eye);
                const auto* att = point->GetAttenuation();
                SceneLamp lamp{};
                lamp.positionRange = {float(offset.x), float(offset.y), float(offset.z), float(point->GetRange())};
                lamp.attenuationConeScale = {float(att[0]), float(att[1]), float(att[2]), 0};
                if (spot) {
                    const auto* light = static_cast<const SpotLight*>(emitter);
                    MATRIX3 rotation;
                    vessel->GetRotationMatrix(rotation);
                    const auto dir = tmul(camera, mul(rotation, light->GetDirection()));
                    // Orbiter specifies the full cone aperture. Match OpenGL's two caps.
                    const double outer = std::cos(0.5 * std::min(light->GetPenumbra(), 3.05));
                    const double inner = std::cos(0.5 * std::min(light->GetUmbra(), 2.96));
                    lamp.directionOuterCos = {float(dir.x), float(dir.y), float(dir.z), float(outer)};
                    lamp.attenuationConeScale[3] = float(1/std::max(1e-6, inner-outer));
                }
                const auto color = [intensity](const COLOUR4& c) -> LightVector {
                    return {float(c.r*intensity), float(c.g*intensity), float(c.b*intensity), 0};
                };
                lamp.diffuse = color(emitter->GetDiffuseColour());
                lamp.specular = color(emitter->GetSpecularColour());
                sources_.push_back({lamp, dotp(offset, offset), cockpitOnly});
            }
        }
        std::stable_sort(sources_.begin(), sources_.end(),
            [](const Source& a, const Source& b) { return a.distance2 < b.distance2; });
    }
#endif
    // Shaders work in camera-relative metres in the receiver's local axes.
    // Remove the projection scale before rotating camera-space lamps into them.
    LightUniform ForReceiver(const float* projection, bool cockpit = false) const {
        LightUniform result;
        if (sources_.empty()) return result;
        float axes[3][3];
        for (unsigned row = 0; row < 3; ++row) {
            const unsigned component = row == 2 ? 3 : row;
            const float* p = projection + component;
            const float norm = std::hypot(p[0], p[4], p[8]);
            if (!(norm > 0)) return result;
            for (unsigned col = 0; col < 3; ++col) axes[row][col] = p[4*col]/norm;
        }
        const auto rotate = [&](LightVector& value) {
            const auto original = value;
            for (unsigned col = 0; col < 3; ++col)
                value[col] = original[0]*axes[0][col] + original[1]*axes[1][col] + original[2]*axes[2][col];
        };
        unsigned count = 0;
        for (const auto& source : sources_) {
            if (source.cockpitOnly && !cockpit) continue;
            auto& lamp = result.lamps[count++];
            lamp = source.lamp;
            rotate(lamp.positionRange);
            rotate(lamp.directionOuterCos);
            if (count == limit_) break;
        }
        result.count[0] = float(count);
        return result;
    }
private:
    struct Source { SceneLamp lamp; double distance2; bool cockpitOnly; };
    std::vector<Source> sources_;
    unsigned limit_ = maxVesselLights;
};
}
