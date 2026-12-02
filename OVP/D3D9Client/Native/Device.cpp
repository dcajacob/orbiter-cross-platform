// Part of the Orbiter Visualisation Project D3D9 client.
// Dual licensed under GPL v3 and LGPL v3. See ../GPL.txt and ../LGPL.txt.
// Material, sunlight and effect behavior derived from the community D3D9 client.
// Copyright (C) 2006-2026 Martin Schweiger, 2011-2026 Jarmo Nikkanen,
// and 2012-2016 Émile "Bibi Uncle" Grégoire.
#include "VulkanScene.h"
#include <d3d9.h>
#include <wsi/native_sdl3.h>
#include "CommunityShaders.h"
#include "CloudLayer.h"
#include "OrbiterPlanetData.h"
#include "MeshMipmaps.h"
#include "OrbitalDepth.h"
#include "../../OGLClient/SceneSamples.h"
#ifdef ORBITER_DXVK_IMGUI
#include "imgui_impl_dx9.h"
#endif
#include "OrbitalLight.h"
#include "Production/OrbitalVesselLight.h"
#include "ReflectionSky.h"
#include "Config.h"
#include "Planet.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <sstream>
#include <stdexcept>

namespace orbiter::vulkan {
namespace {

void Check(HRESULT hr, const char* what)
{
    if (FAILED(hr)) {
        std::ostringstream message;
        message << what << " failed (D3D9 HRESULT 0x" << std::hex << static_cast<DWORD>(hr) << ")";
        throw std::runtime_error(message.str());
    }
}

struct ReleaseCom {
    template<class T> void operator()(T* resource) const { resource->Release(); }
};
template<class T> using Com = std::unique_ptr<T, ReleaseCom>;

using Color = std::array<float, 4>;

struct Mesh {
    Com<IDirect3DVertexBuffer9> vertices;
    Com<IDirect3DIndexBuffer9> indices;
    std::vector<Com<IDirect3DTexture9>> textures;
    std::vector<Color> diffuseFilters;
    std::vector<Group> groups;
    unsigned vertexCount = 0, indexCount = 0;
};
struct EnvironmentSky {
    struct Vertex { float x, y, z, rhw; DWORD color; };
    std::array<std::vector<Vertex>,6> faces;
    VECTOR3 zenith{}, sun{};
    double altitude = 0;
};
struct Tile {
    VECTOR3 origin;
    Mesh mesh;
    Com<IDirect3DTexture9> mask;
    Color maskUv{1, 1, 0, 0};
    float boundingRadius = 0;
    bool visible = false;
};
using Tiles = std::map<TileKey, Tile>;

struct Ship {
    Mesh mesh;
    Com<IDirect3DVertexBuffer9> shadow;
    VECTOR3 center{};
    double radius = 0;
    bool reflective = false, environmentReady = false;
    Com<IDirect3DCubeTexture9> environment;
    EnvironmentSky sky;
    Tiles reflectedClouds;
    double cloudRotation = 0;
    bool pendingClouds = false;
    unsigned face = 6;
    VECTOR3 environmentOrigin{}, environmentSun{};
    std::uint64_t environmentRevision = 0;

    void UpdateBounds(const std::vector<Vertex>& vertices)
    {
        if (vertices.empty()) { radius = 0; return; }
        VECTOR3 lo{}, hi{};
        for (int i = 0; i < 3; ++i) lo.data[i] = hi.data[i] = vertices.front().position[i];
        for (const auto& v : vertices) {
            for (int i = 0; i < 3; ++i) {
                lo.data[i] = std::min(lo.data[i], double(v.position[i]));
                hi.data[i] = std::max(hi.data[i], double(v.position[i]));
            }
        }
        center = Scale(Add(lo, hi), 0.5);
        const auto span = Subtract(hi, lo);
        radius = 1.02 * 0.5 * std::sqrt(Dot(span, span));
    }
};
struct CachedImage {
    Com<IDirect3DTexture9> texture;
    std::uint64_t revision = 0;
};
struct Program {
    Com<IDirect3DVertexShader9> vertex;
    Com<IDirect3DPixelShader9> pixel;
};

constexpr float identity[] = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
constexpr Color white{1,1,1,1}, black{0,0,0,0};

DWORD SkyBackground(const EarthView& earth, const Color& tint, double scaleAltMeters)
{
    if (!earth.atmosphere) return D3DCOLOR_XRGB(0,0,0);
    const auto up = Scale(earth.camera.origin, 1.0 / std::max(1., std::sqrt(Dot(earth.camera.origin, earth.camera.origin))));
    const auto daylight = std::clamp(6.0 * Dot(up, earth.sun) + 0.3, 0.0, 1.0);
    const auto sky = daylight * std::exp(-std::max(0.0, earth.altitude) / std::max(1000.0, scaleAltMeters));
    return D3DCOLOR_XRGB(
        std::clamp(int(std::lround(255.0 * tint[0] * sky)), 0, 255),
        std::clamp(int(std::lround(255.0 * tint[1] * sky)), 0, 255),
        std::clamp(int(std::lround(255.0 * tint[2] * sky)), 0, 255));
}

D3DFORMAT Format(const TextureData& image)
{
    switch (image.format) {
    case SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM: return D3DFMT_A8B8G8R8;
    case SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM: return D3DFMT_A8R8G8B8;
    case SDL_GPU_TEXTUREFORMAT_BC1_RGBA_UNORM: return D3DFMT_DXT1;
    case SDL_GPU_TEXTUREFORMAT_BC2_RGBA_UNORM: return D3DFMT_DXT3;
    case SDL_GPU_TEXTUREFORMAT_BC3_RGBA_UNORM: return D3DFMT_DXT5;
    default: throw std::runtime_error("Unsupported native D3D9 texture format");
    }
}

template<class Buffer, class T>
void Upload(Buffer* buffer, const std::vector<T>& data)
{
    void* mapped = nullptr;
    Check(buffer->Lock(0, 0, &mapped, 0), "Lock mesh buffer");
    std::memcpy(mapped, data.data(), data.size() * sizeof(T));
    Check(buffer->Unlock(), "Unlock mesh buffer");
}

UINT BufferSize(size_t count, size_t stride)
{
    if (count > std::numeric_limits<UINT>::max() / stride)
        throw std::runtime_error("Mesh exceeds D3D9 buffer limit");
    return static_cast<UINT>(count * stride);
}
} // namespace

struct Scene::Device {
    SDL_Window* window;
    Com<IDirect3D9> api;
    Com<IDirect3DDevice9> gpu;
    D3DPRESENT_PARAMETERS presentation{};
    Com<IDirect3DVertexDeclaration9> layout;
    Program orbitSky, daySky, plumes, stars, rings, panel, cockpit, vessel, vesselCloud, base, planet, clouds, shadow, earthTerrain;
    Com<IDirect3DVertexBuffer9> starVertices;
    unsigned starCount = 0;
    std::map<OBJHANDLE, Mesh> legacyBodies, legacyClouds, planetaryRings;
    Color skyTint{117.f / 255.f, 172.f / 255.f, 220.f / 255.f, 1.f};
    double skyScaleAlt = 11500.0;
    std::optional<TerrainProfile> terrainProfile;
    TerrainProfile::Constants airConstants{};
    int environmentMode = 1, environmentSize = 256, environmentFaces = 1, enableGlass = 1;
    std::uint64_t environmentRevision = 1;
    Com<IDirect3DSurface9> environmentDepth;
    double minimumRadius = 0;
    Color landViewGrid{};
    CloudLayer cloudLayer;
    std::map<TileKey, Tile> cloudTiles;
    Com<IDirect3DTexture9> whiteTexture, blackTexture, landMaskDefault;
    Com<IDirect3DTexture9> shadowMask;
    Com<IDirect3DSurface9> shadowMaskDepth;
    Program vesselDepth, reflectionShadow;
    float groundShadowOpacity = 0;
    int terrainShadowing = 2;
    Com<IDirect3DTexture9> vesselMap;
    Com<IDirect3DSurface9> vesselMapDepth;
    unsigned vesselMapSize = 0;
    int maxVesselMapSize = 2048, vesselShadowMode = 1;
    OBJHANDLE shadowedVessel = nullptr;
    std::array<float, 16> cachedLightProjection{}, receiverProjection{};
    Color shadowParameters{};
    Planet* planetBody = nullptr;
    double starRadius = 0;
    // Menu icons keep texture IDs across world loads. Surface release or device
    // destruction ends their lifetime.
    std::map<const TextureData*, CachedImage> panelTextures;
    std::map<OBJHANDLE, Ship> ships;
    struct BaseEntry {
        Mesh mesh;
        std::vector<Vertex> vertices;
        Com<IDirect3DVertexBuffer9> shadow;
        bool castsShadows = false;
        bool shadowValid = false;
        float sunX = 0, sunY = 0, sunZ = 0;
        float groundY = 0;
    };
    std::map<unsigned, BaseEntry> bases;
    std::map<OBJHANDLE, Tiles> terrainTiles;
    DWORD anisotropy = 1, meshAnisotropy = 1;
    int meshMipPolicy = 1;
    Color atmosphere{}; // dispersion, sea-level ambient, global ambient, angular solar radius

    explicit Device(SDL_Window* target) : window(target)
    {
        // DXVK uses this setting to interpret HWND as an SDL3 window pointer.
        const char* wsi = SDL_getenv_unsafe("DXVK_WSI_DRIVER");
        if (!wsi || std::strcmp(wsi, "SDL3") != 0)
            Require(SDL_setenv_unsafe("DXVK_WSI_DRIVER", "SDL3", 1) == 0, "Select DXVK SDL3 window system");
        api.reset(CreateOrbitalD3D());
        if (!api) throw std::runtime_error("DXVK Native could not create IDirect3D9");
        presentation.Windowed = TRUE;
        presentation.SwapEffect = D3DSWAPEFFECT_DISCARD;
        presentation.BackBufferFormat = D3DFMT_X8R8G8B8;
        presentation.BackBufferCount = 1;
        presentation.hDeviceWindow = dxvk::wsi::toHwnd(window);
        presentation.EnableAutoDepthStencil = TRUE;
        presentation.AutoDepthStencilFormat = orbitalDepthFormat;
        const auto* program = production::GetNativeRenderContext().programFiles;
        int taps = 4, textureMips = 1, sceneAA = 4;
        if (program && program->Contains("D3D9Client.cfg")) {
            std::ifstream options(program->Resolve("D3D9Client.cfg"));
            GetItemInt(options, "Anisotrophy", taps);
            GetItemInt(options, "TextureMips", textureMips);
            GetItemInt(options, "SceneAntialias", sceneAA);
            GetItemInt(options, "EnvMapMode", environmentMode);
            GetItemInt(options, "EnableGlass", enableGlass);
            environmentMode = std::clamp(environmentMode, 0, 2);
            GetItemInt(options, "EnvMapSize", environmentSize);
            GetItemInt(options, "EnvMapFaces", environmentFaces);
            environmentSize = std::clamp(environmentSize, 64, 512);
            environmentFaces = std::clamp(environmentFaces, 1, 3);
            GetItemInt(options, "TerrainShadowing", terrainShadowing);
            GetItemInt(options, "ShadowMapMode", vesselShadowMode);
            GetItemInt(options, "ShadowMapSize", maxVesselMapSize);
            maxVesselMapSize = std::clamp(maxVesselMapSize, 512, 4096);
        }
        sceneAA = orbiter::graphics::SceneSamples(*production::GetNativeRenderContext().configuration, sceneAA);
        const bool noVsync = production::GetNativeRenderContext().configuration->CfgDevPrm.bNoVsync;
        presentation.PresentationInterval = noVsync ? D3DPRESENT_INTERVAL_IMMEDIATE : D3DPRESENT_INTERVAL_ONE;
        int w, h;
        SDL_GetWindowSizeInPixels(window, &w, &h);
        presentation.BackBufferWidth = w;
        presentation.BackBufferHeight = h;
        IDirect3DDevice9* device = nullptr;
        Check(CreateOrbitalDevice(*api, presentation, sceneAA,
            D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_FPU_PRESERVE, &device), "Create native DXVK device");
        gpu.reset(device);
        SceneLog("Native D3D9 scene samples: " + std::to_string(std::max(1, int(presentation.MultiSampleType)))
            + " (requested " + std::to_string(sceneAA) + ")");
        D3DCAPS9 caps{};
        Check(gpu->GetDeviceCaps(&caps), "Query D3D9 capabilities");
        meshMipPolicy = std::clamp(textureMips, 0, 2);
        if (caps.TextureFilterCaps & D3DPTFILTERCAPS_MINFANISOTROPIC) {
            anisotropy = std::clamp<DWORD>(caps.MaxAnisotropy, 1, 8);
            meshAnisotropy = std::min<DWORD>(caps.MaxAnisotropy, std::clamp(taps, 1, 16));
        }
        const D3DVERTEXELEMENT9 elements[] = {
            {0,0,D3DDECLTYPE_FLOAT3,D3DDECLMETHOD_DEFAULT,D3DDECLUSAGE_POSITION,0},
            {0,12,D3DDECLTYPE_FLOAT3,D3DDECLMETHOD_DEFAULT,D3DDECLUSAGE_NORMAL,0},
            {0,24,D3DDECLTYPE_FLOAT2,D3DDECLMETHOD_DEFAULT,D3DDECLUSAGE_TEXCOORD,0},
            D3DDECL_END()
        };
        IDirect3DVertexDeclaration9* declaration = nullptr;
        Check(gpu->CreateVertexDeclaration(elements, &declaration), "Create Orbiter mesh declaration");
        layout.reset(declaration);
        vesselDepth = Effect(ShadowMapOIT_VS, VesselDepthPS);
        earthTerrain = Effect(EarthTerrainVS, EarthTerrainPS);
        orbitSky = Effect(OrbitSkyVS,OrbitSkyPS);
        daySky = Effect(OrbitSkyVS,DaySkyPS);
        plumes = Effect(PlumeVS,PlumePS);
        stars = Effect(StarVS,StarPS);
        rings = Effect(RingVS,RingPS);
        panel = Effect(BasicVS, PanelTechPS);
        cockpit = Effect(BasicVS, CockpitPS);
        vessel = Effect(FAST_VS, VesselPS);
        vesselCloud = Effect(FAST_VS, VesselCloudPS);
        base = Effect(BaseTileVS, ShadowedBasePS);
        planet = Effect(PlanetTechVS, ShadowedPlanetPS);
        clouds = Effect(PlanetTechVS, CloudFacePS);
        reflectionShadow = Effect(ShadowMeshTechVS, ShadowTechPS);
        shadow = Effect(ShadowMeshTechVS, ProjectedDepthPS);
        TextureData pixel;
        pixel.width = pixel.height = 1;
        pixel.pixels.assign(4, 255);
        whiteTexture = Texture(pixel);
        pixel.pixels.assign(4, 0);
        blackTexture = Texture(pixel);
        pixel.pixels = {0, 0, 0, 255};
        landMaskDefault = Texture(pixel);
        D3DADAPTER_IDENTIFIER9 adapter{};
        Check(api->GetAdapterIdentifier(0, 0, &adapter), "Query DXVK adapter");
        SceneLog(std::string("Native D3D9 adapter: ") + adapter.Description);
    }

    Program Effect(const DWORD* vs, const DWORD* ps)
    {
        Program result;
        IDirect3DVertexShader9* vertex = nullptr;
        Check(gpu->CreateVertexShader(vs, &vertex), "Create community vertex shader");
        result.vertex.reset(vertex);
        IDirect3DPixelShader9* pixel = nullptr;
        Check(gpu->CreatePixelShader(ps, &pixel), "Create community pixel shader");
        result.pixel.reset(pixel);
        return result;
    }

    Com<IDirect3DTexture9> Texture(const TextureData& image)
    {
        if (image.blockBytes && ((image.width & 3) || (image.height & 3))) {
            TextureData decoded = image;
            MakeTextureWritable(decoded);
            return Texture(image.levels > 1 ? MakeMeshMipChain(decoded) : decoded);
        }
        IDirect3DTexture9* raw = nullptr;
        Check(gpu->CreateTexture(image.width, image.height, image.levels, 0, Format(image), D3DPOOL_MANAGED,
            &raw, nullptr), "Allocate D3D9 texture");
        Com<IDirect3DTexture9> result(raw);
        WriteTexture(raw, image);
        return result;
    }

    void WriteTexture(IDirect3DTexture9* raw, const TextureData& image)
    {
        auto width = image.width, height = image.height;
        size_t offset = 0;
        for (unsigned level = 0; level < image.levels; ++level) {
            const unsigned rows = image.blockBytes ? (height + 3) / 4 : height;
            const auto levelSize = LevelSize(image, width, height);
            const unsigned rowBytes = levelSize / rows;
            if (offset + levelSize > image.pixels.size()) throw std::runtime_error("Truncated D3D9 texture");
            D3DLOCKED_RECT lock{};
            Check(raw->LockRect(level, &lock, nullptr, 0), "Lock texture");
            for (unsigned row = 0; row < rows; ++row)
                std::memcpy(static_cast<char*>(lock.pBits) + row * lock.Pitch,
                    image.pixels.data() + offset + row * rowBytes, rowBytes);
            Check(raw->UnlockRect(level), "Unlock texture");
            offset += levelSize;
            width = std::max(1u, width / 2);
            height = std::max(1u, height / 2);
        }
    }

    Com<IDirect3DVertexBuffer9> Vertices(const std::vector<Vertex>& data)
    {
        IDirect3DVertexBuffer9* raw = nullptr;
        Check(gpu->CreateVertexBuffer(BufferSize(data.size(), sizeof(Vertex)), D3DUSAGE_WRITEONLY, 0,
            D3DPOOL_MANAGED, &raw, nullptr), "Create vertex buffer");
        Com<IDirect3DVertexBuffer9> result(raw);
        Upload(raw, data);
        return result;
    }

    Mesh Geometry(const std::vector<Vertex>& vertices, const std::vector<std::uint32_t>& indices)
    {
        Mesh mesh;
        if (indices.empty() || vertices.empty()) return mesh;
        mesh.vertices = Vertices(vertices);
        IDirect3DIndexBuffer9* raw = nullptr;
        Check(gpu->CreateIndexBuffer(BufferSize(indices.size(), sizeof(std::uint32_t)), D3DUSAGE_WRITEONLY,
            D3DFMT_INDEX32, D3DPOOL_MANAGED, &raw, nullptr), "Create index buffer");
        mesh.indices.reset(raw);
        Upload(raw, indices);
        mesh.vertexCount = static_cast<unsigned>(vertices.size());
        mesh.indexCount = static_cast<unsigned>(indices.size());
        return mesh;
    }

    Mesh Geometry(const SceneMesh& source, bool vesselTexture = false)
    {
        auto mesh = Geometry(source.vertices, source.indices);
        for (const auto* image : source.textures) {
            TextureData decoded;
            const TextureData* src = image;
            if (src && src->blockBytes && ((src->width & 3) || (src->height & 3))) {
                decoded = *src;
                MakeTextureWritable(decoded);
                src = &decoded;
            }
            if (src && vesselTexture && (meshMipPolicy == 2 || (meshMipPolicy == 1 && src->levels == 1)) &&
                src->levels < MipCount(src->width, src->height))
                mesh.textures.push_back(Texture(MakeMeshMipChain(*src)));
            else
                mesh.textures.push_back(src ? Texture(*src) : nullptr);
            if (vesselTexture) {
                const char* xps = SDL_getenv("ORBITER_D3D9_XPS15_DIFFUSE");
                const bool xps15 = xps && std::strcmp(xps, "1") == 0;
                const bool filtered = xps15 && image && meshAnisotropy == 4 && mesh.textures.back()->GetLevelCount() > 1;
                mesh.diffuseFilters.push_back(filtered
                    ? Color{float(image->width), float(image->height), 0.f, 0.f}
                    : Color{});
            }
        }
        mesh.groups = source.groups;
        return mesh;
    }

    void ConfigurePlanet(Planet& earth)
    {
        planetBody = &earth;
        const auto& context = production::GetNativeRenderContext();
        terrainProfile = std::strcmp(earth.Name(), "Earth") == 0 && earth.AtmParams()
            ? TerrainProfile::Load(context.configurationFiles, context.programFiles, earth.Name())
            : std::nullopt;
        const double minElevation = *static_cast<const double*>(earth.GetParam(OBJPRM_PLANET_MINELEVATION));
        const double maxElevation = *static_cast<const double*>(earth.GetParam(OBJPRM_PLANET_MAXELEVATION));
        groundShadowOpacity = 1.f - float(*static_cast<const double*>(earth.GetParam(OBJPRM_PLANET_SHADOWCOLOUR)));
        minimumRadius = earth.Size() + minElevation;
        if (terrainProfile) {
            // Scatter.hlsl Wc and Nc define the spatial and elevation sampling of LandView.
            landViewGrid = {float(minElevation), float(maxElevation - minElevation),
                terrainProfile->highQuality ? 128.f : 72.f, terrainProfile->highQuality ? 8.f : 6.f};
        }
        SceneLog(std::string(earth.Name()) + (terrainProfile ? " terrain: atmospheric shading profile loaded" :
                                                               " terrain: using legacy surface lighting"));
        const auto* atm = earth.AtmParams();
        if (std::strcmp(earth.Name(), "Earth") == 0) {
            skyTint = {117.f / 255.f, 172.f / 255.f, 220.f / 255.f, 1.f};
            skyScaleAlt = 11500.0;
        } else if (atm) {
            const auto* haze = static_cast<const VECTOR3*>(earth.GetParam(OBJPRM_PLANET_HAZECOLOUR));
            const VECTOR3 c = haze ? Scale(Add(atm->color0, *haze), 0.5) : VECTOR3{atm->color0.x, atm->color0.y, atm->color0.z};
            skyTint = {float(std::clamp(c.x, 0.0, 1.0)), float(std::clamp(c.y, 0.0, 1.0)), float(std::clamp(c.z, 0.0, 1.0)), 1.f};
            skyScaleAlt = atm->horizonalt > 0.0 ? std::max(5000.0, atm->horizonalt * 0.2) : 11500.0;
        } else {
            skyTint = black;
            skyScaleAlt = 11500.0;
        }
        const float density = atm ? float(std::log1p(atm->rho0)) : 0;
        const auto* star = static_cast<const Body*>(oapiGetGbodyByIndex(0));
        starRadius = star->Size();
        VECTOR3 planetPosition;
        oapiGetGlobalPos(&earth, &planetPosition);
        const auto toSun = Subtract(SunPosition(), planetPosition);
        const auto ambient = context.configuration->CfgVisualPrm.AmbientLevel;
        // D3D9Effect::InitLegacyAtmosphere supplies these to LegacySunColor.
        atmosphere = {atm ? std::clamp(density, .02f, .9f) : 0.f, std::min(.7f, density*.4f),
            float(ambient)/255.f, float(star->Size()/std::sqrt(Dot(toSun,toSun)))};
    }

    void SurfaceLight(float elevation, float visibility, float airFraction, float orbitalFill = 0)
    {
        Constants(11, white);
        Constants(12, black);
        // D3D9Util::SurfaceLighting. Both sunlight and ambient vary through twilight.
        const auto saturate = [](float v) { return std::clamp(v, 0.f, 1.f); };
        const float ambient = std::max(atmosphere[2],
            airFraction*(atmosphere[1]*saturate((elevation+.242f)/.342f)-.05f));
        const float dispersion = airFraction*atmosphere[0]*(1-saturate(elevation/.173f));
        const float direct = visibility*(1-.5f*ambient);
        Constants(9, {direct*(1-.65f*dispersion),direct*(1-.75f*dispersion),direct*(1-dispersion),1});
        const float fill = std::max(ambient, orbitalFill);
        Constants(10, {fill,fill,fill,1});
    }

    void GroundLight(const EarthView& earth)
    {
        const double distance = std::sqrt(Dot(earth.ground.origin, earth.ground.origin));
        const double elevation = Dot(earth.ground.origin, earth.sun) / distance;
        SurfaceLight(float(elevation), float(SolarVisibility(earth.radius, distance, atmosphere[3], elevation)), 1);
    }

    void VesselLight(OBJHANDLE handle)
    {
        // Evaluate occultation at the mesh's vessel, independently of the
        // camera and the surface patch currently used for ground rendering.
        VECTOR3 vesselPosition, planetPosition;
        oapiGetGlobalPos(handle, &vesselPosition);
        oapiGetGlobalPos(planetBody, &planetPosition);
        const auto radial = Subtract(vesselPosition, planetPosition);
        const auto sunlight = Subtract(SunPosition(), vesselPosition);
        const double distance = std::sqrt(Dot(radial, radial));
        const double toSun = std::sqrt(Dot(sunlight, sunlight));
        const double elevation = Dot(radial, sunlight) / std::max(1., distance * toSun);
        const double sunAngle = std::asin(std::min(1., starRadius / toSun));
        const double radius = planetBody->Size();
        const double visibility = toSun < distance - radius ? 1. :
            SolarVisibility(radius, distance, sunAngle, elevation);
        const bool vcInternal = oapiCameraInternal() && oapiCockpitMode() == COCKPIT_VIRTUAL && handle == oapiGetFocusObject();
        const float fill = std::max(vcInternal ? 0.22f : 0.f,
            float(orbiter::production::OrbitalVesselFill(radius, distance, elevation)));
        if (terrainProfile) {
            VECTOR3 camera;
            oapiCameraGlobalPos(&camera);
            camera = Subtract(camera, planetPosition);
            const auto sun = Scale(sunlight, 1. / std::max(1., toSun));
            const auto light = ObjectLight(airConstants, terrainProfile->objectSunIntensity, radius,
                {radial.x, radial.y, radial.z}, {camera.x, camera.y, camera.z},
                {sun.x, sun.y, sun.z}, visibility);
            const auto upload = [&](unsigned reg, const Vector& value) {
                Constants(reg, {float(value.x), float(value.y), float(value.z), 1});
            };
            upload(9, light.direct);
            upload(10, {std::max(double(fill),light.ambient.x), std::max(double(fill),light.ambient.y),
                        std::max(double(fill),light.ambient.z)});
            upload(11, light.transmission);
            upload(12, light.inscatter);
            return;
        }
        const auto* atm = planetBody->AtmParams();
        const auto* vessel = oapiGetVesselInterface(handle);
        const float airFraction = atm && atm->rho0 > 0 && vessel->GetAtmRef() == planetBody
            ? float(std::clamp(vessel->GetAtmDensity() / atm->rho0, 0., 1.)) : 0.f;
        SurfaceLight(float(elevation), float(visibility), airFraction, fill);
    }

    void Use(const Program& program)
    {
        Check(gpu->SetVertexShader(program.vertex.get()), "Bind vertex shader");
        Check(gpu->SetPixelShader(program.pixel.get()), "Bind pixel shader");
    }

    void Constants(unsigned slot, const Color& value)
    {
        gpu->SetVertexShaderConstantF(slot, value.data(), 1);
        gpu->SetPixelShaderConstantF(slot, value.data(), 1);
    }

    const SceneLocalLights* localLights = nullptr;
    void BindLights(const SceneUniform& u, bool enabled, bool cockpit = false)
    {
        const auto block = enabled ? localLights->ForReceiver(u.projection, cockpit) : LightUniform{};
        const auto registers = 1 + 5 * unsigned(block.count[0]);
        gpu->SetPixelShaderConstantF(64, reinterpret_cast<const float*>(&block), registers);
    }

    void Camera(const SceneUniform& u)
    {
        // Camera-relative positions preserve local precision and supply the
        // eye vector expected by FAST_VS and the two surface techniques.
        float world[16], vp[16];
        std::memcpy(world, identity, sizeof(world));
        std::memcpy(vp, u.projection, sizeof(vp));
        for (unsigned i = 0; i < 3; ++i) world[12+i] = -u.eye[i];
        vp[12] = vp[13] = vp[15] = 0;
        gpu->SetVertexShaderConstantF(0, world, 4);
        gpu->SetVertexShaderConstantF(4, vp, 4);
        const Color forward{vp[3], vp[7], vp[11], 0};
        gpu->SetPixelShaderConstantF(31, forward.data(), 1);
        Constants(8, {-u.light[0], -u.light[1], -u.light[2], 0});
    }

    void BindVertexData(const Mesh& mesh, IDirect3DVertexBuffer9* vertices)
    {
        Check(gpu->SetStreamSource(0, vertices, 0, sizeof(Vertex)), "Bind vertices");
        Check(gpu->SetIndices(mesh.indices.get()), "Bind indices");
    }

    void BindGroup(const Mesh& mesh, const Group& group)
    {
        // D3D9Mesh user flags control FAST_PS material lighting and both alpha tests.
        const Color flags{float(bool(group.userFlags & 0x04)), float(bool(group.userFlags & 0x10)),
            float(bool(group.userFlags & 0x20)),
            group.material.ambient[3] > 5.5f ? 3.f : group.material.ambient[3] == 2.f ? -1.f : group.pbr ? (group.convertReflectivity ? 2.f : 1.f) : 0.f};
        gpu->SetPixelShaderConstantF(27, flags.data(), 1);
        auto* texture = mesh.textures.at(group.textureIndex).get();
        gpu->SetTexture(0, texture ? texture : whiteTexture.get());
    }

    void Draw(const Mesh& mesh, DrawPass pass)
    {
        if (!mesh.vertices) return;
        BindVertexData(mesh, mesh.vertices.get());
        for (const auto& group : mesh.groups) {
            if (group.pass != pass || !group.indexCount) continue;
            const auto& material = group.material;
            Constants(13, {material.diffuse[3],0,0,0});
            Constants(16, material.diffuse);
            // D3D9Mesh::SetMaterial disables specular reflection for zero-power materials.
            Constants(17, material.specular[3] < 0.1f ? black : material.specular);
            Constants(18, material.ambient);
            Constants(19, material.emission);
            if (group.pbr) {
                Constants(20, group.reflect);
                Constants(22, group.fresnel);
                Constants(23, group.smoothness);
            }
            const Color filter = mesh.diffuseFilters.empty() ? Color{} : mesh.diffuseFilters.at(group.textureIndex);
            gpu->SetPixelShaderConstantF(59, filter.data(), 1);
            BindGroup(mesh, group);
            Check(gpu->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0, mesh.vertexCount,
                group.firstIndex, group.indexCount / 3), "Draw community mesh pass");
        }
    }

    Tile UploadTile(const TerrainMesh& source)
    {
        Tile tile{source.origin, Geometry(source.vertices, source.indices)};
        tile.mesh.textures.push_back(Texture(source.texture));
        if (source.maskTexture.width > 0) tile.mask = Texture(source.maskTexture);
        tile.maskUv = source.maskUv;
        for (const auto& v : source.vertices)
            tile.boundingRadius = std::max(tile.boundingRadius, std::hypot(v.position[0], v.position[1], v.position[2]));
        return tile;
    }

    unsigned DrawTiles(std::map<TileKey, Tile>& layer, const EarthView& earth, bool atmospheric = false, bool local = false)
    {
        unsigned draws = 0;
        const auto& visual = production::GetNativeRenderContext().configuration->CfgVisualPrm;
        const Color surfaceFlags{
            visual.bNightlights ? float(std::max(0.0, visual.LightBrightness)) : 0.0f,
            visual.bWaterreflect ? 1.0f : 0.0f,
            visual.bSpecularRipple ? 0.032268f : 0.030f, 0.0f};
        for (auto& [key, tile] : layer) {
            if (!tile.visible || !tile.mesh.vertices) continue;
            const auto offset = Subtract(tile.origin, earth.camera.origin);
            const auto x = Dot(offset, earth.camera.axes[0]);
            const auto y = Dot(offset, earth.camera.axes[1]);
            const auto z = Dot(offset, earth.camera.axes[2]);
            if (z < -tile.boundingRadius ||
                std::abs(x) * earth.horizontal - z > tile.boundingRadius * std::hypot(1.0, earth.horizontal) ||
                std::abs(y) * earth.vertical - z > tile.boundingRadius * std::hypot(1.0, earth.vertical)) continue;
            SceneUniform tileView{};
            for (int i = 0; i < 3; ++i) {
                tileView.projection[4*i] = float(earth.horizontal * earth.camera.axes[0].data[i]);
                tileView.projection[4*i+1] = float(earth.vertical * earth.camera.axes[1].data[i]);
                tileView.projection[4*i+3] = float(earth.camera.axes[2].data[i]);
                tileView.eye[i] = -float(offset.data[i]);
                tileView.light[i] = float(earth.sun.data[i]);
            }
            tileView.projection[14] = 0.1f;
            if (!draws) {
                BindLights(tileView, local);
                if (atmospheric) {
                    gpu->SetPixelShaderConstantF(44, surfaceFlags.data(), 1);
                    gpu->SetSamplerState(1, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
                    gpu->SetSamplerState(1, D3DSAMP_MINFILTER, anisotropy > 1 ? D3DTEXF_ANISOTROPIC : D3DTEXF_LINEAR);
                    gpu->SetSamplerState(1, D3DSAMP_MIPFILTER, D3DTEXF_LINEAR);
                    gpu->SetSamplerState(1, D3DSAMP_MAXANISOTROPY, anisotropy);
                    gpu->SetSamplerState(1, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
                    gpu->SetSamplerState(1, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
                }
            }
            Camera(tileView);
            if (atmospheric) {
                const Color center{float(tile.origin.x),float(tile.origin.y),float(tile.origin.z),0};
                gpu->SetVertexShaderConstantF(39,center.data(),1);
                gpu->SetPixelShaderConstantF(43, tile.maskUv.data(), 1);
                gpu->SetTexture(1, tile.mask ? tile.mask.get() : landMaskDefault.get());
            } else {
                gpu->SetTexture(1, blackTexture.get());
            }
            BindVertexData(tile.mesh, tile.mesh.vertices.get());
            gpu->SetTexture(0, tile.mesh.textures.front().get());
            Check(gpu->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0, tile.mesh.vertexCount, 0,
                tile.mesh.indexCount / 3), "Draw planet tile");
            ++draws;
        }
        return draws;
    }

    unsigned DrawTerrain(const EarthView& earth, const TerrainProfile::Constants& constants, bool local = false)
    {
        GroundLight(earth);
        Constants(14, {1,0,1,0});                     // full tile UV range
        Constants(15, black);
        Constants(16, white);                           // Mat.diffuse
        Constants(17, white);                           // Mat.ambient
        Constants(26, atmosphere);
        SetOrbitalView(earth);
        if (terrainProfile) {
            for (unsigned i = 0; i < constants.size(); ++i)
                gpu->SetVertexShaderConstantF(32 + i, constants[i].data(), 1);
            gpu->SetPixelShaderConstantF(36, constants[4].data(), 1);
            // VPlanetAtmo's sun-aligned tangent frame for the land-view table.
            const double camRadius = std::sqrt(Dot(earth.camera.origin, earth.camera.origin));
            const auto up = Scale(earth.camera.origin, 1. / std::max(1., camRadius));
            auto zeroAz = crossp(up, earth.sun);
            if (Dot(zeroAz, zeroAz) < 1e-16) {
                const VECTOR3 axis = std::abs(up.x) < .9 ? VECTOR3{1,0,0} : VECTOR3{0,1,0};
                zeroAz = crossp(up, axis);
            }
            zeroAz = Scale(zeroAz, 1 / std::sqrt(Dot(zeroAz, zeroAz)));
            const auto sunAz = crossp(up, zeroAz);
            const double horizon = std::sqrt(std::max(0., (camRadius-minimumRadius)*(camRadius+minimumRadius)));
            const Color landAxisU{float(zeroAz.x),float(zeroAz.y),float(zeroAz.z),float(camRadius)};
            const Color landAxisV{float(sunAz.x),float(sunAz.y),float(sunAz.z),float(horizon / std::max(1., camRadius))};
            gpu->SetVertexShaderConstantF(40, landViewGrid.data(), 1);
            gpu->SetVertexShaderConstantF(41, landAxisU.data(), 1);
            gpu->SetVertexShaderConstantF(42, landAxisV.data(), 1);
            Use(earthTerrain);
        } else {
            Use(planet);
        }
        const auto tilesIt = terrainTiles.find(planetBody);
        if (tilesIt == terrainTiles.end()) return 0;
        return DrawTiles(tilesIt->second, earth, terrainProfile.has_value(), local);
    }

    void DrawReflectionTerrain(const EarthView& view)
    {
        // The ground shadow texture uses main-camera screen coordinates.
        gpu->SetTexture(3, blackTexture.get());
        gpu->SetVertexDeclaration(layout.get());
        gpu->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
        gpu->SetRenderState(D3DRS_ZENABLE, TRUE);
        gpu->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
        gpu->SetRenderState(D3DRS_ZFUNC, D3DCMP_GREATEREQUAL);
        gpu->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
        SetMinification(anisotropy);
        gpu->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
        gpu->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_LINEAR);
        gpu->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
        gpu->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
        const auto profile = terrainProfile ? terrainProfile->Uniforms(view.altitude, minimumRadius, atmosphere[2])
                                            : TerrainProfile::Constants{};
        DrawTerrain(view, profile);
    }

    // Each reflection probe and the main camera retain their own bounded tile selection.
    bool PrepareClouds(Tiles& resident, const CloudSelection& wanted, double radius, bool& pending)
    {
        pending = false;
        if (!production::GetNativeRenderContext().configuration->CfgVisualPrm.bClouds) {
            resident.clear();
            return false;
        }
        std::set<TileKey> loaded;
        for (auto it = resident.begin(); it != resident.end();) {
            if (!wanted.count(it->first)) it = resident.erase(it);
            else { loaded.insert(it->first); ++it; }
        }
        // The map visits coarse levels first. Limit synchronous archive and
        // GPU work following camera changes; resident parents cover the wait.
        constexpr unsigned uploadsPerFrame = 2;
        unsigned uploads = 0;
        for (const auto& [key, texture] : wanted) {
            if (!texture || loaded.count(key)) continue;
            if (uploads == uploadsPerFrame) {
                pending = true;
                break;
            }
            auto tile = UploadTile(cloudLayer.Load(key,*texture,radius));
            resident.emplace(key,std::move(tile));
            loaded.insert(key);
            ++uploads;
        }
        const auto cut = CloudLayer::DrawList(wanted,loaded);
        for (auto& [key,tile] : resident) tile.visible = cut.count(key) != 0;
        return !cut.empty();
    }

    void CloudInterval(const SceneUniform& object, const EarthView& earth, int interval)
    {
        const double radius = cloudLayer.Radius(earth.radius);
        const double distance = std::sqrt(Dot(earth.camera.origin,earth.camera.origin));
        const auto eye = DirectionIn(earth.camera,Scale(earth.camera.origin,1/radius));
        Color eyeLocal;
        for (unsigned i = 0; i < 3; ++i) {
            const float* col = object.projection + 4*i;
            eyeLocal[i] = float(eye.x*col[0]/earth.horizontal + eye.y*col[1]/earth.vertical + eye.z*col[3]);
        }
        eyeLocal[3] = float((distance-radius)*(distance+radius)/(radius*radius));
        Constants(29,eyeLocal);
        Constants(30,{float(1/radius),float(interval),0,0});
    }

    void SetOrbitalView(const EarthView& view, bool sky = false) {
        auto parameters = view.orbital.parameters;
        parameters[2] = float((cloudLayer.Radius(view.radius)-view.radius)*.001);
        gpu->SetPixelShaderConstantF(104,parameters.data(),1);
        if (!parameters[0] && !sky) return;
        const auto vector = [](const VECTOR3& v, double scale, float w=0.f) -> Color {
            return {float(scale*v.x),float(scale*v.y),float(scale*v.z),w};
        };
        const Color block[]{vector(view.camera.origin,.001,float(view.radius*.001)),vector(view.sun,1),
            view.orbital.haze,view.orbital.fog,parameters,
            vector(view.camera.axes[0],1/view.horizontal),vector(view.camera.axes[1],1/view.vertical),
            vector(view.camera.axes[2],1)};
        gpu->SetPixelShaderConstantF(100,block[0].data(),8);
    }

    void DrawSky(const EarthView& view,int width,int height) {
        const bool daytime = view.orbital.dayBase[3]>0;
        if (!daytime && (view.orbital.parameters[0]<=0 || view.orbital.haze[3]<=0)) return;
        SetOrbitalView(view,true);
        Use(daytime ? daySky : orbitSky);
        if (daytime) {
            gpu->SetPixelShaderConstantF(109,view.orbital.dayBase.data(),1);
            gpu->SetPixelShaderConstantF(110,view.orbital.dayHaze.data(),1);
        }
        const Color center{-1.f/width,1.f/height,0,0};
        gpu->SetVertexShaderConstantF(108,center.data(),1);
        const Vertex triangle[]{{{-1,-1,0},{},{}},{{3,-1,0},{},{}},{{-1,3,0},{},{}}};
        gpu->SetRenderState(D3DRS_ZWRITEENABLE,FALSE);
        gpu->SetRenderState(D3DRS_ALPHABLENDENABLE,TRUE);
        Check(gpu->DrawPrimitiveUP(D3DPT_TRIANGLELIST,1,triangle,sizeof(Vertex)),"Draw orbital atmosphere");
        gpu->SetRenderState(D3DRS_ZWRITEENABLE,TRUE);
        gpu->SetRenderState(D3DRS_ALPHABLENDENABLE,FALSE);
    }

    void DrawCloudFace(Tiles& resident, const EarthView& view, float side)
    {
        gpu->SetRenderState(D3DRS_CULLMODE,D3DCULL_NONE);
        SetOrbitalView(view);
        Constants(30,{0,0,side,0});
        Use(clouds);
        Constants(16, white);
        Constants(17, white);
        gpu->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
        gpu->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
        DrawTiles(resident, view);
    }

    // Scene::RenderShadowMap fits the focus vessel to a sun-facing orthographic
    // view and chooses a map resolution from its apparent size. Keep the map in
    // vessel coordinates so translating the ship or the camera needs no redraw.
    void PrepareVesselShadow(const std::vector<VesselDraw>& visible, const EarthView& earth, unsigned height)
    {
        const auto focus = oapiGetFocusObject();
        const auto draw = std::find_if(visible.begin(), visible.end(), [focus](const VesselDraw& v) {
            return v.handle == focus;
        });
        if (vesselShadowMode <= 0 || (oapiCameraInternal() && oapiCockpitMode() == COCKPIT_VIRTUAL) ||
            draw == visible.end() || ships.at(focus).radius <= 0) {
            shadowedVessel = nullptr;
            return;
        }
        const auto& ship = ships.at(focus);
        const auto& u = draw->uniform;
        const VECTOR3 eye{u.eye[0], u.eye[1], u.eye[2]};
        const auto offset = Subtract(eye, ship.center);
        const double distance = std::sqrt(Dot(offset, offset));
        const double pixels = height * earth.vertical * ship.radius / std::max(1., distance);
        if (pixels <= 1e-3) {
            shadowedVessel = nullptr;
            return;
        }
        const int lod = std::clamp(int(std::round(std::log2(maxVesselMapSize / (1.5 * pixels)))), 0, 4);
        const unsigned size = maxVesselMapSize >> lod;
        const VECTOR3 light{u.light[0], u.light[1], u.light[2]};
        const auto worldUp = DirectionIn(ObjectFrame(focus), {0,1,0});
        auto side = crossp(worldUp, light);
        if (Dot(side,side) < 1e-12)
            side = crossp(std::abs(light.x) < 0.9 ? VECTOR3{1,0,0} : VECTOR3{0,1,0}, light);
        side = Scale(side, 1.0 / std::sqrt(Dot(side,side)));
        const auto vertical = crossp(light,side);
        const double depth = 2 * ship.radius + 10;
        const VECTOR3 axes[]{Scale(side,1 / ship.radius), Scale(vertical, -1 / ship.radius), Scale(light, -1 / depth)};
        std::array<float,16> projection{};
        for (int i = 0; i < 3; ++i) {
            for (int row = 0; row < 3; ++row)
                projection[row * 4 + i] = receiverProjection[row * 4 + i] = float(axes[i].data[row]);
            const double origin = i == 2 ? 0.5 : 0;
            projection[12+i] = float(origin - Dot(ship.center,axes[i]));
            receiverProjection[12+i] = float(origin + Dot(offset,axes[i]));
        }
        projection[15] = receiverProjection[15] = 1;
        if (focus == shadowedVessel && size == vesselMapSize && projection == cachedLightProjection) return;
        gpu->SetTexture(4,nullptr);
        if (size != vesselMapSize) {
            IDirect3DTexture9* tex = nullptr;
            Check(gpu->CreateTexture(size,size,1,D3DUSAGE_RENDERTARGET,D3DFMT_R32F,D3DPOOL_DEFAULT,
                &tex,nullptr), "Create vessel shadow texture");
            vesselMap.reset(tex);
            IDirect3DSurface9* ds = nullptr;
            Check(gpu->CreateDepthStencilSurface(size,size,D3DFMT_D24S8,D3DMULTISAMPLE_NONE,
                0,TRUE,&ds,nullptr), "Create vessel shadow depth buffer");
            vesselMapDepth.reset(ds);
            vesselMapSize = size;
        }
        IDirect3DSurface9* raw = nullptr;
        Check(gpu->GetRenderTarget(0,&raw), "Get scene color target");
        Com<IDirect3DSurface9> back(raw);
        Check(gpu->GetDepthStencilSurface(&raw), "Get scene depth buffer");
        Com<IDirect3DSurface9> sceneDepth(raw);
        Check(vesselMap->GetSurfaceLevel(0,&raw), "Get vessel shadow surface");
        Com<IDirect3DSurface9> target(raw);
        Check(gpu->SetRenderTarget(0,target.get()), "Bind vessel shadow texture");
        Check(gpu->SetDepthStencilSurface(vesselMapDepth.get()), "Bind vessel shadow depth buffer");
        Check(gpu->Clear(0,nullptr,D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER,0,1,0), "Clear vessel shadow map");
        gpu->SetRenderState(D3DRS_ZFUNC,D3DCMP_LESSEQUAL);
        gpu->SetRenderState(D3DRS_CULLMODE,D3DCULL_NONE);
        gpu->SetSamplerState(0,D3DSAMP_ADDRESSU,D3DTADDRESS_WRAP);
        gpu->SetSamplerState(0,D3DSAMP_ADDRESSV,D3DTADDRESS_WRAP);
        SetMinification(meshAnisotropy);
        Use(vesselDepth);
        gpu->SetVertexShaderConstantF(0,identity,4);
        gpu->SetVertexShaderConstantF(48,projection.data(),4);
        BindVertexData(ship.mesh,ship.mesh.vertices.get());
        for (const auto& group : ship.mesh.groups) {
            if (!group.castsShadow || !group.indexCount) continue;
            BindGroup(ship.mesh,group);
            Check(gpu->DrawIndexedPrimitive(D3DPT_TRIANGLELIST,0,0,ship.mesh.vertexCount,group.firstIndex,
                group.indexCount / 3), "Draw vessel shadow caster");
        }
        SetMinification(anisotropy);
        Check(gpu->SetRenderTarget(0,back.get()), "Restore scene color target");
        Check(gpu->SetDepthStencilSurface(sceneDepth.get()), "Restore scene depth buffer");
        gpu->SetRenderState(D3DRS_ZFUNC,D3DCMP_GREATEREQUAL);
        gpu->SetSamplerState(0,D3DSAMP_ADDRESSU,D3DTADDRESS_CLAMP);
        gpu->SetSamplerState(0,D3DSAMP_ADDRESSV,D3DTADDRESS_CLAMP);
        shadowParameters = {float(2*ship.radius/size), 1.f/size, 0, float(1/depth)};
        cachedLightProjection = projection;
        shadowedVessel = focus;
    }

    void SetMinification(DWORD taps)
    {
        gpu->SetSamplerState(0, D3DSAMP_MINFILTER, taps > 1 ? D3DTEXF_ANISOTROPIC : D3DTEXF_LINEAR);
        gpu->SetSamplerState(0, D3DSAMP_MAXANISOTROPY, taps);
    }

    void DrawShadowCasters(bool includeBases = true)
    {
        for (auto& [id, ship] : ships) {
            if (!ship.shadow) continue;
            BindVertexData(ship.mesh, ship.shadow.get());
            for (const auto& group : ship.mesh.groups) {
                if (!group.castsShadow || !group.indexCount) continue;
                BindGroup(ship.mesh, group);
                Check(gpu->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0, ship.mesh.vertexCount,
                    group.firstIndex, group.indexCount / 3), "Draw projected vessel shadow");
            }
        }
        if (!includeBases) return;
        for (auto& [index, entry] : bases) {
            if (!entry.shadow || !entry.castsShadows) continue;
            BindVertexData(entry.mesh, entry.shadow.get());
            for (const auto& group : entry.mesh.groups) {
                if (group.pass != DrawPass::Opaque || !group.castsShadow || !group.indexCount) continue;
                BindGroup(entry.mesh, group);
                Check(gpu->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0, entry.mesh.vertexCount,
                    group.firstIndex, group.indexCount / 3), "Draw projected base shadow");
            }
        }
    }

    void DrawReflectedShadows(const EarthView& view, const SceneFrame& anchor)
    {
        // RenderStencilShadows composites each covered texel exactly once.
        const double opacity = groundShadowOpacity * std::clamp((Dot(view.sun,anchor.axes[1]) - .07) * 25., 0., 1.);
        if (terrainShadowing <= 0 || opacity <= 0) return;
        SceneUniform ground{};
        const auto eye = anchor.ToLocal(view.camera.origin);
        for (unsigned i = 0; i < 3; ++i) {
            const auto axis = anchor.axes[i];
            ground.eye[i] = float(eye.data[i]);
            ground.projection[4*i] = float(Dot(axis, view.camera.axes[0]));
            ground.projection[4*i+1] = float(Dot(axis, view.camera.axes[1]));
            ground.projection[4*i+3] = float(Dot(axis, view.camera.axes[2]));
        }
        ground.projection[14] = .25f;
        Use(reflectionShadow);
        Camera(ground);
        Constants(13, {float(opacity),0,0,0});
        gpu->SetRenderState(D3DRS_CULLMODE,D3DCULL_CCW);
        gpu->SetRenderState(D3DRS_ZENABLE,FALSE);
        gpu->SetRenderState(D3DRS_ZWRITEENABLE,FALSE);
        gpu->SetRenderState(D3DRS_ALPHABLENDENABLE,TRUE);
        gpu->SetRenderState(D3DRS_SRCBLEND,D3DBLEND_SRCALPHA);
        gpu->SetRenderState(D3DRS_DESTBLEND,D3DBLEND_INVSRCALPHA);
        gpu->SetRenderState(D3DRS_STENCILENABLE,TRUE);
        gpu->SetRenderState(D3DRS_STENCILFUNC,D3DCMP_NOTEQUAL);
        gpu->SetRenderState(D3DRS_STENCILREF,1);
        gpu->SetRenderState(D3DRS_STENCILMASK,1);
        gpu->SetRenderState(D3DRS_STENCILWRITEMASK,1);
        gpu->SetRenderState(D3DRS_STENCILPASS,D3DSTENCILOP_REPLACE);
        gpu->SetSamplerState(0,D3DSAMP_ADDRESSU,D3DTADDRESS_WRAP);
        gpu->SetSamplerState(0,D3DSAMP_ADDRESSV,D3DTADDRESS_WRAP);
        DrawShadowCasters(false);
        gpu->SetRenderState(D3DRS_STENCILENABLE,FALSE);
    }

    bool PrepareProjectedShadows(const SceneUniform& ground)
    {
        gpu->SetTexture(3, blackTexture.get());
        if (terrainShadowing <= 0 || groundShadowOpacity <= 0.f) return false;
        const bool baseSunlit = ground.light[1] >= 0.07f;
        bool hasCasters = std::any_of(ships.begin(), ships.end(), [](const auto& entry) { return bool(entry.second.shadow); });
        if (baseSunlit) {
            const float rx = ground.light[0] / ground.light[1], rz = ground.light[2] / ground.light[1];
            for (auto& [index, entry] : bases) {
                if (!entry.castsShadows || entry.vertices.empty()) continue;
                const bool moved = !entry.shadowValid ||
                    std::abs(ground.light[0] - entry.sunX) + std::abs(ground.light[1] - entry.sunY) + std::abs(ground.light[2] - entry.sunZ) > 0.001f;
                if (moved) {
                    std::vector<Vertex> projected = entry.vertices;
                    for (auto& v : projected) {
                        const float h = std::max(0.0f, v.position[1] - entry.groundY);
                        v.position[0] -= h * rx;
                        v.position[2] -= h * rz;
                        v.position[1] = entry.groundY + 0.025f;
                    }
                    if (entry.shadow) Upload(entry.shadow.get(), projected);
                    else entry.shadow = Vertices(projected);
                    entry.sunX = ground.light[0]; entry.sunY = ground.light[1]; entry.sunZ = ground.light[2];
                    entry.shadowValid = true;
                }
                hasCasters |= bool(entry.shadow);
            }
        }
        if (!hasCasters) return false;

        IDirect3DSurface9* raw = nullptr;
        Check(gpu->GetRenderTarget(0, &raw), "Get shadow receiver target");
        Com<IDirect3DSurface9> back(raw);
        D3DSURFACE_DESC desc{};
        Check(back->GetDesc(&desc), "Get shadow target size");
        if (!shadowMask) {
            IDirect3DTexture9* texture = nullptr;
            Check(gpu->CreateTexture(desc.Width, desc.Height, 1, D3DUSAGE_RENDERTARGET,
                D3DFMT_R32F, D3DPOOL_DEFAULT, &texture, nullptr), "Create projected shadow depth texture");
            shadowMask.reset(texture);
            if (desc.MultiSampleType != D3DMULTISAMPLE_NONE) {
                IDirect3DSurface9* ds = nullptr;
                Check(gpu->CreateDepthStencilSurface(desc.Width, desc.Height, presentation.AutoDepthStencilFormat,
                    D3DMULTISAMPLE_NONE, 0, TRUE, &ds, nullptr), "Create projected shadow depth buffer");
                shadowMaskDepth.reset(ds);
            }
        }
        Check(shadowMask->GetSurfaceLevel(0, &raw), "Get shadow mask surface");
        Com<IDirect3DSurface9> mask(raw);
        Check(gpu->GetDepthStencilSurface(&raw), "Get scene depth for projected shadows");
        Com<IDirect3DSurface9> sceneDepth(raw);
        Check(gpu->SetRenderTarget(0, mask.get()), "Bind projected shadow target");
        if (shadowMaskDepth) Check(gpu->SetDepthStencilSurface(shadowMaskDepth.get()), "Bind projected shadow depth");
        Check(gpu->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0, 0, 0), "Clear shadow coverage");
        // The depth buffer picks the nearest projected ground
        // point. The RGB target stores its view distance for receiver tests.
        gpu->SetRenderState(D3DRS_CULLMODE, D3DCULL_CCW);
        gpu->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_WRAP);
        gpu->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_WRAP);
        SetMinification(meshAnisotropy);
        Use(shadow);
        Camera(ground);
        Constants(13, white);
        DrawShadowCasters(baseSunlit);
        SetMinification(anisotropy);
        Check(gpu->SetRenderTarget(0, back.get()), "Restore main render target");
        if (shadowMaskDepth) Check(gpu->SetDepthStencilSurface(sceneDepth.get()), "Restore scene depth");
        else Check(gpu->Clear(0, nullptr, D3DCLEAR_ZBUFFER, 0, 0, 0), "Clear projected depths");
        gpu->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
        gpu->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
        gpu->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
        gpu->SetSamplerState(3, D3DSAMP_MINFILTER, D3DTEXF_POINT);
        gpu->SetSamplerState(3, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
        gpu->SetSamplerState(3, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
        gpu->SetSamplerState(3, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
        const Color viewport{1.f / desc.Width, 1.f / desc.Height, 0.f, 1.f - std::clamp(groundShadowOpacity, 0.f, 1.f)};
        gpu->SetPixelShaderConstantF(28, viewport.data(), 1);
        gpu->SetTexture(3, shadowMask.get());
        return true;
    }

    void DrawEnvironmentSky(EnvironmentSky& sky, unsigned face, const EarthView& view)
    {
        if (!terrainProfile) return;
        constexpr unsigned cells = 12;
        static const auto indices = [] {
            std::array<WORD,cells*cells*6> result{};
            for (unsigned y = 0; y < cells; ++y) {
                for (unsigned x = 0; x < cells; ++x) {
                    const auto i = WORD(y*(cells+1)+x);
                    const WORD corners[] = {i, WORD(i+1), WORD(i+cells+1), WORD(i+1), WORD(i+cells+2), WORD(i+cells+1)};
                    std::copy_n(corners,6,result.begin()+(y*cells+x)*6);
                }
            }
            return result;
        }();
        const auto zenith = Scale(view.camera.origin,1./std::max(1.,view.radius+view.altitude));
        // Terrain can change every frame in flight. Reuse the sky while the Sun
        // and local vertical move less than a fraction of one cubemap texel.
        if (Dot(zenith,sky.zenith) < .9999999 || Dot(view.sun,sky.sun) < .9999999 ||
            std::abs(view.altitude-sky.altitude) > std::max(25.,std::abs(view.altitude)*.005)) {
            for (auto& grid : sky.faces) grid.clear();
            sky.zenith = zenith;
            sky.sun = view.sun;
            sky.altitude = view.altitude;
        }
        auto& vertices = sky.faces[face];
        if (vertices.empty()) {
            vertices.reserve((cells+1)*(cells+1));
            const auto air = terrainProfile->Uniforms(view.altitude,minimumRadius,atmosphere[2]);
            const Vector eye(view.camera.origin.x,view.camera.origin.y,view.camera.origin.z);
            const Vector sun(view.sun.x,view.sun.y,view.sun.z);
            const double maxAltitude = std::max(double(landViewGrid[0]+landViewGrid[1]),cloudLayer.Radius(view.radius)-view.radius);
            const auto byte = [](double v) { return unsigned(std::lround(255.*std::clamp(v,0.,1.))); };
            for (unsigned y = 0; y <= cells; ++y) {
                for (unsigned x = 0; x <= cells; ++x) {
                    const auto d = view.camera.Rotate({2.*x/cells-1., 1.-2.*y/cells, 1.});
                    const Vector dir = Vector(d.x,d.y,d.z)/std::sqrt(Dot(d,d));
                    const auto rgb = ReflectionSky(air,eye,dir,sun,std::max(1.,maxAltitude));
                    vertices.push_back({float(x*environmentSize)/cells-.5f,float(y*environmentSize)/cells-.5f,
                                       0,1,D3DCOLOR_XRGB(byte(rgb.x),byte(rgb.y),byte(rgb.z))});
                }
            }
        }
        gpu->SetVertexShader(nullptr);
        gpu->SetPixelShader(nullptr);
        gpu->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
        gpu->SetRenderState(D3DRS_CULLMODE,D3DCULL_NONE);
        gpu->SetRenderState(D3DRS_ZENABLE,FALSE);
        gpu->SetRenderState(D3DRS_ALPHABLENDENABLE,FALSE);
        gpu->SetTexture(0,nullptr);
        gpu->SetTextureStageState(0,D3DTSS_COLOROP,D3DTOP_SELECTARG1);
        gpu->SetTextureStageState(0,D3DTSS_COLORARG1,D3DTA_DIFFUSE);
        gpu->SetTextureStageState(1,D3DTSS_COLOROP,D3DTOP_DISABLE);
        Check(gpu->DrawIndexedPrimitiveUP(D3DPT_TRIANGLELIST,0,vertices.size(),indices.size()/3,indices.data(),
            D3DFMT_INDEX16,vertices.data(),sizeof(EnvironmentSky::Vertex)), "Draw reflected atmosphere");
    }

    void UpdateEnvironment(Ship& ship, const VECTOR3& origin, const EarthView& earth)
    {
        if (!ship.reflective || !environmentMode) return;
        if (ship.face == 6) {
            const auto delta = Subtract(origin,ship.environmentOrigin);
            if (ship.environment && !ship.pendingClouds && ship.environmentRevision == environmentRevision &&
                std::abs(cloudLayer.Rotation()-ship.cloudRotation) < 1e-6 &&
                Dot(delta,delta) < .25 && Dot(earth.sun,ship.environmentSun) > .9999999) return;
            ship.face = 0;
            ship.cloudRotation = cloudLayer.Rotation();
            ship.environmentOrigin = origin;
            ship.environmentSun = earth.sun;
            ship.environmentRevision = environmentRevision;
        }
        if (!ship.environment) {
            IDirect3DCubeTexture9* cube = nullptr;
            if (FAILED(gpu->CreateCubeTexture(environmentSize,0,D3DUSAGE_RENDERTARGET | D3DUSAGE_AUTOGENMIPMAP,
                    D3DFMT_A8R8G8B8,D3DPOOL_DEFAULT,&cube,nullptr))) {
                environmentMode = 0;
                SceneLog("Environment reflections disabled: cubemap render targets unavailable");
                return;
            }
            ship.environment.reset(cube);
            ship.environment->SetAutoGenFilterType(D3DTEXF_LINEAR);
        }
        if (!environmentDepth) {
            IDirect3DSurface9* depth = nullptr;
            if (FAILED(gpu->CreateDepthStencilSurface(environmentSize,environmentSize,D3DFMT_D24S8,
                    D3DMULTISAMPLE_NONE,0,TRUE,&depth,nullptr)) &&
                FAILED(gpu->CreateDepthStencilSurface(environmentSize,environmentSize,orbitalDepthFormat,
                    D3DMULTISAMPLE_NONE,0,TRUE,&depth,nullptr))) {
                environmentMode = 0;
                SceneLog("Environment reflections disabled: cubemap depth buffer unavailable");
                return;
            }
            environmentDepth.reset(depth);
        }
        IDirect3DSurface9 *target=nullptr, *depth=nullptr;
        IDirect3DStateBlock9* state=nullptr;
        Check(gpu->GetRenderTarget(0,&target),"Get scene target");
        Com<IDirect3DSurface9> oldTarget(target);
        Check(gpu->GetDepthStencilSurface(&depth),"Get scene depth");
        Com<IDirect3DSurface9> oldDepth(depth);
        D3DVIEWPORT9 viewport{};
        gpu->GetViewport(&viewport);
        Check(gpu->CreateStateBlock(D3DSBT_ALL,&state),"Save scene state for reflections");
        Com<IDirect3DStateBlock9> oldState(state);
        gpu->SetTexture(EnvironmentSampler,nullptr);
        gpu->SetDepthStencilSurface(nullptr);
        constexpr VECTOR3 forward[] = {{1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1}};
        constexpr VECTOR3 up[] = {{0,1,0},{0,1,0},{0,0,-1},{0,0,1},{0,1,0},{0,1,0}};
        EarthView view = earth;
        view.horizontal = view.vertical = 1.;
        view.camera.origin = ship.environmentOrigin;
        view.sun = ship.environmentSun;
        const double cr = std::sqrt(Dot(view.camera.origin,view.camera.origin));
        view.altitude = cr-view.radius;
        view.ground.origin = Scale(view.camera.origin,view.radius/std::max(1.,cr));
        if (ship.face == 0) {
            const auto wanted = cloudLayer.Visible(cloudLayer.RotatedView(view,ship.cloudRotation), environmentSize, true);
            PrepareClouds(ship.reflectedClouds, wanted, view.radius, ship.pendingClouds);
        }
        for (int count=0; count<environmentFaces && ship.face<6; ++count, ++ship.face) {
            IDirect3DSurface9* face = nullptr;
            Check(ship.environment->GetCubeMapSurface(D3DCUBEMAP_FACES(ship.face),0,&face),"Get environment face");
            Com<IDirect3DSurface9> surface(face);
            Check(gpu->SetRenderTarget(0,face),"Set environment target");
            Check(gpu->SetDepthStencilSurface(environmentDepth.get()),"Set environment depth");
            Check(gpu->Clear(0,nullptr,D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL,
                terrainProfile ? D3DCOLOR_XRGB(0,0,0) : SkyBackground(view, skyTint, skyScaleAlt),0,0),"Clear environment face");
            view.camera.axes = {crossp(up[ship.face],forward[ship.face]),up[ship.face],forward[ship.face]};
            DrawEnvironmentSky(ship.sky,ship.face,view);
            DrawReflectionTerrain(view);
            const auto cloudsView = cloudLayer.RotatedView(view,ship.cloudRotation);
            gpu->SetRenderState(D3DRS_ALPHABLENDENABLE,TRUE);
            gpu->SetRenderState(D3DRS_ZWRITEENABLE,FALSE);
            DrawCloudFace(ship.reflectedClouds,cloudsView,-1);
            DrawReflectedShadows(view,earth.ground);
            gpu->SetRenderState(D3DRS_ZENABLE,TRUE);
            DrawCloudFace(ship.reflectedClouds,cloudsView,1);
        }
        gpu->SetDepthStencilSurface(nullptr);
        Check(gpu->SetRenderTarget(0,oldTarget.get()),"Restore scene target");
        Check(gpu->SetDepthStencilSurface(oldDepth.get()),"Restore scene depth");
        if (ship.face == 6) {
            ship.environment->GenerateMipSubLevels();
            ship.environmentReady = true;
        }
        Check(oldState->Apply(),"Restore D3D9 scene state");
        gpu->SetViewport(&viewport);
    }

    void BindEnvironment(const Ship& ship, OBJHANDLE vessel, const SceneFrame& planet)
    {
        gpu->SetTexture(EnvironmentSampler,environmentMode && ship.environmentReady ? ship.environment.get() : nullptr);
        if (!environmentMode || !ship.environmentReady) {
            gpu->SetPixelShaderConstantF(54,black.data(),1);
            return;
        }
        MATRIX3 rotation;
        oapiGetRotationMatrix(vessel,&rotation);
        const auto axes = Axes(rotation);
        for (unsigned i=0; i<3; ++i) {
            const auto axis = DirectionIn(planet,axes[i]);
            const Color basis{float(axis.x),float(axis.y),float(axis.z),1};
            gpu->SetPixelShaderConstantF(54+i,basis.data(),1);
        }
        gpu->SetSamplerState(EnvironmentSampler,D3DSAMP_MINFILTER,D3DTEXF_LINEAR);
        gpu->SetSamplerState(EnvironmentSampler,D3DSAMP_MAGFILTER,D3DTEXF_LINEAR);
        gpu->SetSamplerState(EnvironmentSampler,D3DSAMP_MIPFILTER,D3DTEXF_LINEAR);
    }

    void DrawCelestialOverlays(const CelestialFrame& celestial, const EarthView& earth)
    {
        if (starCount || !celestial.dots.empty()) {
            Use(stars);
            gpu->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
            gpu->SetRenderState(D3DRS_ZENABLE, TRUE);
            gpu->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
            gpu->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
            gpu->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
            gpu->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ONE);
            gpu->SetVertexShaderConstantF(4, celestial.directionUniform.projection, 4);
            if (starCount && starVertices) {
                const float pointSize = 1.5f;
                const Color opts{celestial.skyBrightness, pointSize, 0.f, 0.f};
                gpu->SetVertexShaderConstantF(15, opts.data(), 1);
                gpu->SetRenderState(D3DRS_POINTSIZE, *reinterpret_cast<const DWORD*>(&pointSize));
                Check(gpu->SetStreamSource(0, starVertices.get(), 0, sizeof(Vertex)), "Bind D3D9 stars");
                Check(gpu->DrawPrimitive(D3DPT_POINTLIST, 0, starCount), "Draw D3D9 stars");
            }
            if (!celestial.dots.empty()) {
                const float pointSize = 2.5f;
                const Color opts{celestial.skyBrightness, pointSize, 0.f, 0.f};
                gpu->SetVertexShaderConstantF(15, opts.data(), 1);
                gpu->SetRenderState(D3DRS_POINTSIZE, *reinterpret_cast<const DWORD*>(&pointSize));
                Check(gpu->DrawPrimitiveUP(D3DPT_POINTLIST, unsigned(celestial.dots.size()),
                    celestial.dots.data(), sizeof(Vertex)), "Draw D3D9 planet dots");
            }
        }
        if (!celestial.suns.empty()) {
            Use(plumes);
            const float projection[4]{float(earth.horizontal), float(earth.vertical), 0.f, 0.f};
            gpu->SetVertexShaderConstantF(40, projection, 1);
            gpu->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
            gpu->SetRenderState(D3DRS_ZENABLE, TRUE);
            gpu->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
            gpu->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
            gpu->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
            gpu->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ONE);
            gpu->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
            gpu->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
            for (const auto& sb : celestial.suns) {
                if (!sb.texture) continue;
                gpu->SetTexture(0, PanelTexture(sb.texture));
                Check(gpu->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 2, sb.vertices.data(), sizeof(Vertex)), "Draw D3D9 Sun");
            }
        }
        if (!celestial.rings.empty()) {
            Use(rings);
            gpu->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
            gpu->SetRenderState(D3DRS_ZENABLE, TRUE);
            gpu->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
            gpu->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
            gpu->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
            gpu->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
            gpu->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
            gpu->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
            const Color amb{celestial.globalAmbient, 0.f, 0.f, 0.f};
            gpu->SetPixelShaderConstantF(18, amb.data(), 1);
            for (const auto& r : celestial.rings) {
                const auto it = planetaryRings.find(r.handle);
                if (it == planetaryRings.end() || !it->second.vertices || it->second.groups.empty()) continue;
                Camera(r.uniform);
                BindVertexData(it->second, it->second.vertices.get());
                const auto& group = it->second.groups.front();
                auto* texture = it->second.textures.at(group.textureIndex).get();
                gpu->SetTexture(0, texture ? texture : whiteTexture.get());
                Check(gpu->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0, it->second.vertexCount,
                    group.firstIndex, group.indexCount / 3), "Draw D3D9 planetary ring");
            }
        }
        gpu->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
        gpu->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
        gpu->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
    }

    void DrawWorld(const std::vector<VesselDraw>& visibleShips, const SceneUniform& ground,
        const EarthView& earth, unsigned height, const CelestialFrame& celestial)
    {
        const Color reflectionOptions{float(environmentMode > 0),float(enableGlass > 0),0,0};
        gpu->SetPixelShaderConstantF(57,reflectionOptions.data(),1);
        const auto planetFrame = ObjectFrame(planetBody);
        for (const auto& draw : visibleShips) {
            VECTOR3 position;
            oapiGetGlobalPos(draw.handle,&position);
            UpdateEnvironment(ships.at(draw.handle),planetFrame.ToLocal(position),earth);
        }
        if (!celestial.legacyBodies.empty()) {
            Use(vessel);
            gpu->SetRenderState(D3DRS_ZENABLE, TRUE);
            gpu->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
            gpu->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
            gpu->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
            gpu->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
            gpu->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
            Constants(11, white);
            Constants(12, black);
            Constants(9, white);
            Constants(10, {celestial.globalAmbient, celestial.globalAmbient, celestial.globalAmbient, 1.f});
            gpu->SetPixelShaderConstantF(52, black.data(), 1);
            gpu->SetPixelShaderConstantF(54, black.data(), 1);
            bool anyCloud = false;
            for (const auto& body : celestial.legacyBodies) {
                if (body.isCloud) { anyCloud = true; continue; }
                const auto it = legacyBodies.find(body.handle);
                if (it == legacyBodies.end()) continue;
                Camera(body.uniform);
                BindLights(body.uniform, false);
                Draw(it->second, DrawPass::Opaque);
            }
            if (anyCloud) {
                gpu->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
                gpu->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
                gpu->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
                gpu->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
                for (const auto& body : celestial.legacyBodies) {
                    if (!body.isCloud) continue;
                    const auto it = legacyClouds.find(body.handle);
                    if (it == legacyClouds.end()) continue;
                    Camera(body.uniform);
                    BindLights(body.uniform, false);
                    Draw(it->second, DrawPass::Translucent);
                }
                gpu->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
                gpu->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
            }
        }
        Camera(ground);
        BindLights(ground, true);
        gpu->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
        // Base imagery and runway markings are ground decals in draw order.
        gpu->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
        Use(base);
        for (auto& [index, entry] : bases) Draw(entry.mesh, DrawPass::BaseTile);
        // Pavement follows the terrain. Pull it toward the eye by one pixel's
        // depth slope in reverse Z, keeping real terrain occluders depth-tested.
        constexpr float pavementSlope = 1.0f;
        DWORD slopeBits;
        std::memcpy(&slopeBits, &pavementSlope, sizeof(slopeBits));
        gpu->SetRenderState(D3DRS_SLOPESCALEDEPTHBIAS, slopeBits);
        for (auto& [index, entry] : bases) Draw(entry.mesh, DrawPass::Pavement);
        gpu->SetRenderState(D3DRS_SLOPESCALEDEPTHBIAS, 0);
        gpu->SetTexture(4,vesselMap.get());
        gpu->SetSamplerState(4,D3DSAMP_MINFILTER,D3DTEXF_POINT);
        gpu->SetSamplerState(4,D3DSAMP_MAGFILTER,D3DTEXF_POINT);
        gpu->SetSamplerState(4,D3DSAMP_ADDRESSU,D3DTADDRESS_CLAMP);
        gpu->SetSamplerState(4,D3DSAMP_ADDRESSV,D3DTADDRESS_CLAMP);
        gpu->SetVertexShaderConstantF(48,receiverProjection.data(),4);
        const auto drawObjects = [&](DrawPass pass, int interval) {
            const bool split = interval >= 0;
            Use(split ? vesselCloud : vessel);
            gpu->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_WRAP);
            gpu->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_WRAP);
            gpu->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
            gpu->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
            gpu->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
            gpu->SetRenderState(D3DRS_ZWRITEENABLE, pass == DrawPass::Opaque);
            gpu->SetRenderState(D3DRS_CULLMODE,D3DCULL_CCW);
            gpu->SetPixelShaderConstantF(52,black.data(),1);
            GroundLight(earth);
            Camera(ground);
            BindLights(ground, true);
            if (split) CloudInterval(ground,earth,interval);
            for (auto& [index, entry] : bases) Draw(entry.mesh, pass);
            SetMinification(meshAnisotropy);
            for (const auto& draw : visibleShips) {
                gpu->SetPixelShaderConstantF(52,draw.handle == shadowedVessel ? shadowParameters.data() : black.data(),1);
                BindEnvironment(ships.at(draw.handle), draw.handle, planetFrame);
                VesselLight(draw.handle);
                Camera(draw.uniform);
                BindLights(draw.uniform, true, oapiCameraInternal() && draw.handle == oapiGetFocusObject());
                if (split) CloudInterval(draw.uniform,earth,interval);
                Draw(ships.at(draw.handle).mesh, pass);
            }
            SetMinification(anisotropy);
        };
        drawObjects(DrawPass::Opaque,-1);
        DrawCelestialOverlays(celestial, earth);
        const auto view = cloudLayer.RotatedView(earth);
        bool pending = false;
        if (PrepareClouds(cloudTiles, cloudLayer.Visible(view,height), view.radius, pending)) {
            drawObjects(DrawPass::Translucent,2);
            DrawCloudFace(cloudTiles,view,-1); // ray leaves the shell
            drawObjects(DrawPass::Translucent,1);
            DrawCloudFace(cloudTiles,view,1);  // ray enters the shell
            drawObjects(DrawPass::Translucent,0);
        } else {
            drawObjects(DrawPass::Translucent,-1);
        }
        gpu->SetRenderState(D3DRS_CULLMODE,D3DCULL_NONE);
    }

    IDirect3DTexture9* PanelTexture(const TextureData* source)
    {
        if (!source || !source->width || !source->height) return nullptr;
        auto& image = panelTextures[source];
        if (!image.texture) {
            image.texture = Texture(*source);
            image.revision = source->revision;
        } else if (image.revision != source->revision) {
            D3DSURFACE_DESC desc{};
            if (SUCCEEDED(image.texture->GetLevelDesc(0, &desc)) &&
                desc.Width == source->width && desc.Height == source->height &&
                desc.Format == Format(*source) && image.texture->GetLevelCount() == source->levels) {
                WriteTexture(image.texture.get(), *source);
            } else {
                image.texture = Texture(*source);
            }
            image.revision = source->revision;
        }
        return image.texture.get();
    }

#ifdef ORBITER_DXVK_IMGUI
    bool guiReady = false;
    bool guiPending = false;
    std::vector<Com<IDirect3DTexture9>> guiTextures;
#endif

    void DrawPanel(const std::vector<PanelVertex>& vertices2D, const std::vector<PanelBatch>& batches,
        const TextureData* blank, unsigned w, unsigned h)
    {
        if (batches.empty()) return;
        Use(panel);
        gpu->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
        gpu->SetRenderState(D3DRS_ZENABLE, FALSE);
        gpu->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
        gpu->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
        gpu->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
        gpu->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
        gpu->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
        gpu->SetVertexShaderConstantF(0, identity, 4);
        const float viewport[]{2.f/w,0,0,0, 0,-2.f/h,0,0, 0,0,1,0, -1.f-1.f/w,1.f+1.f/h,0,1};
        gpu->SetVertexShaderConstantF(4, viewport, 4);
        std::vector<Vertex> vertices;
        vertices.reserve(vertices2D.size());
        for (auto& v : vertices2D) vertices.push_back({{v.x,v.y,0}, {0,0,1}, {v.u,v.v}});
        for (const auto& batch : batches) {
            auto* texture = batch.image == blank ? whiteTexture.get() : PanelTexture(batch.image);
            Constants(13, {batch.alpha,0,0,0});
            gpu->SetTexture(0, texture);
            gpu->SetRenderState(D3DRS_DESTBLEND, batch.additive ? D3DBLEND_ONE : D3DBLEND_INVSRCALPHA);
            Check(gpu->DrawPrimitiveUP(D3DPT_TRIANGLELIST, batch.count / 3, vertices.data()+batch.first,
                sizeof(Vertex)), "Draw instrument panel");
        }
        gpu->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
        gpu->SetRenderState(D3DRS_ZENABLE, TRUE);
        gpu->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
    }

    void Capture(const std::filesystem::path& filename)
    {
        IDirect3DSurface9* raw = nullptr;
        Check(gpu->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &raw), "Get D3D9 back buffer");
        Com<IDirect3DSurface9> back(raw);
        D3DSURFACE_DESC desc{};
        Check(back->GetDesc(&desc), "Get back buffer dimensions");
        if (desc.MultiSampleType != D3DMULTISAMPLE_NONE) {
            Check(gpu->CreateRenderTarget(desc.Width, desc.Height, desc.Format, D3DMULTISAMPLE_NONE,
                0, FALSE, &raw, nullptr), "Allocate resolved capture surface");
            Com<IDirect3DSurface9> resolved(raw);
            Check(gpu->StretchRect(back.get(), nullptr, resolved.get(), nullptr, D3DTEXF_NONE),
                "Resolve multisampled scene for capture");
            back = std::move(resolved);
        }
        Check(gpu->CreateOffscreenPlainSurface(desc.Width, desc.Height, desc.Format, D3DPOOL_SYSTEMMEM,
            &raw, nullptr), "Allocate capture surface");
        Com<IDirect3DSurface9> readback(raw);
        Check(gpu->GetRenderTargetData(back.get(), readback.get()), "Read back native D3D9 frame");
        D3DLOCKED_RECT lock{};
        Check(readback->LockRect(&lock, nullptr, D3DLOCK_READONLY), "Map capture");
        auto* surface = SDL_CreateSurfaceFrom(desc.Width, desc.Height, SDL_PIXELFORMAT_XRGB8888, lock.pBits, lock.Pitch);
        const bool saved = surface && SDL_SaveBMP(surface, filename.c_str());
        SDL_DestroySurface(surface);
        Check(readback->UnlockRect(), "Unmap capture");
        Require(saved, "Write native D3D9 frame");
    }
};

Scene::Scene() = default;
Scene::~Scene() { Close(); }

void Scene::Open(SDL_Window* window, bool, int)
{
    d3d_ = std::make_unique<Device>(window);
}

void Scene::SetCloudMap(OBJHANDLE, const TextureData&, const std::filesystem::path&, int) {}
void Scene::UpdateCloudDetail(BodyView&) {}

void Scene::SetPlanet(const std::filesystem::path& path, OBJHANDLE earth)
{
    ++d3d_->environmentRevision;
    d3d_->shadowedVessel = nullptr;
    for (auto& [handle, ship] : d3d_->ships) {
        ship.reflectedClouds.clear();
        ship.environmentReady = false;
        ship.face = 6;
        ship.sky = {};
    }
    d3d_->cloudTiles.clear();
    d3d_->cloudLayer = {};
    const auto* body = static_cast<const Planet*>(earth);
    if (!path.empty()) {
        const auto file = path.parent_path() / "Cloud.tree";
        if (*static_cast<const bool*>(body->GetParam(OBJPRM_PLANET_HASCLOUDS)) &&
            std::filesystem::is_regular_file(file)) {
            d3d_->cloudLayer.Open(file, *static_cast<const double*>(body->GetParam(OBJPRM_PLANET_CLOUDALT)),
                *static_cast<const int*>(body->GetParam(OBJPRM_PLANET_CLOUDMAXLEVEL)),
                production::GetNativeRenderContext().configuration->CfgVisualPrm.PlanetMaxLevel,
                static_cast<const double*>(body->GetParam(OBJPRM_PLANET_CLOUDROTATION)));
        }
    }
    d3d_->ConfigurePlanet(*static_cast<Planet*>(earth));
}

void Scene::SetStars(const std::vector<Vertex>& stars)
{
    if (!d3d_) return;
    d3d_->starCount = 0;
    d3d_->starVertices.reset();
    if (stars.empty()) return;
    d3d_->starVertices = d3d_->Vertices(stars);
    d3d_->starCount = unsigned(stars.size());
}

void Scene::SetLegacyBody(OBJHANDLE handle, const SceneMesh& mesh)
{
    if (!d3d_ || mesh.indices.empty()) return;
    d3d_->legacyBodies[handle] = d3d_->Geometry(mesh);
}

void Scene::SetLegacyCloud(OBJHANDLE handle, const SceneMesh& mesh)
{
    if (!d3d_ || mesh.indices.empty()) return;
    d3d_->legacyClouds[handle] = d3d_->Geometry(mesh);
}

void Scene::SetPlanetaryRing(OBJHANDLE handle, const SceneMesh& mesh)
{
    if (!d3d_ || mesh.indices.empty()) return;
    d3d_->planetaryRings[handle] = d3d_->Geometry(mesh);
}

void Scene::RemoveLegacyBody(OBJHANDLE handle) noexcept
{
    if (!d3d_) return;
    d3d_->legacyBodies.erase(handle);
    d3d_->legacyClouds.erase(handle);
    d3d_->planetaryRings.erase(handle);
}

void Scene::SetShip(OBJHANDLE handle, const SceneMesh& mesh)
{
    auto& ship = d3d_->ships[handle];
    if (ship.shadow) ++d3d_->environmentRevision;
    ship = {d3d_->Geometry(mesh, true), {}};
    ship.UpdateBounds(mesh.vertices);
    ship.reflective = std::any_of(mesh.groups.begin(),mesh.groups.end(),[](const Group& group) {
        return group.pbr && (group.reflect[0] > 0 || group.reflect[1] > 0 || group.reflect[2] > 0);
    });
    if (handle == d3d_->shadowedVessel) d3d_->shadowedVessel = nullptr;
}

void Scene::UpdateCockpitTexture(OBJHANDLE handle, unsigned slot, const TextureData& image)
{
    // CPU sketchpads publish level zero; avoid sampling stale smaller levels.
    auto& mesh = d3d_->ships.at(handle).mesh;
    auto& texture = mesh.textures.at(slot);
    D3DSURFACE_DESC desc{};
    if (texture && SUCCEEDED(texture->GetLevelDesc(0, &desc)) && desc.Width == image.width &&
        desc.Height == image.height && desc.Format == Format(image) && texture->GetLevelCount() == image.levels) {
        d3d_->WriteTexture(texture.get(), image);
    } else {
        texture = d3d_->Texture(image);
    }
    mesh.diffuseFilters.at(slot) = {};
}

void Scene::RemoveShip(OBJHANDLE handle) noexcept
{
    const auto ship = d3d_->ships.find(handle);
    if (ship == d3d_->ships.end()) return;
    if (ship->second.shadow) ++d3d_->environmentRevision;
    d3d_->ships.erase(ship);
    if (handle == d3d_->shadowedVessel) d3d_->shadowedVessel = nullptr;
}

void Scene::SetShipPose(OBJHANDLE handle, const std::vector<Vertex>& vertices)
{
    auto& mesh = d3d_->ships.at(handle).mesh;
    if (mesh.vertexCount != vertices.size()) throw std::runtime_error("Unexpected vessel pose size");
    if (mesh.vertices) Upload(mesh.vertices.get(), vertices);
    d3d_->ships.at(handle).UpdateBounds(vertices);
    if (handle == d3d_->shadowedVessel) d3d_->shadowedVessel = nullptr;
}

void Scene::SetShadow(OBJHANDLE handle, const std::vector<Vertex>& vertices)
{
    auto& ship = d3d_->ships.at(handle);
    if (vertices.empty() && !ship.shadow) return;
    ++d3d_->environmentRevision;
    if (vertices.empty()) ship.shadow.reset();
    else if (vertices.size() != ship.mesh.vertexCount) throw std::runtime_error("Unexpected vessel shadow size");
    else if (ship.shadow) Upload(ship.shadow.get(), vertices);
    else ship.shadow = d3d_->Vertices(vertices);
}

void Scene::AddBase(unsigned index, const SceneMesh& mesh, bool shadows)
{
    auto& entry = d3d_->bases[index];
    entry = {};
    entry.mesh = d3d_->Geometry(mesh);
    entry.castsShadows = shadows;
    if (!shadows || mesh.vertices.empty()) return;
    entry.vertices = mesh.vertices;
    float floorY = std::numeric_limits<float>::max();
    bool foundFloor = false;
    for (const auto& group : mesh.groups) {
        if (group.pass != DrawPass::Pavement && group.pass != DrawPass::BaseTile) continue;
        for (unsigned i = 0; i < group.indexCount; ++i) {
            floorY = std::min(floorY, mesh.vertices[mesh.indices[group.firstIndex + i]].position[1]);
            foundFloor = true;
        }
    }
    if (!foundFloor) {
        for (const auto& group : mesh.groups) {
            if (group.pass != DrawPass::Opaque || !group.castsShadow) continue;
            for (unsigned i = 0; i < group.indexCount; ++i) {
                floorY = std::min(floorY, mesh.vertices[mesh.indices[group.firstIndex + i]].position[1]);
                foundFloor = true;
            }
        }
    }
    entry.groundY = foundFloor ? floorY : 0.0f;
}
void Scene::RemoveBase(unsigned index) noexcept { d3d_->bases.erase(index); }

void Scene::StageTile(OBJHANDLE body, const TileKey& key, const TerrainMesh& source)
{
    d3d_->terrainTiles[body][key] = d3d_->UploadTile(source);
    ++d3d_->environmentRevision;
}

void Scene::SelectTiles(OBJHANDLE body, const std::set<TileKey>& visible, const std::set<TileKey>& pending)
{
    if (visible.empty() && pending.empty()) {
        d3d_->terrainTiles.erase(body);
        return;
    }
    auto& tiles = d3d_->terrainTiles[body];
    for (auto it = tiles.begin(); it != tiles.end();) {
        const bool selected = visible.count(it->first) != 0;
        if (selected != it->second.visible) ++d3d_->environmentRevision;
        it->second.visible = selected;
        if (it->second.visible || pending.count(it->first)) ++it;
        else it = tiles.erase(it);
    }
}

#ifdef ORBITER_DXVK_IMGUI
void Scene::InitGui()
{
    if (!ImGui_ImplDX9_Init(d3d_->gpu.get()))
        throw std::runtime_error("Cannot initialize D3D9 cockpit dialogs");
    d3d_->guiReady = true;
}

void Scene::NewGuiFrame()
{
    d3d_->guiTextures.clear();
    ImGui_ImplDX9_NewFrame();
}

void Scene::FinishGui()
{
    ImGui::Render();
    d3d_->guiPending = true;
}

std::uint64_t Scene::GuiTexture(const TextureData* image)
{
    auto* texture = d3d_->PanelTexture(image);
    if (texture) {
        // ImGui retains the ID until presentation, even if the surface is redrawn or released.
        texture->AddRef();
        d3d_->guiTextures.emplace_back(texture);
    }
    return reinterpret_cast<std::uintptr_t>(texture);
}

void Scene::ShutdownGui()
{
    if (!d3d_ || !d3d_->guiReady) return;
    ImGui_ImplDX9_Shutdown();
    d3d_->guiTextures.clear();
    d3d_->guiPending = false;
    d3d_->guiReady = false;
}
#else
void Scene::InitGui() {}
void Scene::NewGuiFrame() {}
void Scene::FinishGui() {}
std::uint64_t Scene::GuiTexture(const TextureData*) { return 0; }
void Scene::ShutdownGui() {}
#endif

void Scene::ForgetPanelTexture(const TextureData* image)
{
    if (d3d_) d3d_->panelTextures.erase(image);
}

void Scene::ClearGround() noexcept
{
    if (!d3d_) return;
    d3d_->bases.clear();
    d3d_->terrainTiles.clear();
    d3d_->cloudTiles.clear();
}

void Scene::ClearMesh() noexcept
{
    if (!d3d_) return;
    ClearGround();
    d3d_->ships.clear();
    d3d_->legacyBodies.clear();
    d3d_->legacyClouds.clear();
    d3d_->planetaryRings.clear();
    d3d_->starVertices.reset();
    d3d_->starCount = 0;
    d3d_->planetBody = nullptr;
    d3d_->shadowedVessel = nullptr;
    d3d_->cloudLayer = {};
    d3d_->terrainProfile.reset();
    BeginPanelFrame();
}

void Scene::Close() noexcept
{
    ShutdownGui();
    ClearMesh();
    d3d_.reset();
}

bool Scene::Present(const std::vector<VesselDraw>& ships, const SceneUniform& ground,
    const EarthView& earth, const std::vector<EarthView>& distant, const std::filesystem::path& sample,
    const CelestialFrame& celestial)
{
    auto& device = *d3d_;
    device.localLights = &localLights_;
    auto* gpu = device.gpu.get();
    int w, h;
    SDL_GetWindowSizeInPixels(device.window, &w, &h);
    if (w <= 0 || h <= 0 || (SDL_GetWindowFlags(device.window) & SDL_WINDOW_MINIMIZED)) return true;
    const auto cooperative = gpu->TestCooperativeLevel();
    if (cooperative == D3DERR_DEVICELOST) return true;
    if (cooperative == D3DERR_DEVICENOTRESET || w != int(device.presentation.BackBufferWidth) ||
        h != int(device.presentation.BackBufferHeight)) {
        auto next = device.presentation;
        next.BackBufferWidth = w;
        next.BackBufferHeight = h;
        gpu->SetTexture(0, nullptr);
        gpu->SetTexture(3, nullptr);
        device.shadowMask.reset();
        device.shadowMaskDepth.reset();
        gpu->SetTexture(4,nullptr);
        device.vesselMap.reset();
        device.vesselMapDepth.reset();
        gpu->SetTexture(EnvironmentSampler,nullptr);
        device.environmentDepth.reset();
        for (auto& [id, ship] : device.ships) {
            ship.environment.reset();
            ship.environmentReady = false;
            ship.face = 6;
        }
        device.vesselMapSize = 0;
        device.shadowedVessel = nullptr;
#ifdef ORBITER_DXVK_IMGUI
        if (device.guiReady) ImGui_ImplDX9_InvalidateDeviceObjects();
#endif
        const auto reset = gpu->Reset(&next);
        if (reset == D3DERR_DEVICELOST) return true;
        Check(reset, "Reset D3D9 swap chain");
        device.presentation = next;
#ifdef ORBITER_DXVK_IMGUI
        if (device.guiReady) ImGui_ImplDX9_CreateDeviceObjects();
#endif
    } else Check(cooperative, "Check D3D9 device");

    const auto start = SDL_GetTicksNS();
    timings_ = {};
    Check(gpu->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, SkyBackground(earth, device.skyTint, device.skyScaleAlt), 0, 0), "Clear native frame");
    Check(gpu->BeginScene(), "Begin native frame");
    gpu->SetVertexDeclaration(device.layout.get());
    gpu->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    gpu->SetRenderState(D3DRS_ZENABLE, TRUE);
    gpu->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
    gpu->SetRenderState(D3DRS_ZFUNC, D3DCMP_GREATEREQUAL);
    gpu->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    gpu->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    gpu->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    device.SetMinification(device.anisotropy);
    gpu->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
    gpu->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_LINEAR);
    gpu->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    gpu->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    // The window can present a panel or an empty frame before OpenWorld.
    if (device.planetBody) {
        device.DrawSky(earth,w,h);
        device.PrepareVesselShadow(ships,earth,h);
        const bool projectedShadows = device.PrepareProjectedShadows(ground);
        if (device.terrainProfile)
            device.airConstants = device.terrainProfile->Uniforms(earth.altitude, device.minimumRadius, device.atmosphere[2]);
        // Other resolved bodies share the reverse-Z buffer and have independent tile caches.
        // Use the stock planet surface shader without the local body's projected shadows.
        device.gpu->SetTexture(3, device.blackTexture.get());
        Color distantBg = black;
        if (earth.atmosphere) {
            const DWORD bg = SkyBackground(earth, device.skyTint, device.skyScaleAlt);
            distantBg = {float((bg >> 16) & 0xff) / 255.f, float((bg >> 8) & 0xff) / 255.f, float(bg & 0xff) / 255.f, 0.f};
            const float a = earth.orbital.dayBase[3];
            if (a > 0.f) {
                for (int c = 0; c < 3; ++c)
                    distantBg[c] = distantBg[c] * (1.f - a) + earth.orbital.dayBase[c] * a;
            }
        }
        for (const auto& body : distant) {
            const auto tiles = device.terrainTiles.find(body.body);
            if (tiles == device.terrainTiles.end()) continue;
            device.Use(device.planet);
            device.Constants(9, white);
            device.Constants(10, {device.atmosphere[2], device.atmosphere[2], device.atmosphere[2], 1});
            device.Constants(14, {1,0,1,0});
            device.Constants(15, distantBg);
            device.Constants(16, white);
            device.Constants(17, white);
            device.Constants(26, black);
            timings_.terrainDraws += device.DrawTiles(tiles->second, body, false, true);
        }
        gpu->SetTexture(3, projectedShadows ? device.shadowMask.get() : device.blackTexture.get());
        timings_.terrainDraws += device.DrawTerrain(earth, device.airConstants, true);
        device.DrawWorld(ships, ground, earth, h, celestial);
    }
    if (effects_ && !effects_->vertices.empty()) {
        device.Use(device.plumes);
        const float projection[4]{float(earth.horizontal),float(earth.vertical)};
        gpu->SetVertexShaderConstantF(40,projection,1);
        gpu->SetRenderState(D3DRS_CULLMODE,D3DCULL_NONE);
        gpu->SetRenderState(D3DRS_ZENABLE,TRUE);
        gpu->SetRenderState(D3DRS_ZWRITEENABLE,FALSE);
        gpu->SetRenderState(D3DRS_ALPHABLENDENABLE,TRUE);
        gpu->SetRenderState(D3DRS_SRCBLEND,D3DBLEND_SRCALPHA);
        gpu->SetSamplerState(0,D3DSAMP_ADDRESSU,D3DTADDRESS_CLAMP);
        gpu->SetSamplerState(0,D3DSAMP_ADDRESSV,D3DTADDRESS_CLAMP);
        for (const auto& batch : effects_->batches) {
            if (!batch.texture) continue;
            gpu->SetTexture(0,device.PanelTexture(static_cast<const TextureData*>(batch.texture)));
            gpu->SetRenderState(D3DRS_DESTBLEND,batch.additive?D3DBLEND_ONE:D3DBLEND_INVSRCALPHA);
            Check(gpu->DrawPrimitiveUP(D3DPT_TRIANGLELIST,batch.count/3,
                effects_->vertices.data()+batch.first,sizeof(orbiter::production::EffectVertex)), "Draw flight effects");
        }
        gpu->SetRenderState(D3DRS_DESTBLEND,D3DBLEND_INVSRCALPHA);
    }
    // Project the registered screens in vessel coordinates, depth-tested
    // against the console. The combiner's black pixels transmit the scene.
    if (!ships.empty() && oapiCameraInternal() && oapiCockpitMode() == COCKPIT_VIRTUAL) {
        const auto pilot = std::find_if(ships.begin(), ships.end(), [](const VesselDraw& draw) {
            return draw.handle == oapiGetFocusObject();
        });
        if (pilot != ships.end()) {
            device.Use(device.cockpit);
            device.Camera(pilot->uniform);
            gpu->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
            gpu->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
            gpu->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
            gpu->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
            gpu->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
            gpu->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
            const auto& mesh = device.ships.at(pilot->handle).mesh;
            device.Draw(mesh, DrawPass::CockpitMfd);
            gpu->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ONE);
            device.Draw(mesh, DrawPass::CockpitHud);
            gpu->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
        }
    }
    device.DrawPanel(panelVertices_, panelBatches_, &panelWhite_, w, h);
#ifdef ORBITER_DXVK_IMGUI
    if (device.guiPending) {
        ImGui_ImplDX9_RenderDrawData(ImGui::GetDrawData());
        device.guiPending = false;
    }
#endif
    Check(gpu->EndScene(), "End native frame");
    if (!sample.empty()) device.Capture(sample);
    if (!capture_.empty()) {
        device.Capture(capture_);
        capture_.clear();
    }
    const auto submit = SDL_GetTicksNS();
    timings_.encodeNS = submit - start;
    const auto hr = gpu->Present(nullptr, nullptr, nullptr, nullptr);
    timings_.submitNS = SDL_GetTicksNS() - submit;
    if (hr != D3DERR_DEVICELOST) Check(hr, "Present native D3D9 frame");
    return true;
}

} // namespace orbiter::vulkan
