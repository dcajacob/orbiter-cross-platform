// BC1 endpoint optimization adapted from Microsoft DirectXTex, BC.cpp.
// Copyright (c) Microsoft Corporation. Licensed under the MIT License.
#include "MeshMipmaps.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace orbiter::vulkan {
namespace {

using Byte = std::uint8_t;
struct Rgb {
    float r{}, g{}, b{};
    Rgb() = default;
    Rgb(float r, float g, float b) : r(r), g(g), b(b) {}
    Rgb operator+(Rgb c) const { return {r+c.r, g+c.g, b+c.b}; }
    Rgb operator-(Rgb c) const { return {r-c.r, g-c.g, b-c.b}; }
    Rgb operator*(float s) const { return {r*s, g*s, b*s}; }
};
float Dot(Rgb a, Rgb b) { return a.r*b.r + a.g*b.g + a.b*b.b; }

struct Texel { Rgb rgb; float alpha; };
using Block = std::array<Texel, 16>;

Rgb Unpack565(unsigned bits)
{
    return Rgb((bits >> 11) * (1.f/31), ((bits >> 5) & 63) * (1.f/63), (bits & 31) * (1.f/31));
}

unsigned Pack565(Rgb c)
{
    auto channel = [](float v, unsigned max) { return unsigned(std::clamp(v, 0.f, 1.f) * max + .5f); };
    return (channel(c.r, 31) << 11) | (channel(c.g, 63) << 5) | channel(c.b, 31);
}

Block DecodeBlock(const Byte* data)
{
    const unsigned first = data[0] | (data[1] << 8), second = data[2] | (data[3] << 8);
    const auto a = Unpack565(first), b = Unpack565(second);
    const Texel palette[] = {{a, 1}, {b, 1}, {first > second ? a + (b-a)*(1.f/3) : a + (b-a)*.5f, 1},
        first > second ? Texel{a + (b-a)*(2.f/3), 1} : Texel{}};
    Block out;
    for (unsigned i = 0; i < out.size(); ++i)
        out[i] = palette[(data[4 + i/4] >> (2*(i%4))) & 3];
    return out;
}

Rgb Weight(Rgb c) { return Rgb(c.r * (.2125f/.7154f), c.g, c.b * (.0721f/.7154f)); }
Rgb Unweight(Rgb c) { return Rgb(c.r * (.7154f/.2125f), c.g, c.b * (.7154f/.0721f)); }

// Fit a three- or four-colour ramp in perceptually weighted RGB space.
std::pair<Rgb, Rgb> FitEndpoints(const Block& block, unsigned intervals)
{
    std::array<Rgb, 16> points;
    Rgb low = Weight({1, 1, 1}), high{};
    for (unsigned i = 0; i < points.size(); ++i) {
        points[i] = Weight(Unpack565(Pack565(block[i].rgb)));
        const auto p = points[i];
        low = {std::min(low.r, p.r), std::min(low.g, p.g), std::min(low.b, p.b)};
        high = {std::max(high.r, p.r), std::max(high.g, p.g), std::max(high.b, p.b)};
    }
    // Choose the bounding-box diagonal with the greatest projected variance.
    const auto center = (high + low) * .5f, extent = high - low;
    if (Dot(extent, extent) < std::numeric_limits<float>::min())
        return {Unweight(low), Unweight(high)};
    const auto direction = extent * (1.f/Dot(extent, extent));
    std::array<float, 4> variance{};
    for (auto point : points) {
        const auto d = point - center;
        const float r = d.r * direction.r, g = d.g * direction.g, b = d.b * direction.b;
        const float projections[] = {r+g+b, r+g-b, r-g+b, r-g-b};
        for (unsigned i = 0; i < variance.size(); ++i) variance[i] += projections[i]*projections[i];
    }
    const auto diagonal = std::max_element(variance.begin(), variance.end()) - variance.begin();
    if (diagonal & 1) std::swap(low.b, high.b);
    if (diagonal & 2) std::swap(low.g, high.g);

    // Alternate nearest-ramp assignment and endpoint refinement (DirectXTex OptimizeRGB).
    for (unsigned iteration = 0; iteration < 8; ++iteration) {
        const auto axis = high - low;
        const float lengthSquared = Dot(axis, axis);
        if (lengthSquared < 1.f/4096) break;
        const auto projection = axis * (intervals / lengthSquared);
        Rgb lowError{}, highError{};
        float lowWeight = 0, highWeight = 0;
        for (auto point : points) {
            const unsigned step = unsigned(std::clamp(Dot(point-low, projection), 0.f, float(intervals)) + .5f);
            const float t = float(step) / intervals, s = float(intervals-step) / intervals;
            const auto error = low*s + high*t - point;
            lowError = lowError + error*s;
            highError = highError + error*t;
            lowWeight += s*s;
            highWeight += t*t;
        }
        if (lowWeight) low = low - lowError*(1.f/lowWeight);
        if (highWeight) high = high - highError*(1.f/highWeight);
        const auto small = [](Rgb e) {
            return std::max({std::abs(e.r), std::abs(e.g), std::abs(e.b)}) < 1.f/32;
        };
        if (small(lowError) && small(highError)) break;
    }
    return {Unweight(low), Unweight(high)};
}

void EncodeBlock(const Block& block, Byte* out)
{
    const bool cutout = std::any_of(block.begin(), block.end(), [](Texel p) { return p.alpha < .5f; });
    const unsigned intervals = cutout ? 2 : 3;
    auto [low, high] = FitEndpoints(block, intervals);
    unsigned first = Pack565(low), second = Pack565(high);
    if (cutout != (first <= second)) std::swap(first, second);
    out[0] = Byte(first); out[1] = Byte(first >> 8);
    out[2] = Byte(second); out[3] = Byte(second >> 8);
    const auto a = Weight(Unpack565(first)), axis = Weight(Unpack565(second)) - a;
    const auto projection = first == second ? Rgb{} : axis * (intervals / Dot(axis, axis));
    constexpr unsigned opaqueCodes[] = {0, 2, 3, 1}, cutoutCodes[] = {0, 2, 1};
    for (unsigned y = 0; y < 4; ++y) {
        unsigned codes = 0;
        for (unsigned x = 0; x < 4; ++x) {
            const auto& p = block[y*4+x];
            const auto step = unsigned(std::clamp(Dot(Weight(p.rgb)-a, projection), 0.f, float(intervals)) + .5f);
            const unsigned code = p.alpha < .5f ? 3 : (cutout ? cutoutCodes[step] : opaqueCodes[step]);
            codes |= code << (2*x);
        }
        out[4+y] = Byte(codes);
    }
}

} // namespace

void FilterBc1Mip(const std::uint8_t* source, unsigned width, unsigned height, std::uint8_t* dest)
{
    const unsigned w = std::max(1u, width/2), h = std::max(1u, height/2);
    // A destination block covers only a few source blocks, even on odd-sized mips.
    struct CachedBlock { const Byte* address = nullptr; Block texels; };
    std::array<CachedBlock, 16> cache{};
    auto sample = [&](unsigned x, unsigned y) {
        const auto* address = source + 8 * ((y/4)*((width+3)/4) + x/4);
        auto& cached = cache[((y/4)%4)*4 + (x/4)%4];
        if (address != cached.address) cached = {address, DecodeBlock(address)};
        return cached.texels[(y%4)*4 + x%4];
    };
    // Integrate the source footprint in integer units of 1/w by 1/h. This
    // includes the last row and column for odd sizes and works on 1D tails.
    auto filter = [&](unsigned x, unsigned y) {
        const unsigned left = x*width, right = left+width, top = y*height, bottom = top+height;
        Texel sum{};
        for (unsigned sy = top/h; sy*h < bottom; ++sy) {
            const unsigned dy = std::min(bottom, (sy+1)*h) - std::max(top, sy*h);
            for (unsigned sx = left/w; sx*w < right; ++sx) {
                const unsigned dx = std::min(right, (sx+1)*w) - std::max(left, sx*w);
                const float weight = float(dx)*dy;
                const auto texel = sample(sx, sy);
                sum.rgb = sum.rgb + texel.rgb * weight;
                sum.alpha += texel.alpha * weight;
            }
        }
        const float area = float(width)*height;
        return Texel{sum.rgb*(1.f/area), sum.alpha/area};
    };
    for (unsigned y = 0; y < h; y += 4) {
        for (unsigned x = 0; x < w; x += 4) {
            Block block;
            // D3DX tiles the available texels across a partial 4x4 block.
            const unsigned cols = std::min(4u, w-x), rows = std::min(4u, h-y);
            for (unsigned j = 0; j < rows; ++j)
                for (unsigned i = 0; i < cols; ++i) block[j*4+i] = filter(x+i, y+j);
            for (unsigned j = 0; j < 4; ++j)
                for (unsigned i = 0; i < 4; ++i) block[j*4+i] = block[(j%rows)*4+(i%cols)];
            EncodeBlock(block, dest);
            dest += 8;
        }
    }
}
} // namespace orbiter::vulkan
