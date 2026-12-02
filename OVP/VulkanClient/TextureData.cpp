// Licensed under the MIT License
#include "VulkanScene.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <limits>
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

TextureData DecodeEncodedImage(const std::vector<std::uint8_t>& bytes, const std::filesystem::path& path, bool png)
{
    SDL_IOStream* stream = SDL_IOFromConstMem(bytes.data(), bytes.size());
    std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> source(
        stream ? (png ? SDL_LoadPNG_IO(stream, true) : SDL_LoadBMP_IO(stream, true)) : nullptr,
        SDL_DestroySurface);
    if (!source) throw std::runtime_error("Cannot decode image " + path.string() + ": " + SDL_GetError());
    if (source->w <= 0 || source->h <= 0 || source->w > 16384 || source->h > 16384)
        throw std::runtime_error("Unsupported image dimensions: " + path.string());
    std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> rgba(
        SDL_ConvertSurface(source.get(), SDL_PIXELFORMAT_RGBA32), SDL_DestroySurface);
    if (!rgba) throw std::runtime_error("Cannot convert image to RGBA32: " + path.string() + ": " + SDL_GetError());

    TextureData texture;
    texture.path = path;
    texture.width = unsigned(rgba->w);
    texture.height = unsigned(rgba->h);
    texture.levels = 1;
    texture.blockBytes = 0;
    texture.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    texture.pixels.reserve(std::size_t(texture.width) * texture.height * 4);
    const auto* pixels = static_cast<const std::uint8_t*>(rgba->pixels);
    const std::size_t rowBytes = std::size_t(texture.width) * 4;
    for (unsigned row = 0; row < texture.height; ++row) {
        const auto* start = pixels + std::size_t(row) * std::size_t(rgba->pitch);
        texture.pixels.insert(texture.pixels.end(), start, start + rowBytes);
    }
    return texture;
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
    if (bytes.size() >= 2 && bytes[0] == 'B' && bytes[1] == 'M')
        return DecodeEncodedImage(bytes, path, false);
    if (bytes.size() >= 8 && std::memcmp(bytes.data(), "\x89PNG\r\n\x1a\n", 8) == 0)
        return DecodeEncodedImage(bytes, path, true);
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
    const auto bpp = Read32(bytes, 88);
    const auto rMask = Read32(bytes, 92);
    const auto gMask = Read32(bytes, 96);
    const auto bMask = Read32(bytes, 100);
    const auto aMask = Read32(bytes, 104);
    const bool argb4444 = !(flags & 4) && bpp == 16 &&
        rMask == 0xf00 && gMask == 0xf0 && bMask == 0xf && aMask == 0xf000;
    const bool bgr24 = !(flags & 4) && bpp == 24 && gMask == 0xff00 &&
        ((rMask == 0xff0000 && bMask == 0xff) || (rMask == 0xff && bMask == 0xff0000));
    const bool lum8 = !(flags & 4) && bpp == 8 && ((flags & 0x20000) || rMask == 0xff);
    const bool alpha8 = !(flags & 4) && bpp == 8 && !lum8 && ((flags & 0x2) || aMask == 0xff);
    if ((flags & 4) && fourcc == "DXT1") {
        texture.format = SDL_GPU_TEXTUREFORMAT_BC1_RGBA_UNORM;
        texture.blockBytes = 8;
    } else if ((flags & 4) && (fourcc == "DXT3" || fourcc == "DXT5")) {
        texture.format = fourcc == "DXT3" ? SDL_GPU_TEXTUREFORMAT_BC2_RGBA_UNORM : SDL_GPU_TEXTUREFORMAT_BC3_RGBA_UNORM;
        texture.blockBytes = 16;
    } else if (!(flags & 4) && bpp == 32 && gMask == 0xff00 && (rMask == 0xff || rMask == 0xff0000)) {
        const bool rgba = rMask == 0xff;
        texture.format = rgba ? SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM : SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM;
    } else if (argb4444 || bgr24 || lum8 || alpha8) {
        texture.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
        texture.blockBytes = 0;
    } else {
        throw std::runtime_error("Unsupported DDS pixel format: " + path.string());
    }
    const unsigned srcBytesPerPixel = argb4444 ? 2u : bgr24 ? 3u : (lum8 || alpha8) ? 1u : 4u;
    auto width = texture.width;
    auto height = texture.height;
    auto end = std::size_t{128};
    for (unsigned level = 0; level < texture.levels; ++level) {
        end += texture.blockBytes ? std::size_t(LevelSize(texture, width, height))
                                  : std::size_t(width) * height * srcBytesPerPixel;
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
    } else if (bgr24) {
        texture.pixels.reserve(((end - 128) / 3) * 4);
        const bool swapRb = rMask == 0xff0000;
        for (std::size_t i = 128; i + 2 < end; i += 3) {
            texture.pixels.push_back(swapRb ? bytes[i + 2] : bytes[i]);
            texture.pixels.push_back(bytes[i + 1]);
            texture.pixels.push_back(swapRb ? bytes[i] : bytes[i + 2]);
            texture.pixels.push_back(255);
        }
    } else if (lum8) {
        texture.pixels.reserve((end - 128) * 4);
        for (std::size_t i = 128; i < end; ++i) {
            const auto v = bytes[i];
            texture.pixels.push_back(v);
            texture.pixels.push_back(v);
            texture.pixels.push_back(v);
            texture.pixels.push_back(255);
        }
    } else if (alpha8) {
        texture.pixels.reserve((end - 128) * 4);
        for (std::size_t i = 128; i < end; ++i) {
            texture.pixels.push_back(255);
            texture.pixels.push_back(255);
            texture.pixels.push_back(255);
            texture.pixels.push_back(bytes[i]);
        }
    } else {
        texture.pixels.assign(bytes.begin() + 128, bytes.begin() + end);
    }
    if (!texture.blockBytes && srcBytesPerPixel == 4 && !aMask)
        for (std::size_t i = 3; i < texture.pixels.size(); i += 4) texture.pixels[i] = 255;
    return texture;
}

namespace {

struct Rgb8 {
    int r, g, b;
};

Rgb8 UnpackRgb565(unsigned bits)
{
    const int r5 = int((bits >> 11) & 31);
    const int g6 = int((bits >> 5) & 63);
    const int b5 = int(bits & 31);
    return {(r5 << 3) | (r5 >> 2), (g6 << 2) | (g6 >> 4), (b5 << 3) | (b5 >> 2)};
}

unsigned PackRgb565(int r, int g, int b)
{
    const unsigned r5 = unsigned((std::clamp(r, 0, 255) * 31 + 127) / 255);
    const unsigned g6 = unsigned((std::clamp(g, 0, 255) * 63 + 127) / 255);
    const unsigned b5 = unsigned((std::clamp(b, 0, 255) * 31 + 127) / 255);
    return (r5 << 11) | (g6 << 5) | b5;
}

void DecodeBc1Level0(const std::uint8_t* src, unsigned width, unsigned height, std::vector<std::uint8_t>& rgb)
{
    rgb.resize(std::size_t(width) * height * 3);
    const unsigned blocksX = width / 4;
    const unsigned blocksY = height / 4;
    for (unsigned by = 0; by < blocksY; ++by) {
        for (unsigned bx = 0; bx < blocksX; ++bx) {
            const auto* block = src + (std::size_t(by) * blocksX + bx) * 8;
            const unsigned first = block[0] | (unsigned(block[1]) << 8);
            const unsigned second = block[2] | (unsigned(block[3]) << 8);
            const auto c0 = UnpackRgb565(first);
            const auto c1 = UnpackRgb565(second);
            std::array<Rgb8, 4> palette{};
            palette[0] = c0;
            palette[1] = c1;
            if (first > second) {
                palette[2] = {(2 * c0.r + c1.r + 1) / 3, (2 * c0.g + c1.g + 1) / 3, (2 * c0.b + c1.b + 1) / 3};
                palette[3] = {(c0.r + 2 * c1.r + 1) / 3, (c0.g + 2 * c1.g + 1) / 3, (c0.b + 2 * c1.b + 1) / 3};
            } else {
                palette[2] = {(c0.r + c1.r + 1) / 2, (c0.g + c1.g + 1) / 2, (c0.b + c1.b + 1) / 2};
                palette[3] = {0, 0, 0};
            }
            for (unsigned j = 0; j < 4; ++j) {
                const unsigned codes = block[4 + j];
                const unsigned y = by * 4 + j;
                for (unsigned i = 0; i < 4; ++i) {
                    const auto& c = palette[(codes >> (2 * i)) & 3];
                    auto* dst = rgb.data() + (std::size_t(y) * width + bx * 4 + i) * 3;
                    dst[0] = std::uint8_t(c.r);
                    dst[1] = std::uint8_t(c.g);
                    dst[2] = std::uint8_t(c.b);
                }
            }
        }
    }
}

void DownsampleRgbBox(const std::vector<std::uint8_t>& src, unsigned sw, unsigned sh,
    std::vector<std::uint8_t>& dst, unsigned dw, unsigned dh)
{
    dst.resize(std::size_t(dw) * dh * 3);
    if (sw >= 2 && sh >= 2 && (sw & 1u) == 0 && (sh & 1u) == 0) {
        const std::size_t rowStride = std::size_t(sw) * 3;
        for (unsigned y = 0; y < dh; ++y) {
            const auto* r0 = src.data() + std::size_t(2 * y) * rowStride;
            const auto* r1 = r0 + rowStride;
            auto* out = dst.data() + std::size_t(y) * dw * 3;
            for (unsigned x = 0; x < dw; ++x) {
                const std::size_t sx = std::size_t(x) * 6;
                out[0] = std::uint8_t((int(r0[sx + 0]) + r0[sx + 3] + r1[sx + 0] + r1[sx + 3] + 2) >> 2);
                out[1] = std::uint8_t((int(r0[sx + 1]) + r0[sx + 4] + r1[sx + 1] + r1[sx + 4] + 2) >> 2);
                out[2] = std::uint8_t((int(r0[sx + 2]) + r0[sx + 5] + r1[sx + 2] + r1[sx + 5] + 2) >> 2);
                out += 3;
            }
        }
        return;
    }
    for (unsigned y = 0; y < dh; ++y) {
        const unsigned sy0 = std::min(2 * y, sh - 1);
        const unsigned sy1 = std::min(2 * y + 1, sh - 1);
        const auto* row0 = src.data() + std::size_t(sy0) * sw * 3;
        const auto* row1 = src.data() + std::size_t(sy1) * sw * 3;
        auto* out = dst.data() + std::size_t(y) * dw * 3;
        for (unsigned x = 0; x < dw; ++x) {
            const std::size_t sx0 = std::min(2 * x, sw - 1) * 3;
            const std::size_t sx1 = std::min(2 * x + 1, sw - 1) * 3;
            for (unsigned c = 0; c < 3; ++c) {
                out[x * 3 + c] = std::uint8_t((int(row0[sx0 + c]) + row0[sx1 + c]
                    + row1[sx0 + c] + row1[sx1 + c] + 2) >> 2);
            }
        }
    }
}

void EncodeBc1Level(const std::vector<std::uint8_t>& rgb, unsigned width, unsigned height, std::uint8_t* dest)
{
    const unsigned blocksX = (width + 3) / 4;
    const unsigned blocksY = (height + 3) / 4;
    for (unsigned by = 0; by < blocksY; ++by) {
        for (unsigned bx = 0; bx < blocksX; ++bx) {
            std::array<Rgb8, 16> texels{};
            int minR = 255, minG = 255, minB = 255;
            int maxR = 0, maxG = 0, maxB = 0;
            int sumR = 0, sumG = 0, sumB = 0;
            for (unsigned j = 0; j < 4; ++j) {
                const unsigned y = (by * 4 + j) % height;
                const auto* row = rgb.data() + std::size_t(y) * width * 3;
                for (unsigned i = 0; i < 4; ++i) {
                    const unsigned x = (bx * 4 + i) % width;
                    const auto* p = row + std::size_t(x) * 3;
                    const int r = p[0], g = p[1], b = p[2];
                    texels[j * 4 + i] = {r, g, b};
                    minR = std::min(minR, r); maxR = std::max(maxR, r); sumR += r;
                    minG = std::min(minG, g); maxG = std::max(maxG, g); sumG += g;
                    minB = std::min(minB, b); maxB = std::max(maxB, b); sumB += b;
                }
            }
            std::int64_t covRG = 0, covRB = 0;
            for (const auto& t : texels) {
                const std::int64_t dr = 16 * t.r - sumR;
                covRG += dr * (16 * t.g - sumG);
                covRB += dr * (16 * t.b - sumB);
            }
            const bool invG = covRG < 0;
            const bool invB = covRB < 0;
            const int inR = (maxR - minR) >> 4;
            const int inG = (maxG - minG) >> 4;
            const int inB = (maxB - minB) >> 4;
            const int loR = minR + inR, hiR = maxR - inR;
            const int loG = minG + inG, hiG = maxG - inG;
            const int loB = minB + inB, hiB = maxB - inB;
            unsigned first = PackRgb565(hiR, invG ? loG : hiG, invB ? loB : hiB);
            unsigned second = PackRgb565(loR, invG ? hiG : loG, invB ? hiB : loB);
            if (first < second) std::swap(first, second);
            dest[0] = std::uint8_t(first);
            dest[1] = std::uint8_t(first >> 8);
            dest[2] = std::uint8_t(second);
            dest[3] = std::uint8_t(second >> 8);
            if (first == second) {
                std::fill_n(dest + 4, 4, std::uint8_t(0));
            } else {
                const auto c0 = UnpackRgb565(first);
                const auto c1 = UnpackRgb565(second);
                const float dr = float(c1.r - c0.r);
                const float dg = float(c1.g - c0.g);
                const float db = float(c1.b - c0.b);
                const float wr = 3.0f * dr, wg = 6.0f * dg, wb = db;
                const float denom = wr * dr + wg * dg + wb * db;
                if (denom <= 0.0f) {
                    std::fill_n(dest + 4, 4, std::uint8_t(0));
                } else {
                    const float inv = 3.0f / denom;
                    static constexpr unsigned codeMap[4] = {0u, 2u, 3u, 1u};
                    for (unsigned j = 0; j < 4; ++j) {
                        unsigned codes = 0;
                        for (unsigned i = 0; i < 4; ++i) {
                            const auto& t = texels[j * 4 + i];
                            const float proj = (float(t.r - c0.r) * wr + float(t.g - c0.g) * wg + float(t.b - c0.b) * wb) * inv;
                            const unsigned step = proj <= 0.5f ? 0u : (proj < 1.5f ? 1u : (proj < 2.5f ? 2u : 3u));
                            codes |= codeMap[step] << (2 * i);
                        }
                        dest[4 + j] = std::uint8_t(codes);
                    }
                }
            }
            dest += 8;
        }
    }
}

} // namespace

void GenerateTerrainMipChain(TextureData& image)
{
    if (image.width < 4 || image.height < 4 || image.levels != 1 ||
        (image.width & (image.width - 1)) != 0 || (image.height & (image.height - 1)) != 0)
        return;
    const unsigned levels = MipCount(image.width, image.height);
    if (levels <= 1) return;

    const bool bc1 = image.format == SDL_GPU_TEXTUREFORMAT_BC1_RGBA_UNORM && image.blockBytes == 8;
    const bool rgba = !image.blockBytes &&
        (image.format == SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM || image.format == SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM);
    if (!bc1 && !rgba) return;

    const std::size_t baseBytes = LevelSize(image, image.width, image.height);
    if (image.pixels.size() != baseBytes) return;

    std::size_t totalBytes = 0;
    for (unsigned i = 0; i < levels; ++i)
        totalBytes += LevelSize(image, std::max(1u, image.width >> i), std::max(1u, image.height >> i));

    if (bc1) {
        std::vector<std::uint8_t> rgb, nextRgb;
        DecodeBc1Level0(image.pixels.data(), image.width, image.height, rgb);
        image.pixels.resize(totalBytes);
        std::size_t offset = baseBytes;
        unsigned pw = image.width, ph = image.height;
        for (unsigned level = 1; level < levels; ++level) {
            const unsigned nw = std::max(1u, pw / 2), nh = std::max(1u, ph / 2);
            DownsampleRgbBox(rgb, pw, ph, nextRgb, nw, nh);
            EncodeBc1Level(nextRgb, nw, nh, image.pixels.data() + offset);
            offset += LevelSize(image, nw, nh);
            rgb.swap(nextRgb);
            pw = nw;
            ph = nh;
        }
        image.levels = levels;
        return;
    }

    image.pixels.resize(totalBytes);
    std::size_t srcOffset = 0;
    std::size_t dstOffset = baseBytes;
    unsigned pw = image.width, ph = image.height;
    for (unsigned level = 1; level < levels; ++level) {
        const unsigned nw = std::max(1u, pw / 2), nh = std::max(1u, ph / 2);
        const auto* src = image.pixels.data() + srcOffset;
        auto* dst = image.pixels.data() + dstOffset;
        for (unsigned y = 0; y < nh; ++y) {
            const unsigned sy0 = std::min(2 * y, ph - 1);
            const unsigned sy1 = std::min(2 * y + 1, ph - 1);
            for (unsigned x = 0; x < nw; ++x) {
                const unsigned sx0 = std::min(2 * x, pw - 1);
                const unsigned sx1 = std::min(2 * x + 1, pw - 1);
                const auto* p00 = src + (std::size_t(sy0) * pw + sx0) * 4;
                const auto* p10 = src + (std::size_t(sy0) * pw + sx1) * 4;
                const auto* p01 = src + (std::size_t(sy1) * pw + sx0) * 4;
                const auto* p11 = src + (std::size_t(sy1) * pw + sx1) * 4;
                auto* out = dst + (std::size_t(y) * nw + x) * 4;
                for (unsigned c = 0; c < 4; ++c)
                    out[c] = std::uint8_t((int(p00[c]) + p10[c] + p01[c] + p11[c] + 2) >> 2);
            }
        }
        srcOffset = dstOffset;
        dstOffset += LevelSize(image, nw, nh);
        pw = nw;
        ph = nh;
    }
    image.levels = levels;
}

} // namespace orbiter::vulkan
