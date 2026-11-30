// Licensed under the MIT License
#include "MeshMipmaps.h"

#include <algorithm>
#include <memory>
#include <stdexcept>

namespace orbiter::vulkan {
TextureData MakeMeshMipChain(const TextureData& image)
{
    const unsigned levels = MipCount(image.width, image.height);
    if (!image.width || !image.height || !image.levels || image.levels > levels)
        throw std::runtime_error("Invalid mesh texture dimensions: " + image.path.string());
    TextureData chain;
    chain.width = image.width;
    chain.height = image.height;
    const bool bc1 = image.format == SDL_GPU_TEXTUREFORMAT_BC1_RGBA_UNORM && image.blockBytes == 8;
    chain.blockBytes = bc1 ? image.blockBytes : 0;
    chain.format = image.blockBytes && !bc1 ? SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM : image.format;
    chain.levels = levels;
    std::size_t sourceBytes = 0, bytes = 0;
    for (unsigned i = 0; i < levels; ++i) {
        const unsigned w = std::max(1u, image.width >> i), h = std::max(1u, image.height >> i);
        bytes += LevelSize(chain, w, h);
        if (i < image.levels) sourceBytes += LevelSize(image, w, h);
    }
    if (sourceBytes != image.pixels.size()) throw std::runtime_error("Invalid mesh mip data: " + image.path.string());
    // D3DX allocates the texture in its DDS format and filters each new mip
    // from the previous encoded level. Keep the artist's BC1 blocks verbatim.
    if (bc1) {
        chain.pixels.resize(bytes);
        std::copy(image.pixels.begin(), image.pixels.end(), chain.pixels.begin());
        auto end = sourceBytes;
        for (unsigned level = image.levels; level < levels; ++level) {
            const auto w = std::max(1u, image.width >> (level-1)), h = std::max(1u, image.height >> (level-1));
            auto* dest = chain.pixels.data() + end;
            FilterBc1Mip(dest - LevelSize(image, w, h), w, h, dest);
            end += LevelSize(chain, std::max(1u,w/2), std::max(1u,h/2));
        }
        return chain;
    }
    chain.pixels.reserve(bytes);
    if (image.blockBytes) {
        auto src = image.pixels.begin();
        for (unsigned i = 0; i < image.levels; ++i) {
            TextureData level;
            level.width = std::max(1u, image.width >> i);
            level.height = std::max(1u, image.height >> i);
            level.format = image.format;
            level.blockBytes = image.blockBytes;
            const auto count = LevelSize(image, level.width, level.height);
            level.pixels.assign(src, src + count);
            MakeTextureWritable(level);
            chain.pixels.insert(chain.pixels.end(), level.pixels.begin(), level.pixels.end());
            src += count;
        }
    } else {
        chain.pixels = image.pixels;
    }
    const std::size_t authoredBytes = chain.pixels.size();
    chain.pixels.resize(bytes);
    // Both BGRA and RGBA can be filtered byte-for-byte in their original order.
    auto wrap = [](std::uint8_t* pixels, unsigned w, unsigned h) {
        std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> surface(
            SDL_CreateSurfaceFrom(w, h, SDL_PIXELFORMAT_RGBA32, pixels, 4*w), SDL_DestroySurface);
        Require(bool(surface), "Wrap mesh mip surface");
        return surface;
    };
    const unsigned last = image.levels - 1;
    const auto width = std::max(1u, chain.width >> last), height = std::max(1u, chain.height >> last);
    auto* dest = chain.pixels.data() + authoredBytes;
    auto prev = wrap(dest - LevelSize(chain, width, height), width, height);
    for (unsigned i = image.levels; i < chain.levels; ++i) {
        const auto w = std::max(1u, chain.width >> i), h = std::max(1u, chain.height >> i);
        auto next = wrap(dest, w, h);
        Require(SDL_StretchSurface(prev.get(), nullptr, next.get(), nullptr, SDL_SCALEMODE_LINEAR),
                "Filter mesh mip level");
        prev = std::move(next);
        dest += LevelSize(chain, w, h);
    }
    return chain;
}
} // namespace orbiter::vulkan
