// Licensed under the MIT License
#include "VulkanScene.h"
#include "ZTreeMgr.h"

#include <algorithm>
#include <memory>
#include <stdexcept>

namespace orbiter::vulkan {

// Assemble real DDS tiles into a global map or a bounded high-resolution window.
static TextureData ReadRegion(ZTreeMgr& tree, const std::filesystem::path& file, int level,
                             unsigned north, unsigned west, unsigned rows, unsigned columns)
{
    const unsigned worldColumns = 2u << (level - 4);
    auto* archive = &tree;
    TextureData atlas;
    bool complete = true;
    for (unsigned row = 0; row < rows && complete; ++row) {
        for (unsigned col = 0; col < columns; ++col) {
            unsigned char* raw = nullptr;
            const auto size = archive->ReadData(level, north+row, (west+col) % worldColumns, &raw);
            const auto release = [&](unsigned char* p) { archive->ReleaseData(p); };
            std::unique_ptr<unsigned char, decltype(release)> bytes(raw, release);
            if (!size) { complete = false; break; }
            auto tile = DecodeDds({raw, raw + size}, file);
            if (tile.width != tile.height || tile.width > 8192 / columns || tile.height > 8192 / rows ||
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
    return complete ? std::move(atlas) : TextureData{};
}

TextureData ReadCloudMap(const std::filesystem::path& file, int maxLevel)
{
    const auto archive = ZTreeMgr::OpenArchiveFile(file, ZTreeMgr::LAYER_CLOUD);
    for (int level = std::min(maxLevel, 7); level >= 4; --level) {
        const unsigned rows = 1u << (level - 4);
        auto map = ReadRegion(*archive, file, level, 0, 0, rows, 2*rows);
        if (map.width) return map;
    }
    return {};
}

void Scene::UpdateCloudDetail(BodyView& view)
{
    const auto found = cloudMaps_.find(view.body);
    if (found == cloudMaps_.end() || view.altitude > 0.2*view.radius) return;
    auto& layer = found->second;
    if (layer.level < 8) return;
    constexpr int span = 12, step = 4;
    constexpr double pi = 3.14159265358979323846;
    const int rows = 1 << (layer.level - 4), columns = 2*rows;
    const auto& eye = view.camera.origin;
    const double longitude = std::atan2(eye.z, eye.x) + view.cloudRotation;
    const double latitude = std::asin(std::clamp(eye.y / std::sqrt(Dot(eye,eye)), -1.0, 1.0));
    const double u = 0.5 + longitude/(2*pi);
    const int col = int((u-std::floor(u))*columns);
    const int row = std::min(rows-1, int((0.5-latitude/pi)*rows));
    const int west = (columns+(col/step)*step+(step-span)/2) % columns;
    const int north = std::clamp((row/step)*step+(step-span)/2, 0, rows-span);
    if (west != layer.west || north != layer.north) {
        const auto archive = ZTreeMgr::OpenArchiveFile(layer.path, ZTreeMgr::LAYER_CLOUD);
        auto tile = ReadRegion(*archive, layer.path, layer.level, north, west, span, span);
        auto* detail = tile.width ? UploadTexture(tile, true) : nullptr;
        if (layer.detail) SDL_ReleaseGPUTexture(device_, layer.detail);
        layer.detail = detail;
        layer.west = west;
        layer.north = north;
    }
    if (layer.detail)
        view.cloudWindow = {float(west)/columns, float(north)/rows, float(columns)/span, float(rows)/span};
}

} // namespace orbiter::vulkan
