// Licensed under the MIT License
#include "VulkanScene.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <stdexcept>

namespace orbiter::vulkan {
#include "SurfaceCopy.inc"
namespace {
std::vector<std::uint8_t> Bytes(const std::filesystem::path& path)
{
    std::ifstream input(path, std::ios::binary);
    if (!input) throw std::runtime_error("Cannot open " + path.string());
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

std::uint32_t Read32(const std::vector<std::uint8_t>& bytes, unsigned offset)
{
    std::uint32_t result = 0;
    for (unsigned i = 0; i < 4; ++i) result |= std::uint32_t(bytes[offset + i]) << (i * 8);
    return result;
}

} // namespace

unsigned MipCount(unsigned width, unsigned height)
{
    unsigned levels = 1;
    for (auto extent = std::max(width, height); extent > 1; extent /= 2) ++levels;
    return levels;
}

unsigned LevelSize(const TextureData& texture, unsigned width, unsigned height)
{
    if (texture.blockBytes) return ((width + 3) / 4) * ((height + 3) / 4) * texture.blockBytes;
    return width * height * 4;
}

void Require(bool success, const char* operation)
{
    if (!success) throw std::runtime_error(std::string(operation) + ": " + SDL_GetError());
}

TextureData ReadDds(const std::filesystem::path& path)
{
    return DecodeDds(Bytes(path), path);
}

TextureData DecodeDds(const std::vector<std::uint8_t>& bytes, const std::filesystem::path& path)
{
    if (bytes.size() < 128 || std::memcmp(bytes.data(), "DDS ", 4) || Read32(bytes, 4) != 124)
        throw std::runtime_error("Invalid DDS header: " + path.string());
    TextureData texture;
    texture.path = path;
    texture.height = Read32(bytes, 12);
    texture.width = Read32(bytes, 16);
    texture.levels = std::max(1u, Read32(bytes, 28));
    if (!texture.height || !texture.width || texture.width > 16384 || texture.height > 16384 ||
        texture.levels > MipCount(texture.width, texture.height) || (Read32(bytes, 112) & 0x220000))
        throw std::runtime_error("Unsupported DDS dimensions or type: " + path.string());

    const auto flags = Read32(bytes, 80);
    const std::string fourcc(reinterpret_cast<const char*>(bytes.data() + 84), 4);
    const bool argb4444 = !(flags & 4) && Read32(bytes, 88) == 16 &&
        Read32(bytes, 92) == 0xf00 && Read32(bytes, 96) == 0xf0 &&
        Read32(bytes, 100) == 0xf && Read32(bytes, 104) == 0xf000;
    if ((flags & 4) && fourcc == "DXT1") {
        texture.format = SDL_GPU_TEXTUREFORMAT_BC1_RGBA_UNORM;
        texture.blockBytes = 8;
    } else if ((flags & 4) && (fourcc == "DXT3" || fourcc == "DXT5")) {
        texture.format = fourcc == "DXT3" ? SDL_GPU_TEXTUREFORMAT_BC2_RGBA_UNORM : SDL_GPU_TEXTUREFORMAT_BC3_RGBA_UNORM;
        texture.blockBytes = 16;
    } else if (!(flags & 4) && Read32(bytes, 88) == 32 && Read32(bytes, 96) == 0xff00 &&
               (Read32(bytes, 92) == 0xff || Read32(bytes, 92) == 0xff0000)) {
        const bool rgba = Read32(bytes, 92) == 0xff;
        texture.format = rgba ? SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM : SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM;
    } else if (!argb4444) {
        throw std::runtime_error("Unsupported DDS pixel format: " + path.string());
    }
    auto width = texture.width;
    auto height = texture.height;
    auto end = std::size_t{128};
    for (unsigned level = 0; level < texture.levels; ++level) {
        end += LevelSize(texture, width, height) / (argb4444 ? 2 : 1);
        width = std::max(1u, width / 2);
        height = std::max(1u, height / 2);
    }
    if (end > bytes.size()) throw std::runtime_error("Truncated DDS: " + path.string());
    if (argb4444) {
        texture.pixels.reserve((end - 128) * 2);
        for (std::size_t i = 128; i < end; i += 2) {
            texture.pixels.push_back(std::uint8_t((bytes[i + 1] & 15) * 17));
            texture.pixels.push_back(std::uint8_t((bytes[i] >> 4) * 17));
            texture.pixels.push_back(std::uint8_t((bytes[i] & 15) * 17));
            texture.pixels.push_back(std::uint8_t((bytes[i + 1] >> 4) * 17));
        }
    } else {
        texture.pixels.assign(bytes.begin() + 128, bytes.begin() + end);
    }
    if (!texture.blockBytes && !Read32(bytes, 104))
        for (std::size_t i = 3; i < texture.pixels.size(); i += 4) texture.pixels[i] = 255;
    return texture;
}

} // namespace orbiter::vulkan
