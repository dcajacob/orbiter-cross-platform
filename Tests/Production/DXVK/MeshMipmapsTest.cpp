// Licensed under the MIT License
#include "MeshMipmaps.h"

#include <algorithm>
#include <cstdio>
#include <stdexcept>

using namespace orbiter::vulkan;

int main()
try {
    TextureData image;
    image.width = image.height = 4;
    image.format = SDL_GPU_TEXTUREFORMAT_BC1_RGBA_UNORM;
    image.blockBytes = 8;
    // Red and blue endpoints with alternating selectors.
    image.pixels = {0x00, 0xf8, 0x1f, 0x00, 0x44, 0x44, 0x44, 0x44};
    const auto rgb = MakeMeshMipChain(image);
    if (rgb.levels != 3 || rgb.blockBytes != 8 || rgb.pixels.size() != 24 ||
        rgb.format != image.format || !std::equal(image.pixels.begin(), image.pixels.end(), rgb.pixels.begin()))
        throw std::runtime_error("BC1 chain must retain the authored source blocks and DDS format");
    TextureData last = image;
    last.width = last.height = 1;
    last.pixels.assign(rgb.pixels.end()-8, rgb.pixels.end());
    const auto purple = ReadTexturePixel(last, 0, 0);
    if (purple[0] != 132 || purple[1] != 0 || purple[2] != 132 || purple[3] != 255)
        throw std::runtime_error("BC1 last mip did not filter and quantize the red/blue pattern");

    // A D3DX-filtered 8x8 patch of the stock DG passenger DDS. Check the actual
    // endpoints and selectors to distinguish compressed filtering from RGBA.
    image.width = image.height = 8;
    image.pixels = {0xca,0x72,0x68,0x5a,0x55,0x7f,0xea,0xa0, 0x88,0x62,0x28,0x5a,0xd5,0xb5,0xbf,0xa0,
                    0x84,0xa2,0xea,0x72,0x55,0x55,0xfe,0x00, 0x80,0xd2,0xc9,0x6a,0x55,0x55,0xff,0xaa};
    const auto passenger = MakeMeshMipChain(image);
    const std::uint8_t expected[] = {0x07,0x9b,0x29,0x52,0x5f,0xfe,0xaa,0xaa};
    if (!std::equal(std::begin(expected), std::end(expected), passenger.pixels.begin()+32))
        throw std::runtime_error("Passenger mip disagrees with D3DX");
    image.levels = 2;
    image.pixels.insert(image.pixels.end(), {0,0,0,0,255,255,255,255});
    const auto cutout = MakeMeshMipChain(image);
    last.pixels.assign(cutout.pixels.end()-8, cutout.pixels.end());
    if (ReadTexturePixel(last,0,0)[3] || !std::equal(image.pixels.begin(),image.pixels.end(),cutout.pixels.begin()))
        throw std::runtime_error("BC1 cutout or authored lower mip was lost");
    image.levels = 1;

    // A 5x3 image also uses its partial rightmost block when filtering.
    image.width = 5;
    image.height = 3;
    image.pixels = {0x00,0,0,0,0,0,0,0, 0xff,0xff,0xff,0xff,0,0,0,0};
    const auto partial = MakeMeshMipChain(image);
    last.pixels.assign(partial.pixels.end()-8, partial.pixels.end());
    const auto gray = ReadTexturePixel(last,0,0);
    if (partial.pixels.size() != 32 || gray[0] < 45 || gray[0] > 58 || gray[3] != 255)
        throw std::runtime_error("Odd-sized BC1 filtering lost the partial block");

    image.width = image.height = 4;
    image.blockBytes = 16;
    image.format = SDL_GPU_TEXTUREFORMAT_BC2_RGBA_UNORM;
    image.pixels.assign(16, 0);
    image.pixels[0] = 0x42;
    auto alpha = MakeMeshMipChain(image);
    if (alpha.pixels[3] != 34 || alpha.pixels[7] != 68)
        throw std::runtime_error("BC2 explicit alpha decoded incorrectly");
    image.format = SDL_GPU_TEXTUREFORMAT_BC3_RGBA_UNORM;
    image.pixels[0] = 20;
    image.pixels[1] = 200;
    image.pixels[2] = 0x3e; // 6 selects zero, 7 selects one
    alpha = MakeMeshMipChain(image);
    if (alpha.pixels[3] != 0 || alpha.pixels[7] != 255)
        throw std::runtime_error("BC3 cutout alpha decoded incorrectly");

    image.width = 1;
    image.height = 2;
    image.blockBytes = 0;
    image.format = SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM;
    image.pixels = {0, 50, 100, 250, 200, 150, 100, 50};
    const auto bgra = MakeMeshMipChain(image);
    if (bgra.format != image.format || bgra.pixels.size() != 12 ||
        bgra.pixels[8] != 100 || bgra.pixels[9] != 100 || bgra.pixels[11] != 150)
        throw std::runtime_error("BGRA image lost channel order or alpha during filtering");
    // An authored lower level can deliberately differ from the base color.
    // Complete the chain from that level when TextureMips requests all levels.
    image.width = image.height = 4;
    image.levels = 2;
    image.pixels.assign(4*4*4, 0);
    image.pixels.insert(image.pixels.end(), 2*2*4, 255);
    const auto authored = MakeMeshMipChain(image);
    if (authored.levels != 3 || authored.pixels.front() != 0 || authored.pixels.back() != 255)
        throw std::runtime_error("Regenerating the chain lost the artist-supplied lower mip");
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "%s\n", error.what());
    return 1;
}
