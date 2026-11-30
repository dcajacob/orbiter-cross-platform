// Licensed under the MIT License
#pragma once

#include "VulkanScene.h"

namespace orbiter::vulkan {

// Generate one packed BC1 level from the preceding packed level.
void FilterBc1Mip(const std::uint8_t* source, unsigned width, unsigned height, std::uint8_t* dest);

// Preserve authored levels, then filter the smallest down to 1x1 for D3D9 sampling.
TextureData MakeMeshMipChain(const TextureData& image);

} // namespace orbiter::vulkan
