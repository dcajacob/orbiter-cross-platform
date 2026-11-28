// Licensed under the MIT License
#include "VulkanScene.h"
#include "ZTreeMgr.h"

#include <algorithm>
#include <memory>
#include <stdexcept>

namespace orbiter::vulkan {

// Build one longitude-wrapping map so the camera and the solar ray can sample
// anywhere on Earth without waiting for the camera's terrain tiles to load.
TextureData ReadCloudMap(const std::filesystem::path& file)
{
    const auto archive = ZTreeMgr::OpenArchiveFile(file, ZTreeMgr::LAYER_CLOUD);
    for (int level = 7; level >= 4; --level) {
        const unsigned rows = 1u << (level - 4), columns = 2 * rows;
        TextureData atlas;
        bool complete = true;
        for (unsigned row = 0; row < rows && complete; ++row) {
            for (unsigned col = 0; col < columns; ++col) {
                unsigned char* raw = nullptr;
                const auto size = archive->ReadData(level, row, col, &raw);
                const auto release = [&](unsigned char* p) { archive->ReleaseData(p); };
                std::unique_ptr<unsigned char, decltype(release)> bytes(raw, release);
                if (!size) { complete = false; break; }
                auto tile = DecodeDds({raw, raw + size}, file);
                if (tile.width != tile.height || tile.width * columns > 8192 ||
                    (tile.blockBytes && tile.width % 4)) { complete = false; break; }
                // The stock BC3 tiles are white with their density in alpha.
                // The alpha blocks are already valid BC4 blocks, so drop the
                // white colour before upload (8192 x 4096 becomes 16 MiB).
                const bool alphaBlocks = tile.format == SDL_GPU_TEXTUREFORMAT_BC3_RGBA_UNORM;
                const auto format = alphaBlocks ? SDL_GPU_TEXTUREFORMAT_BC4_R_UNORM : tile.format;
                if (row == 0 && col == 0) {
                    atlas.width = tile.width * columns;
                    atlas.height = tile.height * rows;
                    atlas.format = format;
                    atlas.blockBytes = alphaBlocks ? 8 : tile.blockBytes;
                }
                if (tile.width * columns != atlas.width || format != atlas.format) {
                    complete = false;
                    break;
                }
                const auto lines = tile.height / (tile.blockBytes ? 4 : 1);
                const auto stride = lines * (atlas.blockBytes ? atlas.blockBytes : 4);
                if (atlas.pixels.empty()) atlas.pixels.resize(std::size_t(stride) * columns * lines * rows);
                for (unsigned y = 0; y < lines; ++y) {
                    auto* dest = atlas.pixels.data() + (std::size_t(row * lines + y) * columns + col) * stride;
                    if (alphaBlocks) {
                        const auto* src = tile.pixels.data() + y * lines * 16;
                        for (unsigned x = 0; x < lines; ++x) std::copy_n(src + 16*x, 8, dest + 8*x);
                    } else {
                        std::copy_n(tile.pixels.data() + y * stride, stride, dest);
                    }
                }
            }
        }
        if (complete) return atlas;
    }
    return {}; // A sparse optional archive may have no complete global level.
}

} // namespace orbiter::vulkan
