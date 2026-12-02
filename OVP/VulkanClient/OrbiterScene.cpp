// Licensed under the MIT License
#include "OrbiterScene.h"
#include "LegacyBodies.h"
#include "../OGLClient/CockpitGlass.h"
#include "../D3D9Client/Native/OrbitalLight.h"
#include "OrbiterPlanetData.h"
#ifdef ORBITER_DXVK_NATIVE
#include "../D3D9Client/Native/VesselMaterials.h"
#endif

#include <algorithm>
#include <cmath>
#include <cctype>
#include <charconv>
#include <cstdlib>
#include <limits>
#include <cstring>
#include <iostream>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <type_traits>

#ifndef _WIN32
#include "Base.h"
#include "Planet.h"
#include "Production/NativeInterpreterSdk.h"
#include "Production/OrbitalVesselLight.h"
#endif

namespace orbiter::vulkan {
namespace {

constexpr auto defaultIndex = std::numeric_limits<std::uint32_t>::max();
constexpr auto inheritedIndex = defaultIndex - 1;

SceneUniform MakeUniform(const SceneFrame& frame, const SceneFrame& camera, const VECTOR3& sun,
    double horizontal, double vertical)
{
    SceneUniform uniform{};
    const auto eye = frame.ToLocal(camera.origin);
    uniform.eye[0] = float(eye.x);
    uniform.eye[1] = float(eye.y);
    uniform.eye[2] = float(eye.z);
    const auto displacement = Subtract(frame.origin, camera.origin);
    const auto sunlight = Subtract(sun, frame.origin);
    const double distance = std::sqrt(Dot(sunlight, sunlight));
    constexpr double nearPlane = 0.1;

    for (unsigned i = 0; i < 4; ++i) {
        const auto& v = i == 3 ? displacement : frame.axes[i];
        const auto z = Dot(v, camera.axes[2]);
        uniform.projection[4 * i] = float(horizontal * Dot(v, camera.axes[0]));
        uniform.projection[4 * i + 1] = float(vertical * Dot(v, camera.axes[1]));
        // Reverse Z preserves floating-point depth precision for distant ground and its shadow.
        uniform.projection[4 * i + 2] = i == 3 ? float(nearPlane) : 0.0f;
        uniform.projection[4 * i + 3] = float(z);
        if (i < 3) uniform.light[i] = distance > 0 ? float(Dot(v, sunlight) / distance) : 0.0f;
    }
    return uniform;
}

std::array<float, 4> BodyHazeColor(OBJHANDLE body)
{
    std::array<float, 4> hazeColor{0.42f, 0.61f, 0.80f, 0.0f};
    if (!body || !oapiPlanetHasAtmosphere(body)) return hazeColor;
    char name[256]{};
    oapiGetObjectName(body, name, sizeof(name) - 1);
    if (std::strcmp(name, "Earth") == 0) return {0.42f, 0.61f, 0.80f, 1.0f};
    const auto* atm = oapiGetPlanetAtmConstants(body);
    if (!atm) return hazeColor;
    const auto* haze = static_cast<const VECTOR3*>(oapiGetObjectParam(body, OBJPRM_PLANET_HAZECOLOUR));
    const VECTOR3 c = haze ? Scale(Add(atm->color0, *haze), 0.5) : atm->color0;
    return {float(std::clamp(c.x, 0.0, 1.0)), float(std::clamp(c.y, 0.0, 1.0)),
            float(std::clamp(c.z, 0.0, 1.0)), 1.0f};
}

float SurfaceAtmosphericAmbient(OBJHANDLE body, double elevation, float globalAmbient)
{
    if (!body || !oapiPlanetHasAtmosphere(body)) return globalAmbient;
    const auto* atm = oapiGetPlanetAtmConstants(body);
    if (!atm) return globalAmbient;
    const float density = float(std::log1p(std::max(0.0, atm->rho0)));
    const float amb0 = std::min(0.7f, density * 0.4f);
    const float twilight = amb0 * std::clamp((float(elevation) + 0.242f) / 0.342f, 0.0f, 1.0f) - 0.05f;
    return std::max(globalAmbient, twilight);
}

std::array<float, 4> SolarAtmosphericColor(const BodyView& view, double radius, double dist, double zenithCos)
{
    std::array<float, 4> color{1.0f, 1.0f, 1.0f, 1.0f};
    if (!view.atmosphere || view.atmScatter[3] <= 0.0f || radius <= 0.0 || dist <= 0.0) return color;
    const double rKm = dist * 0.001, Rkm = radius * 0.001;
    const double topKm = double(view.atmScatter[3]);
    const double hScale = std::max(1.0, double(view.atmColor[3]));
    const double dustScale = std::max(0.5, 0.25 * hScale);
    const double altKm = rKm - Rkm;
    const double closestKm = rKm * std::sqrt(std::max(0.0, 1.0 - zenithCos * zenithCos)) - Rkm;
    if (altKm > topKm && (zenithCos >= 0.0 || closestKm >= topKm)) return color;
    double startR = rKm, outward = zenithCos, lenKm = 0.0, mult = 1.0;
    if (altKm <= topKm) {
        const double b = rKm * outward;
        const double exitR = Rkm + topKm;
        lenKm = std::max(0.0, std::sqrt(std::max(0.0, b * b + (exitR - rKm) * (exitR + rKm))) - b);
    } else {
        startR = Rkm + std::max(0.0, closestKm);
        const double exitR = Rkm + topKm;
        lenKm = std::sqrt(std::max(0.0, (exitR - startR) * (exitR + startR)));
        outward = 0.0;
        mult = 2.0;
    }
    if (lenKm <= 0.0) return color;
    const double stepKm = lenKm / 7.0;
    double raySum = 0.0, mieSum = 0.0;
    for (int i = 0; i < 7; ++i) {
        const double d = (i + 0.5) * stepKm;
        const double h = std::max(0.0, std::sqrt(std::max(0.0, startR * startR + d * (2.0 * startR * outward + d))) - Rkm);
        raySum += std::exp(-std::min(20.0, h / hScale));
        mieSum += std::exp(-std::min(20.0, h / dustScale));
    }
    double peak = 0.0;
    for (int c = 0; c < 3; ++c) {
        const double depth = double(view.atmScatter[c]) * (raySum + 0.35 * mieSum) * (mult * stepKm);
        color[c] = float(std::exp(-depth));
        peak = std::max(peak, double(color[c]));
    }
    if (peak > 1e-4 && peak < 1.0) {
        for (int c = 0; c < 3; ++c) color[c] /= float(peak);
    }
    return color;
}

} // namespace

OrbiterScene::~OrbiterScene()
{
    Close();
}

SURFHANDLE OrbiterScene::Load(const std::filesystem::path& path)
{
    for (auto& entry : surfaces_) {
        if (entry.second->path == path) {
            ++entry.second->references;
            return entry.first;
        }
    }
    auto suffix = path.extension().string();
    std::transform(suffix.begin(), suffix.end(), suffix.begin(),
        [](unsigned char c) { return char(std::tolower(c)); });
    if (suffix == ".dds") return Add(ReadDds(path));
    if (suffix != ".bmp" && suffix != ".png") return nullptr;
    const auto load = suffix == ".png" ? SDL_LoadPNG : SDL_LoadBMP;
    std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> source(load(path.string().c_str()), SDL_DestroySurface);
    if (!source) return nullptr;
    std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> image(
        SDL_ConvertSurface(source.get(), SDL_PIXELFORMAT_RGBA32), SDL_DestroySurface);
    if (!image) return nullptr;
    TextureData data;
    data.path = path;
    data.width = unsigned(image->w);
    data.height = unsigned(image->h);
    const auto* pixels = static_cast<const std::uint8_t*>(image->pixels);
    for (unsigned row = 0; row < data.height; ++row) {
        const auto* start = pixels + row * image->pitch;
        data.pixels.insert(data.pixels.end(), start, start + 4 * data.width);
    }
    return Add(std::move(data));
}

SURFHANDLE OrbiterScene::Create(unsigned width, unsigned height)
{
    if (!width || !height || width > 16384 || height > 16384) return nullptr;
    TextureData data;
    data.width = width;
    data.height = height;
    data.pixels.resize(std::size_t(width) * height * 4);
    return Add(std::move(data));
}

SURFHANDLE OrbiterScene::Add(TextureData data)
{
    auto resource = std::make_unique<TextureData>(std::move(data));
    auto* handle = resource.get();
    surfaces_.emplace(handle, std::move(resource));
    return handle;
}

const TextureData* OrbiterScene::Lookup(SURFHANDLE surface) const
{
    const auto it = surfaces_.find(surface);
    return it != surfaces_.end() ? it->second.get() : nullptr;
}

TextureData* OrbiterScene::Writable(SURFHANDLE surface)
{
    if (!surface) {
        if (!overlayWidth_ || !overlayHeight_) return nullptr;
        if (overlaySurface_.width != overlayWidth_ || overlaySurface_.height != overlayHeight_) {
            scene_.ForgetPanelTexture(&overlaySurface_);
            overlaySurface_.width = overlayWidth_;
            overlaySurface_.height = overlayHeight_;
            overlaySurface_.levels = 1;
            overlaySurface_.blockBytes = 0;
            overlaySurface_.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
            overlaySurface_.pixels.assign(std::size_t(overlayWidth_) * overlayHeight_ * 4, 0);
        } else if (!overlayDirty_) {
            std::fill(overlaySurface_.pixels.begin(), overlaySurface_.pixels.end(), std::uint8_t(0));
        }
        overlayDirty_ = true;
        ++overlaySurface_.revision;
        return &overlaySurface_;
    }
    const auto it = surfaces_.find(surface);
    if (it == surfaces_.end()) return nullptr;
    MakeTextureWritable(*it->second);
    ++it->second->revision;
    return it->second.get();
}

void OrbiterScene::EnqueueOverlay(unsigned width, unsigned height)
{
    if (!overlayDirty_ || overlaySurface_.width != width || overlaySurface_.height != height) return;
    auto* px = overlaySurface_.pixels.data();
    for (std::size_t i = 0, n = overlaySurface_.pixels.size(); i < n; i += 4) {
        const unsigned a = px[i + 3];
        if (a > 0 && a < 255) {
            px[i]     = std::uint8_t(std::min<unsigned>(255, (unsigned(px[i])     * 255u + a / 2) / a));
            px[i + 1] = std::uint8_t(std::min<unsigned>(255, (unsigned(px[i + 1]) * 255u + a / 2) / a));
            px[i + 2] = std::uint8_t(std::min<unsigned>(255, (unsigned(px[i + 2]) * 255u + a / 2) / a));
        }
    }
    scene_.PanelQuad(&overlaySurface_, float(width), float(height), 1.0f, false);
}

void OrbiterScene::Retain(SURFHANDLE surface)
{
    const auto it = surfaces_.find(surface);
    if (it != surfaces_.end()) ++it->second->references;
}

bool OrbiterScene::Release(SURFHANDLE surface)
{
    const auto it = surfaces_.find(surface);
    if (it == surfaces_.end()) return false;
    if (--it->second->references == 0) {
        scene_.ForgetPanelTexture(it->second.get());
        colorKeys_.erase(surface);
        surfaces_.erase(it);
    }
    return true;
}

bool OrbiterScene::SetColorKey(SURFHANDLE surface, std::uint32_t color)
{
    if (!surfaces_.count(surface)) return false;
    if (color == SURF_NO_CK) colorKeys_.erase(surface);
    else colorKeys_[surface] = color & 0x00FFFFFFu;
    return true;
}

bool OrbiterScene::Size(SURFHANDLE surface, unsigned& width, unsigned& height) const
{
    const auto* data = Lookup(surface);
    if (!data) return false;
    width = data->width;
    height = data->height;
    return true;
}

bool OrbiterScene::Fill(SURFHANDLE surface, unsigned x, unsigned y, unsigned width, unsigned height, std::uint32_t color)
{
    const auto target = surfaces_.find(surface);
    if (target == surfaces_.end()) return false;
    auto& image = *target->second;
    if (x > image.width || y > image.height || width > image.width - x || height > image.height - y)
        return false;
    MakeTextureWritable(image);
    bool changed = false;
    const std::uint8_t rgba[] = {std::uint8_t(color), std::uint8_t(color >> 8), std::uint8_t(color >> 16), 255};
    for (unsigned row = y; row < y + height; ++row) {
        auto* pixel = image.pixels.data() + (std::size_t(row) * image.width + x) * 4;
        for (unsigned col = 0; col < width; ++col, pixel += 4) {
            if (std::memcmp(pixel, rgba, 4) != 0) {
                std::memcpy(pixel, rgba, 4);
                changed = true;
            }
        }
    }
    if (changed) ++image.revision;
    return true;
}

bool OrbiterScene::Blit(SURFHANDLE target, unsigned x, unsigned y, SURFHANDLE source,
    unsigned sx, unsigned sy, unsigned width, unsigned height, std::uint32_t flags)
{
    TextureData* outputPtr = nullptr;
    if (target) {
        const auto dest = surfaces_.find(target);
        if (dest == surfaces_.end()) return false;
        outputPtr = dest->second.get();
    } else {
        outputPtr = Writable(nullptr);
    }
    const auto* input = Lookup(source);
    if (!outputPtr || !input) return false;
    auto& output = *outputPtr;
    if (!width || !height || x >= output.width || y >= output.height || sx >= input->width || sy >= input->height)
        return true;
    if (target) MakeTextureWritable(output);
    width = std::min({width, output.width - x, input->width - sx});
    height = std::min({height, output.height - y, input->height - sy});
    const auto ckIt = (flags & BLT_SRCCOLORKEY) ? colorKeys_.find(source) : colorKeys_.end();
    const bool hasColorKey = ckIt != colorKeys_.end();
    const std::uint8_t ckR = hasColorKey ? std::uint8_t(ckIt->second) : 0;
    const std::uint8_t ckG = hasColorKey ? std::uint8_t(ckIt->second >> 8) : 0;
    const std::uint8_t ckB = hasColorKey ? std::uint8_t(ckIt->second >> 16) : 0;
    bool changed = false;
    for (unsigned row = 0; row < height; ++row) {
        // Copy bottom-up when a self-blit overlaps subsequent source rows.
        const auto offset = input == &output && y > sy ? height - 1 - row : row;
        auto* pixels = output.pixels.data() + (std::size_t(y + offset) * output.width + x) * 4;
        if (target && !hasColorKey && !input->blockBytes && input->format == output.format) {
            const auto* sourceRow = input->pixels.data() + (std::size_t(sy + offset) * input->width + sx) * 4;
            if (std::memcmp(pixels, sourceRow, 4 * width) != 0) {
                std::memmove(pixels, sourceRow, 4 * width);
                changed = true;
            }
            continue;
        }
        for (unsigned col = 0; col < width; ++col) {
            auto rgba = ReadTexturePixel(*input, sx + col, sy + offset);
            if (hasColorKey && rgba[0] == ckR && rgba[1] == ckG && rgba[2] == ckB) continue;
            if (!target) rgba[3] = 255;
            auto* targetPixel = pixels + 4 * col;
            if (std::memcmp(targetPixel, rgba.data(), rgba.size()) != 0) {
                std::memcpy(targetPixel, rgba.data(), rgba.size());
                changed = true;
            }
        }
    }
    // Vessel callbacks can repaint exactly the same digits every step.
    // Keep the resident texture and its mip chain until a texel changes.
    if (changed) ++output.revision;
    return true;
}

bool OrbiterScene::ScaleBlit(SURFHANDLE target, unsigned tx, unsigned ty, unsigned tw, unsigned th,
    SURFHANDLE source, unsigned sx, unsigned sy, unsigned sw, unsigned sh, std::uint32_t flags)
{
    TextureData* outputPtr = nullptr;
    if (target) {
        const auto dest = surfaces_.find(target);
        if (dest == surfaces_.end()) return false;
        outputPtr = dest->second.get();
    } else {
        outputPtr = Writable(nullptr);
    }
    const auto* input = Lookup(source);
    if (!outputPtr || !input) return false;
    auto& output = *outputPtr;
    if (!tw || !th || !sw || !sh || tx >= output.width || ty >= output.height || sx >= input->width || sy >= input->height)
        return true;
    if (target) MakeTextureWritable(output);
    const unsigned copyW = std::min(tw, output.width - tx);
    const unsigned copyH = std::min(th, output.height - ty);
    const unsigned maxSx = input->width - 1;
    const unsigned maxSy = input->height - 1;
    const auto ckIt = (flags & BLT_SRCCOLORKEY) ? colorKeys_.find(source) : colorKeys_.end();
    const bool hasColorKey = ckIt != colorKeys_.end();
    const std::uint8_t ckR = hasColorKey ? std::uint8_t(ckIt->second) : 0;
    const std::uint8_t ckG = hasColorKey ? std::uint8_t(ckIt->second >> 8) : 0;
    const std::uint8_t ckB = hasColorKey ? std::uint8_t(ckIt->second >> 16) : 0;
    bool changed = false;
    for (unsigned row = 0; row < copyH; ++row) {
        const unsigned srcRow = std::min(maxSy, sy + unsigned((std::uint64_t(row) * sh) / th));
        auto* pixels = output.pixels.data() + (std::size_t(ty + row) * output.width + tx) * 4;
        for (unsigned col = 0; col < copyW; ++col) {
            const unsigned srcCol = std::min(maxSx, sx + unsigned((std::uint64_t(col) * sw) / tw));
            auto rgba = ReadTexturePixel(*input, srcCol, srcRow);
            if (hasColorKey && rgba[0] == ckR && rgba[1] == ckG && rgba[2] == ckB) continue;
            if (!target) rgba[3] = 255;
            auto* targetPixel = pixels + 4 * col;
            if (std::memcmp(targetPixel, rgba.data(), rgba.size()) != 0) {
                std::memcpy(targetPixel, rgba.data(), rgba.size());
                changed = true;
            }
        }
    }
    if (changed) ++output.revision;
    return true;
}

void OrbiterScene::Open(SDL_Window* window, BaseMeshes baseMeshes, bool baseShadows, int samples)
{
    baseMeshes_ = std::move(baseMeshes);
    baseShadows_ = baseShadows;
    if (const char* dir = SDL_getenv(captureDirEnv); dir && *dir) {
        captureDirectory_ = dir;
        captureFps_ = 10;
        if (const char* fps = SDL_getenv(captureFpsEnv); fps && *fps) {
            const char* end = fps + std::strlen(fps);
            const auto parsed = std::from_chars(fps, end, captureFps_);
            if (parsed.ec != std::errc{} || parsed.ptr != end || captureFps_ < 1 || captureFps_ > 120)
                throw std::runtime_error(std::string(clientName) + " capture FPS must be an integer from 1 to 120");
        }
        if (!std::filesystem::is_directory(captureDirectory_))
            throw std::runtime_error(std::string(clientName) + " capture directory does not exist");
    }
    if (const char* path = SDL_getenv(traceEnv); path && *path) {
        frameTrace_.open(std::filesystem::path(path));
        if (!frameTrace_) throw std::runtime_error(std::string("Cannot open ") + clientName + " frame trace");
        frameTrace_ << "sim_seconds,interval_ms,scene_ms,terrain_ms,tiles_staged,imagery_staged,tiles_switched,pose_uploaded,shadow_drawn,base_upload_ms,base_shadow_updated,acquire_wait_ms,reanchor_ms,terrain_recentered,visible_tiles,detail_tiles,frame_slot_ms,image_acquire_ms,draw_encode_ms,present_submit_ms,terrain_draws,camera_altitude_m,earth_leaf_area,vessels_drawn,focus\n";
    }
    scene_.Open(window, frameTrace_.is_open(), samples);
    previousFrame_ = 0;
}

void OrbiterScene::AppendMesh(MESHHANDLE mesh, SceneMesh& ship, std::vector<VertexRange>& groups,
    std::map<SURFHANDLE, unsigned>& textureSlots, std::optional<DrawPass> surfacePass, SURFHANDLE surfaceTexture,
    unsigned meshIndex, const std::vector<CockpitDisplay>& displays, bool dgCockpit) const
{
    if (!mesh) return;
    const auto materials = oapiMeshMaterialCount(mesh);
    const auto textures = oapiMeshTextureCount(mesh);
    unsigned materialIndex = defaultIndex;
    unsigned textureIndex = defaultIndex;
    const auto firstGroup = groups.size();
    const auto count = oapiMeshGroupCount(mesh);
    groups.resize(firstGroup + count);
    for (unsigned i = 0; i < count; ++i) {
        const auto* group = oapiMeshGroup(mesh, i);
        if (!group) continue;
        if (group->MtrlIdx != inheritedIndex) materialIndex = group->MtrlIdx;
        if (group->TexIdx != inheritedIndex) textureIndex = group->TexIdx;
        const auto display = std::find_if(displays.begin(), displays.end(), [&](const CockpitDisplay& d) {
            return d.mesh == meshIndex && d.group == i;
        });
        const bool instrument = display != displays.end();
        if ((!instrument && (group->UsrFlag & 2)) || !group->nVtx || !group->nIdx) continue;
        MaterialUniform material;
        if (materialIndex < materials) {
            const auto* mat = oapiMeshMaterial(mesh, materialIndex);
            if (mat) {
                material.diffuse = {mat->diffuse.r, mat->diffuse.g, mat->diffuse.b, mat->diffuse.a};
                material.ambient = {mat->ambient.r, mat->ambient.g, mat->ambient.b, 0};
                material.specular = {mat->specular.r, mat->specular.g, mat->specular.b, mat->power};
                material.emission = {mat->emissive.r, mat->emissive.g, mat->emissive.b, 0};
            }
        }
#ifndef _WIN32
        if (const auto* spec = static_cast<const bool*>(orbiter::production::RenderConfig(CFGPRM_OBJECTSPECULAR));
            spec && !*spec)
            material.specular[3] = 0.0f;
#endif
        if (dgCockpit && orbiter::graphics::DeltaGliderGlass(materialIndex,material.diffuse,material.emission)) {
            material.ambient[3] = 2.0f;
        } else if (dgCockpit) {
            const bool backlit = materialIndex == 0 || materialIndex == 11 || materialIndex == 17
                || materialIndex == 18 || materialIndex == 28;
#ifdef ORBITER_DXVK_NATIVE
            for (unsigned c = 0; c < 3; ++c) material.emission[c] *= backlit ? 0.85f : 0.20f;
#else
            for (unsigned c = 0; c < 3; ++c) material.emission[c] *= backlit ? 0.85f : 0.25f;
#endif
            material.ambient[3] = 1.0f;
            if (materials == 31 && materialIndex == 30) {
                // Faceplate markings follow the DG's stock legend rheostat.
                if (const auto* lamp = oapiMeshMaterial(mesh, 11))
                    material.emission = {lamp->emissive.r, lamp->emissive.g, lamp->emissive.b, 0};
                material.ambient[3] = 3.0f;
            }
        }
        if (instrument) {
            material.ambient[3] = display->hud ? -1.0f : -2.0f;
            material.diffuse[3] = display->hud ? 0.5f : 1.0f;
        }
        unsigned gpuTexture = 0;
        if (instrument || surfaceTexture || textureIndex < textures) {
            const auto handle = instrument ? display->surface : surfaceTexture ? surfaceTexture : oapiGetTextureHandle(mesh, textureIndex + 1);
            const auto* texture = Lookup(handle);
            if (texture) {
                const auto slot = textureSlots.emplace(handle, unsigned(ship.textures.size()));
                if (slot.second) ship.textures.push_back(texture);
                gpuTexture = slot.first->second;
            }
        }
        const auto startVertex = unsigned(ship.vertices.size());
        groups[firstGroup + i] = {startVertex, group->nVtx};
        const auto pass = instrument ? (display->hud ? DrawPass::CockpitHud : DrawPass::CockpitMfd)
            : surfacePass.value_or(material.diffuse[3] < 0.999f ? DrawPass::Translucent : DrawPass::Opaque);
        ship.groups.push_back({unsigned(ship.indices.size()), group->nIdx, gpuTexture, material, pass,
            !instrument && !surfacePass && !(group->UsrFlag & 1), group->UsrFlag});
#ifdef ORBITER_DXVK_NATIVE
        ship.groups.back().sourceMaterial = materialIndex;
#endif
        for (unsigned j = 0; j < group->nVtx; ++j) {
            const auto& v = group->Vtx[j];
            ship.vertices.push_back({{v.x, v.y, v.z}, {v.nx, v.ny, v.nz}, {v.tu, v.tv}});
        }
        for (unsigned j = 0; j < group->nIdx; ++j) {
            if (group->Idx[j] >= group->nVtx) throw std::runtime_error("Invalid exterior mesh index");
            ship.indices.push_back(startVertex + group->Idx[j]);
        }
    }
}

void OrbiterScene::OpenWorld(std::filesystem::path archive)
{
    OpenWorld([&](const char* name) { return std::strcmp(name, "Earth") == 0 ? archive : std::filesystem::path{}; });
}

void OrbiterScene::OpenWorld(const SurfaceArchive& archive, TextureLookup textures)
{
    CloseWorld();
    starTex_ = {};
    if (textures) {
        const auto starPath = textures("Star.dds");
        if (!starPath.empty() && std::filesystem::is_regular_file(starPath)) {
            try { starTex_ = ReadDds(starPath); } catch (...) { starTex_ = {}; }
        }
    }
    const auto resolveTex = [&](const std::string& filename) {
        if (!textures) return std::filesystem::path{};
        auto found = textures(filename.c_str());
        if (!found.empty() && std::filesystem::is_regular_file(found)) return found;
        return std::filesystem::path{};
    };
    for (unsigned i = 0; i < oapiGetGbodyCount(); ++i) {
        auto body = oapiGetGbodyByIndex(i);
        const int type = oapiGetObjectType(body);
        if (type == OBJTP_STAR) {
            stars_.push_back(body);
            continue;
        }
        if (type != OBJTP_PLANET) continue;
        char name[256]{};
        oapiGetObjectName(body, name, sizeof(name));
        SurfaceBody entry;
        entry.handle = body;
        entry.name = name;
        entry.radius = oapiGetSize(body);
#ifndef _WIN32
        const auto& alb = static_cast<const Planet*>(body)->Albedo();
        entry.albedo = {
            std::clamp(float(alb.x), 0.35f, 1.0f),
            std::clamp(float(alb.y), 0.35f, 1.0f),
            std::clamp(float(alb.z), 0.35f, 1.0f)
        };
#endif
        const auto treePath = archive(name);
        if (!treePath.empty() && std::filesystem::is_regular_file(treePath)) {
            entry.kind = BodyKind::Tree;
            entry.archive = treePath;
        } else {
            const auto texPath = resolveTex(entry.name + ".tex");
            if (!texPath.empty()) {
                entry.kind = BodyKind::LegacyTex;
                entry.archive = texPath;
                if (const auto* hasClouds = static_cast<const bool*>(oapiGetObjectParam(body, OBJPRM_PLANET_HASCLOUDS));
                    hasClouds && *hasClouds) {
                    const auto cloudPath = resolveTex(entry.name + "_cloud.tex");
                    if (!cloudPath.empty()) {
                        entry.legacyCloudFile = cloudPath;
                        entry.legacyCloudAlt = *static_cast<const double*>(oapiGetObjectParam(body, OBJPRM_PLANET_CLOUDALT));
                    }
                }
            } else {
                entry.kind = BodyKind::FallbackSphere;
            }
        }
        if (const auto* hasRings = static_cast<const bool*>(oapiGetObjectParam(body, OBJPRM_PLANET_HASRINGS)); hasRings && *hasRings) {
            entry.ringMin = *static_cast<const double*>(oapiGetObjectParam(body, OBJPRM_PLANET_RINGMINRAD));
            entry.ringMax = *static_cast<const double*>(oapiGetObjectParam(body, OBJPRM_PLANET_RINGMAXRAD));
            auto ringPath = resolveTex(entry.name + "_ring_2048.dds");
            if (!ringPath.empty()) {
                entry.ringFile = ringPath;
                entry.ring1D = true;
            } else {
                ringPath = resolveTex(entry.name + "_ring.tex");
                if (!ringPath.empty()) {
                    entry.ringFile = ringPath;
                    entry.ring1D = false;
                }
            }
        }
        bodies_.push_back(std::move(entry));
    }
    if (bodies_.empty()) throw std::runtime_error("No planetary surface archives or bodies available");
    worldOpen_ = true;
}

void OrbiterScene::SelectBodies(const VECTOR3& camera, unsigned width, unsigned height, CelestialFrame& celestial, float globalAmbient)
{
    SurfaceBody* local = nullptr;
    double closest = std::numeric_limits<double>::max();
    distant_.clear();
    const double focal = 0.5 * height / std::tan(oapiCameraAperture());
    const auto sunPos = SunPosition();
    for (auto& body : bodies_) {
        VECTOR3 pos;
        oapiGetGlobalPos(body.handle, &pos);
        const auto offset = Subtract(camera, pos);
        const double range = std::sqrt(Dot(offset, offset));
        if (range - body.radius < closest) {
            closest = range - body.radius;
            local = &body;
        }
        // Keep a resolved disc until it falls below three quarters of a pixel.
        body.resolved = 2.0 * focal * body.radius >= range * (body.resolved ? 0.75 : 1.0);
    }
    const bool switched = activeBody_ != local->handle;
    const bool allowClouds =
#ifndef _WIN32
        *static_cast<const bool*>(orbiter::production::RenderConfig(CFGPRM_CLOUDS));
#else
        true;
#endif
    for (auto& body : bodies_) {
        if (!body.resolved && &body != local) {
            if (body.tiles) {
                scene_.SelectTiles(body.handle, {}, {});
                body.tiles.reset();
            }
            VECTOR3 pos;
            oapiGetGlobalPos(body.handle, &pos);
            const auto toBody = Subtract(pos, camera);
            const double dist = std::sqrt(Dot(toBody, toBody));
            if (dist > 0.0) {
                const auto toSun = Subtract(sunPos, pos);
                const double sunDist = std::sqrt(Dot(toSun, toSun));
                const double phase = sunDist > 0.0 ? std::clamp(0.65 - 0.35 * Dot(toBody, toSun) / (dist * sunDist), 0.3, 1.0) : 1.0;
                const auto dir = Scale(toBody, 1.0 / dist);
                celestial.dots.push_back({
                    {float(dir.x), float(dir.y), float(dir.z)},
                    {float(body.albedo[0] * phase), float(body.albedo[1] * phase), float(body.albedo[2] * phase)},
                    {1.0f, 1.0f}
                });
            }
            continue;
        }
        if (body.kind == BodyKind::Tree) {
            if (!body.cloudsChecked) {
                body.cloudsChecked = true;
#ifndef ORBITER_DXVK_NATIVE
                const auto file = body.archive.parent_path() / "Cloud.tree";
                if (allowClouds && *static_cast<const bool*>(oapiGetObjectParam(body.handle, OBJPRM_PLANET_HASCLOUDS)) &&
                    std::filesystem::is_regular_file(file)) {
                    const auto maxLevel = *static_cast<const int*>(oapiGetObjectParam(body.handle, OBJPRM_PLANET_CLOUDMAXLEVEL));
                    const auto clouds = ReadCloudMap(file, maxLevel);
                    if (clouds.width) {
                        scene_.SetCloudMap(body.handle, clouds, file, maxLevel);
                        SceneLog(std::string(clientName) + " cloud map: " + body.name + " " +
                            std::to_string(clouds.width) + "x" + std::to_string(clouds.height));
                    }
                }
#endif
            }
            if (!body.tiles) {
                body.tiles = std::make_unique<RunwayTerrain>();
                body.tiles->Open(body.handle, body.name, body.archive, camera);
            }
            if (&body != local) {
                auto view = body.tiles->View(width, height);
                body.tiles->Update(view, height, scene_);
                distant_.push_back(view);
            }
        } else {
            if (!body.legacyUploaded) {
                body.legacyUploaded = true;
                if (body.kind == BodyKind::LegacyTex) {
                    try { body.sphereTex = ReadLegacyTex(body.archive); }
                    catch (const std::exception& err) { SceneLog(std::string(clientName) + " legacy texture: " + err.what()); }
                }
                const std::array<float, 3> tint = body.sphereTex.width
                    ? std::array<float, 3>{1.0f, 1.0f, 1.0f}
                    : body.albedo;
                const auto mesh = BuildUnitSphereMesh(body.sphereTex.width ? &body.sphereTex : nullptr, tint);
                scene_.SetLegacyBody(body.handle, mesh);
            }
            if (allowClouds && !body.legacyCloudFile.empty() && !body.legacyCloudUploaded) {
                body.legacyCloudUploaded = true;
                try {
                    body.legacyCloudTex = ReadLegacyTex(body.legacyCloudFile);
                    if (body.legacyCloudTex.width) {
                        const auto cloudMesh = BuildUnitSphereMesh(&body.legacyCloudTex, {1.0f, 1.0f, 1.0f}, 64, 32, true);
                        scene_.SetLegacyCloud(body.handle, cloudMesh);
                    }
                } catch (const std::exception& err) {
                    SceneLog(std::string(clientName) + " legacy cloud texture: " + err.what());
                }
            }
        }
        if (!body.ringFile.empty() && !body.ringUploaded) {
            body.ringUploaded = true;
            try {
                body.ringTex = body.ring1D ? ReadDds(body.ringFile) : ReadLegacyTex(body.ringFile);
                if (body.ringTex.width) {
                    const auto ringMesh = BuildRingMesh(&body.ringTex, body.ringMin, body.ringMax, body.ring1D);
                    scene_.SetPlanetaryRing(body.handle, ringMesh);
                }
            } catch (const std::exception& err) {
                SceneLog(std::string(clientName) + " planetary ring: " + err.what());
            }
        }
    }
    if (switched) {
        activeBody_ = local->handle;
        activeName_ = local->name;
        activeRadius_ = local->radius;
        for (auto& base : bases_) if (base.loaded) scene_.RemoveBase(base.index);
        bases_.clear();
        terrain_ = local->kind == BodyKind::Tree ? local->tiles.get() : nullptr;
        LoadBaseList(local->handle);
        scene_.SetPlanet(local->kind == BodyKind::Tree ? local->archive : std::filesystem::path{}, local->handle);
        SceneLog(std::string(clientName) + " surface reference: " + local->name);
    }
    SceneFrame camFrame;
    VECTOR3 camPos;
    MATRIX3 camRot;
    oapiCameraGlobalPos(&camPos);
    oapiCameraRotationMatrix(&camRot);
    camFrame.origin = camPos;
    camFrame.axes = Axes(camRot);
    const double vertical = 1.0 / std::tan(oapiCameraAperture());
    const double horizontal = vertical * height / width;
    for (const auto& body : bodies_) {
        if (!body.resolved && &body != local) continue;
        const auto frame = ObjectFrame(body.handle);
        if (body.kind != BodyKind::Tree && body.legacyUploaded) {
            celestial.legacyBodies.push_back({body.handle,
                MakeScaledBodyUniform(frame, camFrame, sunPos, horizontal, vertical, body.radius, globalAmbient), false});
            if (allowClouds && body.legacyCloudUploaded && body.legacyCloudTex.width) {
                const auto offset = Subtract(camPos, frame.origin);
                const double range = std::sqrt(Dot(offset, offset));
                const double cloudRad = body.radius + body.legacyCloudAlt;
                if (range > cloudRad) {
                    const double rot = *static_cast<const double*>(oapiGetObjectParam(body.handle, OBJPRM_PLANET_CLOUDROTATION));
                    const double cr = std::cos(rot), sr = std::sin(rot);
                    SceneFrame cloudFrame = frame;
                    cloudFrame.axes[0] = orbiter::vulkan::Add(Scale(frame.axes[0], cr), Scale(frame.axes[2], -sr));
                    cloudFrame.axes[2] = orbiter::vulkan::Add(Scale(frame.axes[0], sr), Scale(frame.axes[2], cr));
                    celestial.legacyBodies.push_back({body.handle,
                        MakeScaledBodyUniform(cloudFrame, camFrame, sunPos, horizontal, vertical, cloudRad, globalAmbient), true});
                }
            }
        }
        if (body.ringUploaded && body.ringTex.width) {
            celestial.rings.push_back({body.handle,
                MakeScaledBodyUniform(frame, camFrame, sunPos, horizontal, vertical, body.radius, globalAmbient)});
        }
    }
}

void OrbiterScene::LoadBaseList(OBJHANDLE body)
{
    const auto count = oapiGetBaseCount(body);
    for (unsigned i = 0; i < count; ++i) {
        const auto base = oapiGetBaseByIndex(body, i);
        double lng, lat;
#ifdef _WIN32
        oapiGetBaseEquPos(base, &lng, &lat, nullptr);
#else
        static_cast<const Base*>(base)->EquPos(lng, lat);
#endif
        VECTOR3 pos{};
        if (terrain_) {
            pos = terrain_->BasePosition(lng, lat);
        } else {
            const double c = std::cos(lat);
            pos = Scale({c * std::cos(lng), std::sin(lat), c * std::sin(lng)}, activeRadius_);
        }
        bases_.push_back({i, base, pos, lng, lat});
    }
}

void OrbiterScene::LoadBase(const SurfaceBase& base, const SceneFrame& frame)
{
    const auto geometry = baseMeshes_(base.handle);
    SceneMesh mesh;
    std::map<SURFHANDLE, unsigned> textures;
    std::vector<VertexRange> groups;
    for (unsigned i = 0; i < geometry.tileCount; ++i) {
        const auto& tile = geometry.tiles[i];
        if (tile.mesh && Lookup(tile.tex))
            AppendMesh(tile.mesh, mesh, groups, textures, DrawPass::BaseTile, tile.tex);
    }
    const auto tileVertices = mesh.vertices.size();
    for (unsigned i = 0; i < geometry.surfaceCount; ++i)
        AppendMesh(geometry.surfaces[i], mesh, groups, textures, DrawPass::Pavement);
    for (unsigned i = 0; i < geometry.buildingCount; ++i)
        AppendMesh(geometry.buildings[i], mesh, groups, textures);
    // Place Orbiter's already elevated and rotated structures in the same
    // body-fixed tangent frame as the tile vertices. Do this once per region.
    for (std::size_t i = 0; i < mesh.vertices.size(); ++i) {
        auto& v = mesh.vertices[i];
        auto pos = frame.ToGlobal({v.position[0], v.position[1], v.position[2]});
        if (i < tileVertices && terrain_) pos = terrain_->DrapeSurfaceTile(pos);
        const auto normal = frame.Rotate({v.normal[0], v.normal[1], v.normal[2]});
        for (unsigned axis = 0; axis < 3; ++axis) {
            v.position[axis] = float(pos.data[axis]);
            v.normal[axis] = float(normal.data[axis]);
        }
    }
    scene_.AddBase(base.index, mesh, baseShadows_);
    char name[256]{};
    oapiGetObjectName(base.handle, name, sizeof(name) - 1);
    std::ostringstream message;
    message << clientName << " base " << name << ": " << geometry.tileCount << " surface tiles, "
            << geometry.surfaceCount << " ground meshes, " << geometry.buildingCount << " building meshes, "
            << mesh.groups.size() << " groups, " << textures.size() << " textures";
    SceneLog(message.str());
}

bool OrbiterScene::UpdateBases(const VECTOR3& eye)
{
    bool uploaded = false;
    if (!terrain_) return false;
    for (auto& base : bases_) {
        // No elevation or mesh IO for distant bases. Hysteresis avoids repeatedly
        // rebuilding GPU resources when the camera hovers near the boundary.
        const auto delta = Subtract(base.position, eye);
        const double range = base.loaded ? 110000.0 : 100000.0;
        const bool nearby = Dot(delta, delta) < range * range;
        if (nearby == base.loaded) continue;
        if (nearby) {
            LoadBase(base, terrain_->BaseFrame(base.longitude, base.latitude));
            uploaded = true;
        } else {
            scene_.RemoveBase(base.index);
        }
        base.loaded = nearby;
    }
    return uploaded;
}

MESHHANDLE OrbiterScene::DeviceMesh(VISHANDLE handle, unsigned index)
{
    for (auto& [body, visual] : vessels_) {
        if (&visual != handle || !visual.registered) continue;
        if (index >= visual.deviceTemplates.size()) return nullptr;
        auto& instance = visual.instances[index];
        if (!instance.mesh) {
            auto* vessel = oapiGetVesselInterface(body);
            if (!vessel) return nullptr;
            const auto* customEnv = std::getenv("ORBITER_VULKAN_CUSTOM_DG_VC");
            const bool wantCustomDg = customEnv && std::strcmp(customEnv, "1") == 0;
            const std::string className(vessel->GetClassName());
            auto* source = vessel->GetMeshTemplate(index);
            if (wantCustomDg && index == 1 && (className == "DG-S" || className == "DeltaGlider") && source &&
                oapiMeshGroupCount(source) == 133 && oapiMeshMaterialCount(source) == 29 &&
                oapiMeshTextureCount(source) == 20) {
                if (auto* enhanced = oapiLoadMesh("Vulkan\\DG\\deltaglider_vc")) {
                    if (oapiMeshGroupCount(enhanced) == 135 && oapiMeshMaterialCount(enhanced) == 31 &&
                        oapiMeshTextureCount(enhanced) == 21) {
                        bool shared = true;
                        for (unsigned slot = 1; slot <= oapiMeshTextureCount(source); ++slot) {
                            auto* tex = oapiGetTextureHandle(source, slot);
                            if (oapiGetTextureHandle(enhanced, slot) != tex) {
                                if (tex && !Lookup(tex)) { shared = false; break; }
                                Retain(tex);
                                if (!oapiSetTexture(enhanced, slot, tex)) { Release(tex); shared = false; break; }
                            }
                        }
                        if (shared) {
                            instance.mesh.reset(enhanced);
                            return instance.mesh.get();
                        }
                    }
                    oapiDeleteMesh(enhanced);
                }
            }
            instance.mesh.reset(vessel->CopyMeshFromTemplate(index));
            // Preloaded copies share the template's texture handles. Each copy
            // releases its own slots when replaced or destroyed.
            if (instance.mesh && visual.deviceTemplates[index]) {
                for (unsigned i = 1; i <= oapiMeshTextureCount(instance.mesh.get()); ++i)
                    Retain(oapiGetTextureHandle(instance.mesh.get(), i));
            }
        }
        return instance.mesh.get();
    }
    return nullptr;
}

bool OrbiterScene::SetMeshTexture(DEVMESHHANDLE handle, int index, SURFHANDLE surface)
{
    const auto* texture = Lookup(surface);
    if (!handle || !texture || index < 1) return false;
    for (auto& [body, visual] : vessels_) {
        for (auto& [slot, instance] : visual.instances) {
            auto mesh = instance.mesh.get();
            if (mesh != handle) continue;
            if (unsigned(index) > oapiMeshTextureCount(mesh)) return false;
            if (oapiGetTextureHandle(mesh, index) != surface) {
                Retain(surface);
                if (!oapiSetTexture(mesh, index, surface)) {
                    Release(surface);
                    return false;
                }
                if (slot < visual.meshSlots.size() && visual.meshSlots[slot]) visual.meshChanged = true;
            }
            instance.paintedRevisions.try_emplace(index, texture->revision);
            return true;
        }
    }
    return false;
}

int OrbiterScene::ReadMeshGroup(DEVMESHHANDLE handle, unsigned group, GROUPREQUESTSPEC* request) const
{
    const MESHGROUP* g = nullptr;
    for (const auto& [body, visual] : vessels_) {
        for (const auto& [slot, instance] : visual.instances) {
            if (instance.mesh.get() == handle && handle)
                g = oapiMeshGroup(instance.mesh.get(), group);
        }
    }
    if (!g || !request) return 1;
    int status = 0;
    const auto copy = [&](auto* dest, auto& count, const auto* permutation, const auto* source, unsigned available) {
        if (!dest) return;
        if (!permutation) { count = std::min<unsigned>(count, available); std::copy_n(source, count, dest); return; }
        for (unsigned j = 0; j < count; ++j) {
            if (permutation[j] < available) dest[j] = source[permutation[j]];
            else { dest[j] = {}; status = 1; }
        }
    };
    copy(request->Vtx, request->nVtx, request->VtxPerm, g->Vtx, g->nVtx);
    copy(request->Idx, request->nIdx, request->IdxPerm, g->Idx, g->nIdx);
    request->MtrlIdx = g->MtrlIdx;
    request->TexIdx = g->TexIdx;
    return status;
}

int OrbiterScene::SetMeshMaterial(DEVMESHHANDLE handle, int index, const MATERIAL* material)
{
    if (!handle || index < 0 || !material) return -1;
    for (auto& [body, visual] : vessels_) {
        for (auto& [slot, instance] : visual.instances) {
            if (instance.mesh.get() != handle) continue;
            if (unsigned(index) >= oapiMeshMaterialCount(instance.mesh.get())) return -1;
            auto* target = oapiMeshMaterial(instance.mesh.get(), index);
            if (!target) return -1;
            if (std::memcmp(target, material, sizeof(*target))) {
                *target = *material;
                visual.meshChanged = true;
            }
            return 0;
        }
    }
    return -1;
}

int OrbiterScene::EditMeshGroup(DEVMESHHANDLE handle, int index, GROUPEDITSPEC* edit)
{
    if (!handle || !edit || index < 0) return -1;
    for (auto& [body, visual] : vessels_) {
        for (auto& [slot, instance] : visual.instances) {
            if (instance.mesh.get() != handle) continue;
            auto* group = oapiMeshGroup(instance.mesh.get(), index);
            if (!group) return -1;
            const auto oldFlags = group->UsrFlag;
            const int result = oapiEditMeshGroup(instance.mesh.get(), index, edit);
            if (result == 0 && slot < visual.meshSlots.size() && visual.meshSlots[slot]) {
                if (edit->flags & GRPEDIT_VTXMOD) visual.pose.SetGroup(slot, index, *group);
                if (oldFlags != group->UsrFlag) visual.meshChanged = true;
            }
            return result;
        }
    }
    return -1;
}

void OrbiterScene::RefreshMeshes(const VESSEL& vessel, VesselVisual& visual, bool pilotSeat,
    const std::vector<CockpitDisplay>& displays)
{
    const auto count = vessel.GetMeshCount();
    bool rebuild = visual.meshSlots.size() != count;
    visual.meshSlots.resize(count);
    bool templatesChanged = visual.deviceTemplates.size() != count;
    visual.deviceTemplates.resize(count);
    rebuild |= visual.pilotSeat != pilotSeat || visual.displays != displays;
    visual.pilotSeat = pilotSeat;
    visual.displays = displays;
    for (unsigned index = 0; index < count; ++index) {
        std::optional<MESHHANDLE> current;
        // Vessel visual callbacks can edit both exterior and cockpit meshes.
        const auto mesh = vessel.GetMeshTemplate(index);
        templatesChanged |= visual.deviceTemplates[index] != mesh;
        visual.deviceTemplates[index] = mesh;
        // Keep exterior casters for the pilot's ground silhouette without displaying their hull.
        const auto visible = MESHVIS_EXTERNAL | (pilotSeat ? MESHVIS_COCKPIT | MESHVIS_VC : 0);
        if (vessel.GetMeshVisibilityMode(index) & visible) current = mesh;
        rebuild |= current != visual.meshSlots[index];
        visual.meshSlots[index] = current;
    }
    rebuild |= templatesChanged;
    if (templatesChanged && visual.registered) {
        if (registerVisual_) registerVisual_(vessel.GetHandle(), nullptr);
        visual.registered = false;
        visual.instances.clear();
    }
    if (!visual.registered) {
        visual.registered = true;
        if (registerVisual_) registerVisual_(vessel.GetHandle(), &visual);
    }
    rebuild |= visual.meshChanged;
    visual.meshChanged = false;
    for (auto& [slot, instance] : visual.instances) {
        if (!visual.meshSlots[slot]) continue;
        for (auto& [index, revision] : instance.paintedRevisions) {
            const auto* texture = Lookup(oapiGetTextureHandle(instance.mesh.get(), index));
            if (texture && texture->revision != revision) {
                revision = texture->revision;
                rebuild = true;
            }
        }
    }
    // A cockpit texture atlas may become writable after its original compressed
    // upload. Rebuild once on its first edit to obtain a writable RGBA mip chain.
    if (!rebuild && pilotSeat) {
        for (const auto& [handle, state] : visual.cockpitTextures) {
            const auto* image = Lookup(handle);
            if (image && image->revision && !state.second) rebuild = true;
        }
    }
    if (!rebuild) {
        for (auto& [handle, state] : visual.cockpitTextures) {
            const auto* image = Lookup(handle);
            if (image && image->revision != state.second) {
                scene_.UpdateCockpitTexture(vessel.GetHandle(), state.first, *image);
                state.second = image->revision;
            }
        }
        return;
    }
    SceneMesh ship;
    std::map<SURFHANDLE, unsigned> textureSlots;
    std::vector<VertexRange> groups;
    std::vector<MeshGroups> meshes(count);
    // Keep on-demand copies (and their texture handles) alive through GPU upload.
    using OwnedMesh = std::unique_ptr<std::remove_pointer_t<MESHHANDLE>, decltype(&oapiDeleteMesh)>;
    std::vector<OwnedMesh> copies;
#ifdef ORBITER_DXVK_NATIVE
    const auto materials = VesselMaterials::Load(production::GetNativeRenderContext().configurationFiles,
                                                vessel.GetClassName());
#endif
    unsigned exteriorCount = 0;
    for (unsigned index = 0; index < meshes.size(); ++index) {
        if (!visual.meshSlots[index]) continue;
        auto mesh = *visual.meshSlots[index];
        const auto instance = visual.instances.find(index);
        if (instance != visual.instances.end() && instance->second.mesh)
            mesh = instance->second.mesh.get();
        if (!mesh) {
            mesh = vessel.CopyMeshFromTemplate(index);
            if (!mesh) continue;
            copies.emplace_back(mesh, &oapiDeleteMesh);
        }
        auto& slot = meshes[index];
        slot.first = groups.size();
        const auto firstGroup = ship.groups.size();
        const std::string className(vessel.GetClassName());
        const bool dgCockpit = pilotSeat && index == 1 && (className == "DG-S" || className == "DeltaGlider")
            && (oapiMeshGroupCount(mesh) == 133 || (oapiMeshGroupCount(mesh) == 135
                && oapiMeshMaterialCount(mesh) == 31 && oapiMeshTextureCount(mesh) == 21));
        AppendMesh(mesh, ship, groups, textureSlots, {}, nullptr, index, displays, dgCockpit);
#ifdef ORBITER_DXVK_NATIVE
        materials.Apply(oapiGetMeshFilename(mesh), oapiMeshMaterialCount(mesh), ship.groups, firstGroup);
#endif
        if (pilotSeat) {
            const auto mask = vessel.GetMeshVisibilityMode(index);
            for (auto j = firstGroup; j < ship.groups.size(); ++j) {
                auto& group = ship.groups[j];
                if (!(mask & MESHVIS_EXTERNAL)) group.castsShadow = false;
                if (!(mask & (MESHVIS_COCKPIT | MESHVIS_VC))) group.pass = DrawPass::ShadowOnly;
            }
        }
        slot.count = groups.size() - slot.first;
        ++exteriorCount;
    }
    visual.cockpitTextures.clear();
    if (pilotSeat) {
        for (const auto& [handle, slot] : textureSlots)
            visual.cockpitTextures[handle] = {slot, ship.textures[slot]->revision};
    }
    visual.shadowTime.reset();
    scene_.SetShip(vessel.GetHandle(), ship);
    visual.pose.Reset(std::move(ship.vertices), std::move(groups), std::move(meshes));
    std::ostringstream message;
    message << clientName << (pilotSeat ? " virtual cockpit: " : " exterior: ") << vessel.GetName() << " (" << vessel.GetClassName() << "), "
            << exteriorCount << " meshes, " << ship.groups.size() << " groups, "
            << textureSlots.size() << " textures";
    SceneLog(message.str());
}

void OrbiterScene::VisualEvent(OBJHANDLE obj, VISHANDLE, oapi::UInt32 msg, std::uintptr_t context)
{
    const auto it = vessels_.find(obj);
    if (it == vessels_.end()) return;
    auto& visual = it->second;
    switch (msg) {
    case EVENT_VESSEL_DELMESH:
        if (context == std::uintptr_t(-1) || context == std::uintptr_t(oapi::UInt(-1))) {
            visual.instances.clear();
        } else {
            visual.instances.erase(unsigned(context));
        }
        visual.meshChanged = true;
        visual.poseUploadPending = true;
        break;
    case EVENT_VESSEL_INSMESH:
    case EVENT_VESSEL_MESHVISMODE:
    case EVENT_VESSEL_MESHOFS:
    case EVENT_VESSEL_MODMESHGROUP:
    case EVENT_VESSEL_RESETANIM:
    case EVENT_VESSEL_CLEARANIM:
    case EVENT_VESSEL_DELANIM:
    case EVENT_VESSEL_NEWANIM:
        visual.meshChanged = true;
        visual.poseUploadPending = true;
        break;
    default:
        break;
    }
}

void OrbiterScene::RemoveVessel(OBJHANDLE handle) noexcept
{
    const auto visual = vessels_.find(handle);
    if (visual != vessels_.end() && visual->second.registered && registerVisual_) {
        visual->second.registered = false;
        registerVisual_(handle, nullptr);
    }
    scene_.RemoveShip(handle);
    vessels_.erase(handle);
    if (focus_ == handle) focus_ = nullptr;
}

void OrbiterScene::CloseWorld() noexcept
{
    focus_ = nullptr;
    worldOpen_ = false;
    bases_.clear();
    for (auto& [body, visual] : vessels_) {
        if (visual.registered && registerVisual_) {
            visual.registered = false;
            registerVisual_(body, nullptr);
        }
    }
    vessels_.clear();
    draws_.clear();
    lastCapture_ = -1;
    scene_.ForgetPanelTexture(&overlaySurface_);
    overlayDirty_ = false;
    colorKeys_.clear();
    scene_.ClearMesh();
    activeBody_ = nullptr;
    activeName_.clear();
    activeRadius_ = 1.0;
    terrain_ = nullptr;
    bodies_.clear();
    stars_.clear();
    starTex_ = {};
    distant_.clear();
}

void OrbiterScene::UpdateAttachmentPoses()
{
    for (unsigned i = 0; i < oapiGetVesselCount(); ++i) {
        const auto handle = oapiGetVesselByIndex(i);
        const auto* vessel = oapiGetVesselInterface(handle);
        if (!vessel) continue;
        ANIMATION* animations = nullptr;
        const auto count = vessel->GetAnimPtr(&animations);
        bool hasLocalPoints = false;
        for (unsigned j = 0; j < count && !hasLocalPoints; ++j) {
            const auto& anim = animations[j];
            for (unsigned k = 0; k < anim.ncomp; ++k) {
                if (anim.comp[k]->trans->mesh == LOCALVERTEXLIST) {
                    hasLocalPoints = true;
                    break;
                }
            }
        }
        if (hasLocalPoints) {
            auto& visual = vessels_[handle];
            visual.poseUploadPending |= visual.pose.Update(*vessel);
        }
    }
}

OrbiterScene::VesselUpdate OrbiterScene::UpdateVessels(const SceneFrame& camera, const SceneFrame& groundFrame,
    const BodyView& view, unsigned height, bool vesselShadows, bool refreshShadow, bool terrainRecentered,
    const std::vector<CockpitDisplay>& displays)
{
    const auto simTime = oapiGetSimTime();
    const auto sun = SunPosition();
    const double focal = 0.5 * height * view.vertical;
    draws_.clear();
    VesselUpdate update;
    for (auto& entry : vessels_) entry.second.retained = false;
    const auto count = oapiGetVesselCount();
    for (unsigned i = 0; i < count; ++i) {
        const auto handle = oapiGetVesselByIndex(i);
        auto* vessel = oapiGetVesselInterface(handle);
        if (!vessel) continue;
        const auto frame = ObjectFrame(handle);
        const auto eye = camera.ToLocal(frame.origin);
        const double radius = std::max(vessel->GetSize(), vessel->GetClipRadius());
        // Hysteresis keeps readable non-focus exteriors resident as the camera moves.
        const double minPixels = vessels_.count(handle) ? 0.35 : 0.6;
        const double maxRange = radius * focal / minPixels;
        if (handle != focus_ && Dot(eye, eye) > maxRange * maxRange) {
            const auto it = vessels_.find(handle);
            if (it != vessels_.end() && it->second.pose.HasLocalVertices()) {
                // Release the distant visual, but keep module-owned attachment
                // frames moving and retain their bind pose for the next view.
                auto& visual = it->second;
                if (!visual.meshSlots.empty()) {
                    if (visual.registered && registerVisual_) registerVisual_(handle, nullptr);
                    scene_.RemoveShip(handle);
                    auto pose = std::move(visual.pose);
                    pose.Reset({}, {}, {});
                    visual = {};
                    visual.pose = std::move(pose);
                }
                visual.pose.Update(*vessel);
                visual.retained = true;
            }
            continue;
        }
        auto& visual = vessels_[handle];
        visual.retained = true;
        const bool pilotSeat = handle == focus_ && oapiCameraInternal() && oapiCockpitMode() == COCKPIT_VIRTUAL;
        static const std::vector<CockpitDisplay> noDisplays;
        RefreshMeshes(*vessel, visual, pilotSeat, pilotSeat ? displays : noDisplays);
        const bool changed = visual.pose.Update(*vessel) || visual.poseUploadPending;
        visual.poseUploadPending = false;
        if (visual.pose.Vertices().empty()) continue;
        if (changed) scene_.SetShipPose(handle, visual.pose.Vertices());
        update.poseUploaded |= changed;
        if (!vesselShadows || !terrain_) {
            if (!visual.shadow.empty()) {
                visual.shadow.clear();
                scene_.SetShadow(handle, visual.shadow);
            }
            visual.shadowTime.reset();
        } else if (visual.shadowTime != simTime || changed || refreshShadow) {
            terrain_->ProjectShadow(groundFrame, frame, visual.pose.Vertices(), visual.shadow);
            scene_.SetShadow(handle, visual.shadow);
            visual.shadowTime = simTime;
        }
        update.shadowDrawn |= !visual.shadow.empty();
        // Sphere against the four side planes and the eye. Orbiter's clip radius
        // includes parts extending beyond the nominal size, such as solar panels.
        if ((pilotSeat || handle != focus_ || !oapiCameraInternal()) && eye.z + radius > 0 &&
            std::abs(eye.x * view.horizontal) <= eye.z + radius * std::hypot(1.0, view.horizontal) &&
            std::abs(eye.y * view.vertical) <= eye.z + radius * std::hypot(1.0, view.vertical)) {
            auto uniform = MakeUniform(frame, camera, sun, view.horizontal, view.vertical);
            float globalAmbient = 0.0f;
#ifndef _WIN32
            if (const auto* amb = static_cast<const oapi::UInt32*>(orbiter::production::RenderConfig(CFGPRM_AMBIENTLEVEL)))
                globalAmbient = float(*amb) / 255.0f;
#endif
            double sunVis = 1.0, orbitalFill = 0.0;
            float airFill = 0.0f;
            uniform.hazeColor = BodyHazeColor(activeBody_);
            if (activeBody_ && activeRadius_ > 0.0) {
                VECTOR3 planetPos;
                oapiGetGlobalPos(activeBody_, &planetPos);
                const auto radial = Subtract(frame.origin, planetPos);
                const auto toSun = Subtract(sun, frame.origin);
                const double dist = std::sqrt(Dot(radial, radial));
                const double sunDist = std::sqrt(Dot(toSun, toSun));
                const auto star = oapiGetGbodyByIndex(0);
                const double starRadius = star ? oapiGetSize(star) : 6.96e8;
                if (dist > 0.0 && sunDist > 0.0) {
                    const double zenithCos = Dot(radial, toSun) / (dist * sunDist);
                    const double solarAngle = std::asin(std::min(1.0, starRadius / sunDist));
                    if (sunDist >= dist - activeRadius_)
                        sunVis = SolarVisibility(activeRadius_, dist, solarAngle, zenithCos);
#ifndef _WIN32
                    orbitalFill = orbiter::production::OrbitalVesselFill(activeRadius_, dist, zenithCos);
                    if (const auto* atm = oapiGetPlanetAtmConstants(activeBody_); atm && atm->rho0 > 0.0 && vessel->GetAtmRef() == activeBody_) {
                        const float airFrac = float(std::clamp(vessel->GetAtmDensity() / atm->rho0, 0.0, 1.0));
                        airFill = airFrac * SurfaceAtmosphericAmbient(activeBody_, zenithCos, globalAmbient);
                    }
#endif
                    uniform.sunColor = SolarAtmosphericColor(view, activeRadius_, dist, zenithCos);
                }
            }
            uniform.lighting[0] = float(sunVis);
            uniform.lighting[1] = std::max({globalAmbient, float(orbitalFill), airFill});
            uniform.lighting[2] = globalAmbient;
            uniform.lighting[3] = 0.0f;
            draws_.push_back({handle, uniform});
        }
        if (handle == focus_) {
            const auto altitude = vessel->GetAltitude(ALTMODE_GROUND);
            const bool grounded = vessel->GroundContact();
            visual.awaitingLiftoff |= grounded;
            const bool liftoff = visual.awaitingLiftoff && !grounded && altitude > 8 && vessel->GetAirspeed() > 30;
            if (liftoff) visual.awaitingLiftoff = false;
            if (terrainRecentered || liftoff) {
                std::ostringstream sample;
                sample << clientName << " flight " << (liftoff ? "liftoff" : "terrain") << ": t=" << simTime
                       << " AGL=" << altitude << " airspeed=" << vessel->GetAirspeed();
                if (!visual.shadow.empty()) {
                    const auto* shadow = visual.shadow.front().position;
                    sample << " projected shadow east=" << shadow[0] << " north=" << shadow[2];
                }
                SceneLog(sample.str());
            }
        }
    }
    for (auto it = vessels_.begin(); it != vessels_.end();) {
        if (it->second.retained) { ++it; continue; }
        const auto handle = it++->first;
        RemoveVessel(handle);
    }
    // Back-to-front vessel order for the translucent pass. Opaque geometry
    // from every vessel populates the shared depth buffer first.
    std::stable_sort(draws_.begin(), draws_.end(), [](const VesselDraw& a, const VesselDraw& b) {
        return a.uniform.projection[15] > b.uniform.projection[15];
    });
    return update;
}

bool OrbiterScene::Present(unsigned width, unsigned height, bool vesselShadows, const std::vector<CockpitDisplay>& displays)
{
    if (!width || !height) return true;
    overlayWidth_ = width;
    overlayHeight_ = height;
    EnqueueOverlay(width, height);
    if (!worldOpen_) return scene_.Present({}, {}, {});
    const auto start = SDL_GetTicksNS();
    const auto focus = oapiGetFocusObject();
    if (focus != focus_) {
        focus_ = focus;
        if (focus) SceneLog(std::string(clientName) + " focus: " + oapiGetVesselInterface(focus)->GetName());
    }
    const auto simTime = oapiGetSimTime();
    SceneFrame camera;
    oapiCameraGlobalPos(&camera.origin);
    MATRIX3 rotation;
    oapiCameraRotationMatrix(&rotation);
    camera.axes = Axes(rotation);
    float globalAmbient = 0.0f;
#ifndef _WIN32
    if (const auto* amb = static_cast<const oapi::UInt32*>(orbiter::production::RenderConfig(CFGPRM_AMBIENTLEVEL)))
        globalAmbient = float(*amb) / 255.0f;
#endif
    CelestialFrame celestial;
    celestial.globalAmbient = globalAmbient;
    Uint64 reanchorTime = 0;
    SelectBodies(camera.origin, width, height, celestial, globalAmbient);
    if (terrain_ && terrain_->NeedsReanchor(camera.origin)) {
        const auto beforeReanchor = SDL_GetTicksNS();
        terrain_->Reanchor(camera.origin);
        for (auto& base : bases_) {
            if (base.loaded) scene_.RemoveBase(base.index);
            base.position = terrain_->BasePosition(base.longitude, base.latitude);
            base.loaded = false;
        }
        reanchorTime = SDL_GetTicksNS() - beforeReanchor;
    }
    const auto groundFrame = terrain_ ? terrain_->Frame() : ObjectFrame(activeBody_);
    const auto beforeTerrain = SDL_GetTicksNS();
    BodyView view;
    TerrainUpdate tiles{};
    if (terrain_) {
        view = terrain_->View(width, height);
        scene_.UpdateCloudDetail(view);
        tiles = terrain_->Update(view, height, scene_);
    } else {
        view.body = activeBody_;
        view.atmosphere = oapiPlanetHasAtmosphere(activeBody_);
        view.camera.origin = groundFrame.ToLocal(camera.origin);
        for (int i = 0; i < 3; ++i) view.camera.axes[i] = DirectionIn(groundFrame, camera.axes[i]);
        view.ground = groundFrame;
        const auto sun = groundFrame.ToLocal(SunPosition());
        const double sunLen = std::sqrt(Dot(sun, sun));
        view.sun = sunLen > 0.0 ? Scale(sun, 1.0 / sunLen) : VECTOR3{0, 1, 0};
        view.radius = activeRadius_;
        view.altitude = std::sqrt(Dot(view.camera.origin, view.camera.origin)) - activeRadius_;
        view.vertical = 1.0 / std::tan(oapiCameraAperture());
        view.horizontal = view.vertical * height / width;
        PopulateAtmosphereView(activeBody_, activeName_, activeRadius_, view);
    }
    if (view.atmosphere) {
        const double r = std::max(1.0, std::sqrt(Dot(view.camera.origin, view.camera.origin)));
        const double sunElev = Dot(view.camera.origin, view.sun) / r;
        const double daylight = std::clamp(5.0 * sunElev + 0.35, 0.0, 1.0);
        const double scaleAlt = std::max(5000.0, view.atmColor[3] > 0.0f ? double(view.atmColor[3]) * 1000.0 : 11500.0);
        celestial.skyBrightness = float(daylight * std::exp(-std::max(0.0, view.altitude) / scaleAlt));
    }
    celestial.directionUniform = MakeDirectionUniform(camera, view.horizontal, view.vertical, 1.5f, celestial.skyBrightness);
    if (starTex_.width > 0) {
        for (const auto star : stars_) {
            VECTOR3 sPos;
            oapiGetGlobalPos(star, &sPos);
            const auto toSun = Subtract(sPos, camera.origin);
            const double dist = std::sqrt(Dot(toSun, toSun));
            const double zCam = Dot(toSun, camera.axes[2]);
            if (zCam > 0.0 && dist > 1.0) {
                const double targetDist = std::min(dist, 1.0e10);
                const double distScale = targetDist / dist;
                const double halfSize = 7.5 * oapiGetSize(star) * distScale;
                const double cx = Dot(toSun, camera.axes[0]) * distScale;
                const double cy = Dot(toSun, camera.axes[1]) * distScale;
                const double cz = zCam * distScale;
                const float x0 = float(cx - halfSize), x1 = float(cx + halfSize);
                const float y0 = float(cy - halfSize), y1 = float(cy + halfSize);
                const float z = float(std::max(0.2, cz));
                const float sunAlpha = std::clamp(1.0f - 0.35f * celestial.skyBrightness, 0.35f, 1.0f);
                SunBillboard sb;
                sb.texture = &starTex_;
                sb.vertices = {{
                    {{x0, y1, z}, {sunAlpha, 1.0f, 1.0f}, {0.0f, 0.0f}},
                    {{x1, y1, z}, {sunAlpha, 1.0f, 1.0f}, {1.0f, 0.0f}},
                    {{x0, y0, z}, {sunAlpha, 1.0f, 1.0f}, {0.0f, 1.0f}},
                    {{x1, y1, z}, {sunAlpha, 1.0f, 1.0f}, {1.0f, 0.0f}},
                    {{x1, y0, z}, {sunAlpha, 1.0f, 1.0f}, {1.0f, 1.0f}},
                    {{x0, y0, z}, {sunAlpha, 1.0f, 1.0f}, {0.0f, 1.0f}},
                }};
                celestial.suns.push_back(std::move(sb));
            }
        }
    }
    const auto terrainTime = SDL_GetTicksNS() - beforeTerrain;
    const auto vessels = UpdateVessels(camera, groundFrame, view, height, vesselShadows, tiles.switched || reanchorTime, tiles.recentered, displays);
    const auto beforeBases = SDL_GetTicksNS();
    const auto baseUploadTime = UpdateBases(groundFrame.ToLocal(camera.origin)) ? SDL_GetTicksNS() - beforeBases : 0;
    std::filesystem::path samplePath;
    if (!captureDirectory_.empty()) {
        const auto sample = static_cast<long long>(std::floor(simTime * captureFps_ + 1e-6));
        if (sample != lastCapture_) {
            std::ostringstream filename;
            filename << "frame-" << std::setw(6) << std::setfill('0') << sample << ".bmp";
            samplePath = captureDirectory_ / filename.str();
            lastCapture_ = sample;
        }
    }
    auto groundUniform = MakeUniform(groundFrame, camera, SunPosition(), view.horizontal, view.vertical);
    groundUniform.hazeColor = BodyHazeColor(activeBody_);
    double groundSunVis = 1.0;
    float groundAmbient = globalAmbient;
    if (activeBody_ && activeRadius_ > 0.0) {
        VECTOR3 planetPos;
        oapiGetGlobalPos(activeBody_, &planetPos);
        const auto radial = Subtract(groundFrame.origin, planetPos);
        const auto toSun = Subtract(SunPosition(), groundFrame.origin);
        const double dist = std::sqrt(Dot(radial, radial));
        const double sunDist = std::sqrt(Dot(toSun, toSun));
        const auto star = oapiGetGbodyByIndex(0);
        const double starRadius = star ? oapiGetSize(star) : 6.96e8;
        if (dist > 0.0 && sunDist > 0.0) {
            const double elev = Dot(radial, toSun) / (dist * sunDist);
            const double solarAngle = std::asin(std::min(1.0, starRadius / sunDist));
            if (sunDist >= dist - activeRadius_)
                groundSunVis = SolarVisibility(activeRadius_, dist, solarAngle, elev);
            groundAmbient = SurfaceAtmosphericAmbient(activeBody_, elev, globalAmbient);
            groundUniform.sunColor = SolarAtmosphericColor(view, activeRadius_, dist, elev);
        }
    }
    groundUniform.lighting[0] = float(groundSunVis);
    groundUniform.lighting[1] = groundAmbient;
    groundUniform.lighting[2] = globalAmbient;
    groundUniform.lighting[3] = 0.0f;
    const bool presented = scene_.Present(draws_, groundUniform, view, distant_, samplePath, celestial);
    if (frameTrace_.is_open()) {
        const auto milliseconds = [](Uint64 time) { return double(time) / 1000000; };
        const auto& timing = scene_.Timings();
        frameTrace_ << simTime << ',' << milliseconds(previousFrame_ ? start - previousFrame_ : 0)
                    << ',' << milliseconds(SDL_GetTicksNS() - start) << ',' << milliseconds(terrainTime)
                    << ',' << tiles.staged << ',' << tiles.imagery << ',' << tiles.switched << ',' << vessels.poseUploaded
                    << ',' << vessels.shadowDrawn << ',' << milliseconds(baseUploadTime) << ',' << scene_.ShadowMapUpdated()
                    << ',' << milliseconds(timing.acquireNS) << ',' << milliseconds(reanchorTime)
                    << ',' << tiles.recentered << ',' << (terrain_ ? terrain_->VisibleCount() : 0) << ',' << (terrain_ ? terrain_->DetailCount() : 0)
                    << ',' << milliseconds(timing.fenceNS) << ',' << milliseconds(timing.acquireNS - timing.fenceNS)
                    << ',' << milliseconds(timing.encodeNS) << ',' << milliseconds(timing.submitNS)
                    << ',' << timing.terrainDraws << ',' << view.altitude << ',' << (terrain_ ? terrain_->LeafArea() : 0.0)
                    << ',' << draws_.size() << ",\"";
        if (focus) {
            for (const char* c = oapiGetVesselInterface(focus)->GetName(); *c; ++c) {
                if (*c == '"') frameTrace_ << '"';
                frameTrace_ << *c;
            }
        }
        frameTrace_ << "\"\n";
        previousFrame_ = start;
    }
    return presented;
}

void OrbiterScene::Close() noexcept
{
    captureDirectory_.clear();
    CloseWorld();
    scene_.Close();
    if (frameTrace_.is_open()) frameTrace_.close();
}

std::string OrbiterScene::FlightTitle() const
{
    const auto name = windowTitle;
    if (!focus_) return name;
    auto* vessel = oapiGetVesselInterface(focus_);
    std::ostringstream title;
    title << name << " - " << vessel->GetName() << (oapiGetPause() ? " | Paused" : "") << std::fixed << std::setprecision(0)
          << " | " << vessel->GetAirspeed() << " m/s | " << vessel->GetAltitude(ALTMODE_GROUND)
          << " m AGL | Main " << 100 * vessel->GetThrusterGroupLevel(THGROUP_MAIN) << '%';
    return title.str();
}

} // namespace orbiter::vulkan
