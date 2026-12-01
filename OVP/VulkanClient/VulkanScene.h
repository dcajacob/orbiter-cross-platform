// Licensed under the MIT License
#pragma once

#include <SDL3/SDL.h>
#include "SceneFrame.h"
#include "Production/SceneLocalLights.h"
#ifndef _WIN32
#include "Production/FlightEffects.h"
#endif
#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <set>
#include <tuple>
#include <vector>

#if defined(ORBITER_VULKAN_IMGUI) || defined(ORBITER_DXVK_IMGUI)
#define ORBITER_SHARED_IMGUI 1
#endif

namespace orbiter::vulkan {

struct Vertex {
    float position[3];
    float normal[3];
    float uv[2];
};

struct TextureData {
    std::filesystem::path path;
    unsigned width = 0;
    unsigned height = 0;
    unsigned levels = 1;
    unsigned blockBytes = 0;
    SDL_GPUTextureFormat format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    std::vector<std::uint8_t> pixels;
    unsigned references = 1;
    std::uint64_t revision = 0;
};

TextureData ReadCloudMap(const std::filesystem::path&, int maxLevel);
std::array<std::uint8_t, 4> ReadTexturePixel(const TextureData&, unsigned x, unsigned y);
void MakeTextureWritable(TextureData&);
unsigned MipCount(unsigned width, unsigned height);
unsigned LevelSize(const TextureData&, unsigned width, unsigned height);
TextureData ReadDds(const std::filesystem::path& path);
TextureData DecodeDds(const std::vector<std::uint8_t>& bytes, const std::filesystem::path& label);
void GenerateTerrainMipChain(TextureData& image);

struct SceneUniform {
    float projection[16];
    float light[4];
    float eye[4];
    std::array<float, 16> shadowTransform{};
    float lighting[4]{1.0f, 0.0f, 0.0f, 0.0f}; // sunVisibility, ambientFill, globalAmbient, unused
    std::array<float, 4> sunColor{1.0f, 1.0f, 1.0f, 1.0f};
    std::array<float, 4> hazeColor{0.42f, 0.61f, 0.80f, 0.0f};
    std::array<float, 4> maskUv{1.0f, 1.0f, 0.0f, 0.0f};
};

struct LegacyBodyDraw {
    OBJHANDLE handle = nullptr;
    SceneUniform uniform{};
    bool isCloud = false;
};

struct RingDraw {
    OBJHANDLE handle = nullptr;
    SceneUniform uniform{};
};

struct SunBillboard {
    std::array<Vertex, 6> vertices{};
    const TextureData* texture = nullptr;
};

struct CelestialFrame {
    std::vector<LegacyBodyDraw> legacyBodies;
    std::vector<RingDraw> rings;
    std::vector<Vertex> dots;
    std::vector<SunBillboard> suns;
    SceneUniform directionUniform{};
    float skyBrightness = 0.0f;
    float globalAmbient = 0.0f;
};

struct VesselDraw {
    OBJHANDLE handle;
    SceneUniform uniform;
};

struct MaterialUniform {
    std::array<float, 4> diffuse{1, 1, 1, 1};
    std::array<float, 4> emission{};
    std::array<float, 4> ambient{1, 1, 1, 0};
    std::array<float, 4> specular{}; // RGB reflectance and Orbiter specular power
};

enum class DrawPass { Terrain, BaseTile, Pavement, GroundShadow, PavementShadow, Shadow, Opaque, Translucent, ShadowOnly, CockpitMfd, CockpitHud, EffectAlpha, EffectAdd };

struct Group {
    unsigned firstIndex;
    unsigned indexCount;
    unsigned textureIndex;
    MaterialUniform material;
    DrawPass pass;
    bool castsShadow;
    unsigned userFlags = 0;
#ifdef ORBITER_DXVK_NATIVE
    unsigned sourceMaterial = ~0u;
    bool pbr = false, convertReflectivity = false;
    std::array<float, 4> reflect{}, fresnel{}, smoothness{1, 1, 0, 0};
#endif
};

struct SceneMesh {
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;
    std::vector<const TextureData*> textures{nullptr};
    std::vector<Group> groups;
};

struct TileKey {
    int level, row, column;

    bool operator<(const TileKey& other) const
    {
        return std::tie(level, row, column) < std::tie(other.level, other.row, other.column);
    }
    bool operator==(const TileKey& other) const
    {
        return level == other.level && row == other.row && column == other.column;
    }
};

struct TerrainMesh {
    VECTOR3 origin{}; // body-fixed centre. Vertices are relative to this point.
    TextureData texture;
    TextureData maskTexture;
    std::array<float, 4> maskUv{1.0f, 1.0f, 0.0f, 0.0f};
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;
};

struct FrameTimings {
    Uint64 acquireNS = 0, fenceNS = 0, encodeNS = 0, submitNS = 0;
    unsigned terrainDraws = 0;
};

struct PanelVertex { float x, y, u, v; };
class Scene {
public:
    Scene();
#ifndef _WIN32
    void GatherLocalLights(bool enabled, unsigned limit) { localLights_.Gather(enabled, limit); }
    void SetEffects(const orbiter::production::EffectFrame* frame) { effects_ = frame; }
#endif

    ~Scene();
    Scene(const Scene&) = delete;
    Scene& operator=(const Scene&) = delete;

    void Open(SDL_Window*, bool trace, int requestedSamples = 1);
    void SetPlanet(const std::filesystem::path&, OBJHANDLE);
    void SetStars(const std::vector<Vertex>&);
    void SetLegacyBody(OBJHANDLE, const SceneMesh&);
    void SetLegacyCloud(OBJHANDLE, const SceneMesh&);
    void SetPlanetaryRing(OBJHANDLE, const SceneMesh&);
    void RemoveLegacyBody(OBJHANDLE) noexcept;
    void SetShip(OBJHANDLE, const SceneMesh&);
    void AddBase(unsigned index, const SceneMesh&, bool shadows);
    void RemoveBase(unsigned index) noexcept;
    void UpdateCockpitTexture(OBJHANDLE, unsigned slot, const TextureData&);
    void SetShipPose(OBJHANDLE, const std::vector<Vertex>&);
    void SetCloudMap(OBJHANDLE, const TextureData&, const std::filesystem::path&, int maxLevel);
    void UpdateCloudDetail(BodyView&);
    void StageTile(OBJHANDLE body, const TileKey&, const TerrainMesh&);
    void SelectTiles(OBJHANDLE body, const std::set<TileKey>& visible, const std::set<TileKey>& pending);
    void SetShadow(OBJHANDLE, const std::vector<Vertex>&);
    void RemoveShip(OBJHANDLE) noexcept;
    bool Present(const std::vector<VesselDraw>& ships, const SceneUniform& ground, const BodyView& view,
        const std::vector<BodyView>& distant = {}, const std::filesystem::path& sample = {},
        const CelestialFrame& celestial = {});
    void InitGui();
    void NewGuiFrame();
    void FinishGui();
    void ShutdownGui();
    std::uint64_t GuiTexture(const TextureData*);
    void BeginPanelFrame() { panelBatches_.clear(); panelVertices_.clear(); }
    void PanelGroup(const TextureData*, const MESHGROUP&, const MATRIX3&, float alpha, bool additive);
    void PanelQuad(const TextureData*, float width, float height, float alpha = 1.0f, bool additive = false);
    void ForgetPanelTexture(const TextureData*);
    void Capture(std::filesystem::path path) { capture_ = std::move(path); }
    const FrameTimings& Timings() const { return timings_; }
    bool ShadowMapUpdated() const { return mapUpdated_; }
    void Close() noexcept;
    void ClearGround() noexcept;
    void ClearMesh() noexcept;

private:
#ifndef _WIN32
    const orbiter::production::EffectFrame* effects_ = nullptr;
#endif
    struct PanelBatch {
        const TextureData* image;
        Uint32 first, count;
        float alpha;
        bool additive;
    };
    std::vector<PanelVertex> panelVertices_;
    std::vector<PanelBatch> panelBatches_;
    TextureData panelWhite_;
    SceneLocalLights localLights_;
    std::filesystem::path capture_;
    bool mapUpdated_ = false;
    FrameTimings timings_;
#ifdef ORBITER_DXVK_NATIVE
    struct Device;
    std::unique_ptr<Device> d3d_;
#else
    struct CloudDetailLoader;
    struct CloudMaps {
        SDL_GPUTexture* global = nullptr;
        std::filesystem::path path;
        int level = 0;
        SDL_GPUTexture* detail = nullptr;
        int north = -1, west = -1;
        std::shared_ptr<CloudDetailLoader> loader;
    };
    std::map<OBJHANDLE, CloudMaps> cloudMaps_;
    SDL_GPUTexture* emptyCloud_ = nullptr;
    SDL_GPUTexture* emptyMask_ = nullptr;
    void BindCloudMap(SDL_GPURenderPass*, OBJHANDLE, unsigned slot, bool orbital);
    bool guiInitialized_ = false;
    bool guiDrawPending_ = false;
    std::vector<SDL_GPUTexture*> retiredPanelTextures_;
    void RetirePanelTexture(SDL_GPUTexture*);
    void ReleaseRetiredPanelTextures();
    struct PanelTexture {
        SDL_GPUTexture* gpu = nullptr;
        std::uint64_t revision = 0;
        unsigned width = 0, height = 0, levels = 0;
        SDL_GPUTextureFormat format = SDL_GPU_TEXTUREFORMAT_INVALID;
    };
    void OpenPanel(SDL_GPUShader*, SDL_GPUShader*);
    void PreparePanel();
    SDL_GPUTexture* PanelTextureFor(const TextureData*);
    void DrawPanel(SDL_GPURenderPass*, SDL_GPUCommandBuffer*, unsigned width, unsigned height);
    void ClearPanel() noexcept;
    std::map<const TextureData*, PanelTexture> panelTextures_;
    SDL_GPUBuffer* effectsBuffer_ = nullptr;
    SDL_GPUGraphicsPipeline* effectsAlpha_ = nullptr;
    SDL_GPUGraphicsPipeline* effectsAdd_ = nullptr;
    SDL_GPUBuffer* panelBuffer_ = nullptr;
    SDL_GPUGraphicsPipeline* panelPipeline_[2]{};
    struct GpuMesh {
        SDL_GPUBuffer* vertices = nullptr;
        SDL_GPUBuffer* indices = nullptr;
        std::vector<SDL_GPUTexture*> textures;
        SDL_GPUTexture* flightdeckFinish = nullptr;
        unsigned flightdeckSlot = 0;
        SDL_GPUSampler* sampler = nullptr; // borrowed from Scene
        std::vector<Group> groups;
    };
    SDL_GPUCopyPass* UploadPass();
    SDL_GPUBuffer* UploadBuffer(SDL_GPUBufferUsageFlags, const void*, std::size_t);
    void UploadMesh(const SceneMesh&, GpuMesh&, bool vesselSkin);
    void Release(GpuMesh&) noexcept;
    void DrawMesh(SDL_GPURenderPass*, SDL_GPUCommandBuffer*, const GpuMesh&, DrawPass, bool receiver = false);
    struct Bounds {
        std::array<float, 3> low, high;
        Bounds();
        void Include(const Vertex&);
        bool InView(const std::array<std::array<double, 4>, 4>& planes) const;
        bool InShadowFootprint(const std::array<float, 16>& projection) const;
    };
    struct Base {
        GpuMesh mesh;
        SDL_GPUBuffer* casterIndices = nullptr;
        unsigned casterCount = 0;
        Bounds casters, surfaces;
        SDL_GPUTexture* shadowMap = nullptr;
        std::array<float, 16> transform{};
        float slopeX = 0, slopeZ = 0;
        bool mapValid = false, sunlit = false;
    };
    void PrepareBaseShadow(SDL_GPUCommandBuffer*, Base&, const SceneUniform&);
    void DrawGroundShadows(SDL_GPURenderPass*, SDL_GPUCommandBuffer*, SceneUniform, const BodyView&);
    struct GroundTile {
        VECTOR3 origin{};
        SceneUniform uniform{};
        SDL_GPUBuffer* vertices = nullptr;
        SDL_GPUBuffer* indices = nullptr;
        SDL_GPUTexture* texture = nullptr;
        SDL_GPUTexture* maskTexture = nullptr;
        std::array<float, 4> maskUv{1.0f, 1.0f, 0.0f, 0.0f};
        unsigned indexCount = 0;
        bool visible = false, inView = false;
        Bounds bounds;
    };
    void DrawTile(SDL_GPURenderPass*, const GroundTile&, bool bindMask = false);
    struct Ship {
        GpuMesh mesh;
        SDL_GPUTransferBuffer* poseUpload = nullptr;
        SDL_GPUBuffer* shadowVertices = nullptr;
        SDL_GPUTransferBuffer* shadowUpload = nullptr;
        SDL_GPUBuffer* shadowIndices = nullptr;  // null when all groups cast
        Uint32 vertexBytes = 0, shadowIndexCount = 0;
        bool showShadow = false;
    };
    void Release(GroundTile&) noexcept;
    void UpdateVesselVertices(const std::vector<Vertex>&, SDL_GPUBuffer*, SDL_GPUTransferBuffer*&, Uint32 bytes);
    SDL_GPUTexture* UploadTexture(const TextureData&, bool completeMipChain = false);
    void UpdateTexture(SDL_GPUTexture*, const TextureData&);
    SDL_GPUGraphicsPipeline* CreatePipeline(SDL_GPUShader*, SDL_GPUShader*, DrawPass, bool doubleSided = false);
    void ResizeDepth(unsigned, unsigned);
    void SaveFrame(SDL_GPUCommandBuffer*, SDL_GPUTexture*, SDL_GPUTexture*, unsigned, unsigned, const std::filesystem::path& sample);

    SDL_Window* window_ = nullptr;
    SDL_GPUDevice* device_ = nullptr;
    SDL_GPUCommandBuffer* uploadCommands_ = nullptr;
    SDL_GPUCopyPass* uploadPass_ = nullptr;
    SDL_GPUSampler* sampler_ = nullptr;
    SDL_GPUSampler* vesselSampler_ = nullptr;
    SDL_GPUSampler* terrainSampler_ = nullptr;
    SDL_GPUSampler* cloudSampler_ = nullptr;
    SDL_GPUGraphicsPipeline* sky_ = nullptr;
    SDL_GPUGraphicsPipeline* starPipeline_ = nullptr;
    SDL_GPUGraphicsPipeline* ringPipeline_ = nullptr;
    SDL_GPUGraphicsPipeline* spherePipeline_ = nullptr;
    SDL_GPUGraphicsPipeline* sphereCloudPipeline_ = nullptr;
    SDL_GPUBuffer* starsBuffer_ = nullptr;
    SDL_GPUBuffer* dotsBuffer_ = nullptr;
    SDL_GPUBuffer* sunBuffer_ = nullptr;
    unsigned starCount_ = 0;
    std::map<OBJHANDLE, GpuMesh> legacyBodies_;
    std::map<OBJHANDLE, GpuMesh> legacyClouds_;
    std::map<OBJHANDLE, GpuMesh> planetaryRings_;
    SDL_GPUGraphicsPipeline* terrain_ = nullptr;
    SDL_GPUGraphicsPipeline* opaque_ = nullptr;
    SDL_GPUGraphicsPipeline* translucent_ = nullptr;
    SDL_GPUGraphicsPipeline* mfd_ = nullptr;
    SDL_GPUGraphicsPipeline* hud_ = nullptr;
    SDL_GPUGraphicsPipeline* shadow_ = nullptr;
    SDL_GPUTextureFormat depthFormat_ = SDL_GPU_TEXTUREFORMAT_INVALID;
    SDL_GPUTextureFormat shadowDepthFormat_ = SDL_GPU_TEXTUREFORMAT_D16_UNORM;
    SDL_GPUSampleCount samples_ = SDL_GPU_SAMPLECOUNT_1;
    SDL_GPUTexture* sceneColor_ = nullptr;
    SDL_GPUTexture* depth_ = nullptr;
    std::map<OBJHANDLE, Ship> ships_;
    std::map<unsigned, Base> bases_;
    SDL_GPUGraphicsPipeline* shadowMapPipeline_ = nullptr;
    SDL_GPUGraphicsPipeline* pavement_ = nullptr;
    SDL_GPUGraphicsPipeline* groundShadow_ = nullptr;
    SDL_GPUGraphicsPipeline* pavementShadow_ = nullptr;
    SDL_GPUSampler* shadowSampler_ = nullptr;
    bool trace_ = false;
    std::map<OBJHANDLE, std::map<TileKey, GroundTile>> terrainTiles_;
    void DrawTerrain(SDL_GPURenderPass*, SDL_GPUCommandBuffer*, const BodyView&, const std::array<float, 4>& distantBg = {});
    unsigned width_ = 0;
    unsigned height_ = 0;
    bool claimed_ = false;
#endif
};

void Require(bool, const char*);

} // namespace orbiter::vulkan
