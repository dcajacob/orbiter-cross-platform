// Licensed under the MIT License
#pragma once

#include "VulkanScene.h"

#include <array>
#include <filesystem>
#include <vector>

namespace orbiter::vulkan {

TextureData ReadLegacyTex(const std::filesystem::path& path);
SceneMesh BuildUnitSphereMesh(const TextureData* texture, const std::array<float, 3>& tint,
    unsigned lonSegs = 64, unsigned latSegs = 32, bool translucent = false);
SceneMesh BuildRingMesh(const TextureData* texture, double innerRadius, double outerRadius,
    bool radial1D, unsigned segments = 128);
SceneUniform MakeDirectionUniform(const SceneFrame& camera, double horizontal, double vertical,
    float pointSize = 1.5f, float skyFade = 0.0f);
SceneUniform MakeScaledBodyUniform(const SceneFrame& body, const SceneFrame& camera, const VECTOR3& sun,
    double horizontal, double vertical, double radius, float globalAmbient = 0.0f);

} // namespace orbiter::vulkan
