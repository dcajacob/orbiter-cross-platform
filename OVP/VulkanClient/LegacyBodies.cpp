// Licensed under the MIT License
#include "LegacyBodies.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <stdexcept>

namespace orbiter::vulkan {
namespace {

constexpr double kPi = 3.14159265358979323846;

std::uint32_t ReadLe32(const std::vector<std::uint8_t>& bytes, std::size_t offset)
{
    std::uint32_t value = 0;
    for (unsigned i = 0; i < 4; ++i)
        value |= std::uint32_t(bytes[offset + i]) << (i * 8);
    return value;
}

std::size_t DdsBlobLength(const std::vector<std::uint8_t>& bytes, std::size_t offset)
{
    if (offset + 128 > bytes.size() || std::memcmp(bytes.data() + offset, "DDS ", 4) != 0 ||
        ReadLe32(bytes, offset + 4) != 124)
        return 0;
    const unsigned height = ReadLe32(bytes, offset + 12);
    const unsigned width = ReadLe32(bytes, offset + 16);
    const unsigned levels = std::max(1u, ReadLe32(bytes, offset + 28));
    if (!width || !height || width > 16384 || height > 16384) return 0;

    const std::uint32_t flags = ReadLe32(bytes, offset + 80);
    std::size_t total = 128;
    if (flags & 4) {
        const char* fourcc = reinterpret_cast<const char*>(bytes.data() + offset + 84);
        unsigned blockBytes = 0;
        if (std::memcmp(fourcc, "DXT1", 4) == 0) blockBytes = 8;
        else if (std::memcmp(fourcc, "DXT3", 4) == 0 || std::memcmp(fourcc, "DXT5", 4) == 0) blockBytes = 16;
        else return 0;
        unsigned w = width, h = height;
        for (unsigned lvl = 0; lvl < levels; ++lvl) {
            total += std::size_t((w + 3) / 4) * ((h + 3) / 4) * blockBytes;
            w = std::max(1u, w / 2);
            h = std::max(1u, h / 2);
        }
    } else {
        const unsigned bpp = ReadLe32(bytes, offset + 88);
        if (bpp != 16 && bpp != 32) return 0;
        const std::size_t bytesPerPixel = bpp / 8;
        unsigned w = width, h = height;
        for (unsigned lvl = 0; lvl < levels; ++lvl) {
            total += std::size_t(w) * h * bytesPerPixel;
            w = std::max(1u, w / 2);
            h = std::max(1u, h / 2);
        }
    }
    return offset + total <= bytes.size() ? total : 0;
}

} // namespace

TextureData ReadLegacyTex(const std::filesystem::path& path)
{
    std::ifstream input(path, std::ios::binary);
    if (!input) throw std::runtime_error("Cannot open legacy texture " + path.string());
    const std::vector<std::uint8_t> bytes{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};

    std::vector<std::pair<std::size_t, std::size_t>> blobs;
    std::size_t offset = 0;
    while (offset + 128 <= bytes.size()) {
        const auto len = DdsBlobLength(bytes, offset);
        if (!len) break;
        blobs.emplace_back(offset, offset + len);
        offset += len;
    }
    if (blobs.empty())
        throw std::runtime_error("No valid DDS images in legacy texture " + path.string());

    // In Orbiter .tex archives: blob 0 is 64x64, blob 1 is 128x128,
    // and blob 2 is 256x256 full-globe (or highest resolution ring).
    const auto chosen = blobs[std::min<std::size_t>(2, blobs.size() - 1)];
    std::vector<std::uint8_t> slice(bytes.begin() + std::ptrdiff_t(chosen.first),
                                    bytes.begin() + std::ptrdiff_t(chosen.second));
    return DecodeDds(slice, path);
}

SceneMesh BuildUnitSphereMesh(const TextureData* texture, const std::array<float, 3>& tint,
    unsigned lonSegs, unsigned latSegs, bool translucent)
{
    SceneMesh mesh;
    lonSegs = std::max(8u, lonSegs);
    latSegs = std::max(4u, latSegs);
    const unsigned stride = lonSegs + 1;
    mesh.vertices.reserve(std::size_t(latSegs + 1) * stride);
    mesh.indices.reserve(std::size_t(latSegs) * lonSegs * 6);

    for (unsigned row = 0; row <= latSegs; ++row) {
        const double v = double(row) / latSegs;
        const double lat = 0.5 * kPi - v * kPi;
        const double clat = std::cos(lat);
        const double slat = std::sin(lat);
        for (unsigned col = 0; col <= lonSegs; ++col) {
            const double u = double(col) / lonSegs;
            const double lng = u * 2.0 * kPi - kPi;
            const float x = float(clat * std::cos(lng));
            const float y = float(slat);
            const float z = float(clat * std::sin(lng));
            mesh.vertices.push_back({{x, y, z}, {x, y, z}, {float(u), float(v)}});
        }
    }
    for (unsigned row = 0; row < latSegs; ++row) {
        for (unsigned col = 0; col < lonSegs; ++col) {
            const auto a = row * stride + col;
            const auto b = a + stride;
            mesh.indices.insert(mesh.indices.end(), {a, b, a + 1, a + 1, b, b + 1});
        }
    }
    if (texture) mesh.textures.push_back(texture); // slot 1 (slot 0 is reserved null/white in SceneMesh)
    MaterialUniform material{};
    material.diffuse = {tint[0], tint[1], tint[2], 1.0f};
    material.ambient = {tint[0], tint[1], tint[2], 0.0f};
    material.emission = {0.0f, 0.0f, 0.0f, 0.0f};
    material.specular = {0.0f, 0.0f, 0.0f, 0.0f};
    mesh.groups.push_back({0, unsigned(mesh.indices.size()), texture ? 1u : 0u, material,
        translucent ? DrawPass::Translucent : DrawPass::Opaque, false, 0});
    return mesh;
}

SceneMesh BuildRingMesh(const TextureData* texture, double innerRadius, double outerRadius,
    bool radial1D, unsigned segments)
{
    SceneMesh mesh;
    if (outerRadius <= innerRadius || innerRadius <= 0.0) return mesh;
    segments = std::max(16u, segments);

    if (radial1D) {
        constexpr unsigned radialSteps = 3;
        const unsigned cols = segments + 1;
        mesh.vertices.reserve(std::size_t(radialSteps + 1) * cols);
        mesh.indices.reserve(std::size_t(radialSteps) * segments * 6);
        for (unsigned rIdx = 0; rIdx <= radialSteps; ++rIdx) {
            const double t = double(rIdx) / radialSteps;
            const float rad = float(innerRadius + (outerRadius - innerRadius) * t);
            for (unsigned i = 0; i <= segments; ++i) {
                const double phi = 2.0 * kPi * i / segments;
                const float c = float(std::cos(phi));
                const float s = float(std::sin(phi));
                mesh.vertices.push_back({{rad * c, 0.0f, rad * s}, {0.0f, 1.0f, 0.0f}, {float(t), 0.5f}});
            }
        }
        for (unsigned rIdx = 0; rIdx < radialSteps; ++rIdx) {
            for (unsigned i = 0; i < segments; ++i) {
                const auto a = rIdx * cols + i;
                const auto b = a + cols;
                mesh.indices.insert(mesh.indices.end(), {a, a + 1, b, a + 1, b + 1, b});
            }
        }
    } else {
        // Legacy *_ring.tex stores an arc wedge mapped via RingMgr.cpp chord coordinates.
        const unsigned nsect = std::min(48u, std::max(16u, segments & ~1u));
        const unsigned count = nsect + 1;
        const double alpha = kPi / double(nsect);
        const float nrad = float(outerRadius / std::cos(alpha));
        const float irad = float(innerRadius);
        const float fo = float(0.5 * (1.0 - outerRadius / nrad));
        const float fi = float(0.5 * (1.0 - innerRadius / nrad));
        mesh.vertices.reserve(2 * count);
        mesh.indices.reserve(6 * nsect);
        for (unsigned i = 0; i < count; ++i) {
            const double phi = i * 2.0 * alpha;
            const float c = float(std::cos(phi));
            const float s = float(std::sin(phi));
            const float tuOut = (i & 1) ? 1.0f - fo : fo;
            const float tuIn = (i & 1) ? 1.0f - fi : fi;
            mesh.vertices.push_back({{nrad * c, 0.0f, nrad * s}, {0.0f, 1.0f, 0.0f}, {tuOut, 0.0f}});
            mesh.vertices.push_back({{irad * c, 0.0f, irad * s}, {0.0f, 1.0f, 0.0f}, {tuIn, 1.0f}});
            if (i + 1 < count) {
                const auto base = i * 2;
                mesh.indices.insert(mesh.indices.end(), {base, base + 1, base + 2, base + 3, base + 2, base + 1});
            }
        }
    }

    if (texture) mesh.textures.push_back(texture);
    MaterialUniform material{};
    material.diffuse = {1.0f, 1.0f, 1.0f, 1.0f};
    material.ambient = {0.05f, 0.05f, 0.05f, 0.0f};
    mesh.groups.push_back({0, unsigned(mesh.indices.size()), texture ? 1u : 0u, material, DrawPass::Translucent, false, 0});
    return mesh;
}

SceneUniform MakeDirectionUniform(const SceneFrame& camera, double horizontal, double vertical,
    float pointSize, float skyFade)
{
    SceneUniform u{};
    for (unsigned i = 0; i < 3; ++i) {
        // World vector (e.g., star direction) is in global ecliptic frame.
        u.projection[4 * 0 + i] = float(horizontal * camera.axes[0].data[i]);
        u.projection[4 * 1 + i] = float(vertical * camera.axes[1].data[i]);
        u.projection[4 * 2 + i] = 0.0f;
        u.projection[4 * 3 + i] = float(camera.axes[2].data[i]);
    }
    // Note: above put column-major vs row-major wrong! Check MakeUniform in OrbiterScene.cpp:
    // uniform.projection[4 * i + row]! Fix below!
    (void)u;
    SceneUniform out{};
    for (unsigned col = 0; col < 3; ++col) {
        VECTOR3 unit{};
        unit.data[col] = 1.0;
        out.projection[4 * col + 0] = float(horizontal * Dot(unit, camera.axes[0]));
        out.projection[4 * col + 1] = float(vertical * Dot(unit, camera.axes[1]));
        out.projection[4 * col + 2] = 0.0f;
        out.projection[4 * col + 3] = float(Dot(unit, camera.axes[2]));
    }
    out.light[3] = skyFade;
    out.eye[3] = pointSize;
    return out;
}

SceneUniform MakeScaledBodyUniform(const SceneFrame& body, const SceneFrame& camera, const VECTOR3& sun,
    double horizontal, double vertical, double radius, float globalAmbient)
{
    SceneUniform uniform{};
    const auto eye = body.ToLocal(camera.origin);
    const double invRadius = radius > 0.0 ? 1.0 / radius : 1.0;
    uniform.eye[0] = float(eye.x * invRadius);
    uniform.eye[1] = float(eye.y * invRadius);
    uniform.eye[2] = float(eye.z * invRadius);
    const auto displacement = Subtract(body.origin, camera.origin);
    const auto sunlight = Subtract(sun, body.origin);
    const double distance = std::sqrt(Dot(sunlight, sunlight));
    constexpr double nearPlane = 0.1;

    for (unsigned i = 0; i < 4; ++i) {
        const auto v = i == 3 ? displacement : Scale(body.axes[i], radius);
        const auto z = Dot(v, camera.axes[2]);
        uniform.projection[4 * i + 0] = float(horizontal * Dot(v, camera.axes[0]));
        uniform.projection[4 * i + 1] = float(vertical * Dot(v, camera.axes[1]));
        uniform.projection[4 * i + 2] = i == 3 ? float(nearPlane) : 0.0f;
        uniform.projection[4 * i + 3] = float(z);
        if (i < 3) uniform.light[i] = distance > 0.0 ? float(Dot(body.axes[i], sunlight) / distance) : 0.0f;
    }
    uniform.lighting[0] = 1.0f;
    uniform.lighting[1] = globalAmbient;
    uniform.lighting[2] = globalAmbient;
    return uniform;
}

} // namespace orbiter::vulkan
