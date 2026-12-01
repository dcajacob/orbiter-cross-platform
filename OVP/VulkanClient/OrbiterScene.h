// Licensed under the MIT License
#pragma once

#include "RunwayTerrain.h"
#include "VesselPose.h"

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <fstream>

namespace orbiter::vulkan {

// Orbiter registers these surfaces against vessel-local mesh and group indices.
struct CockpitDisplay {
    unsigned mesh, group;
    SURFHANDLE surface;
    bool hud;
    bool operator==(const CockpitDisplay& b) const {
        return mesh == b.mesh && group == b.group && surface == b.surface && hud == b.hud;
    }
};

template<class Hud, class Mfd>
std::vector<CockpitDisplay> PilotDisplays(bool worldReady, Hud hud, Mfd mfd)
{
    std::vector<CockpitDisplay> displays;
    if (!worldReady || !oapiCameraInternal() || oapiCockpitMode() != COCKPIT_VIRTUAL) return displays;
    const VCHUDSPEC* h = nullptr;
    if (auto surface = hud(&h); surface && h)
        displays.push_back({h->nmesh, h->ngroup, surface, true});
    for (int i = 0; i < MAXMFD; ++i) {
        const VCMFDSPEC* m = nullptr;
        if (auto surface = mfd(i, &m); surface && m)
            displays.push_back({m->nmesh, m->ngroup, surface, false});
    }
    return displays;
}

class OrbiterScene {
public:
    ~OrbiterScene();
    SURFHANDLE Load(const std::filesystem::path&);
    SURFHANDLE Create(unsigned width, unsigned height);
    const TextureData* Lookup(SURFHANDLE) const;
    TextureData* Writable(SURFHANDLE);
    void InitGui() { scene_.InitGui(); }
    void NewGuiFrame() { scene_.NewGuiFrame(); }
    void FinishGui() { scene_.FinishGui(); }
    void ShutdownGui() { scene_.ShutdownGui(); }
    std::uint64_t GuiTexture(SURFHANDLE s) { return scene_.GuiTexture(Lookup(s)); }
    void SetOverlaySize(unsigned width, unsigned height) { overlayWidth_ = width; overlayHeight_ = height; }
    void BeginPanelFrame() { overlayDirty_ = false; scene_.BeginPanelFrame(); }
    void Panel(SURFHANDLE*, MESHHANDLE, const MATRIX3&, float alpha, bool additive,
        const std::function<SURFHANDLE(int)>& mfd);
    void Retain(SURFHANDLE);
    bool Release(SURFHANDLE);
    bool Size(SURFHANDLE, unsigned&, unsigned&) const;
    bool Fill(SURFHANDLE, unsigned, unsigned, unsigned, unsigned, std::uint32_t);
    bool SetColorKey(SURFHANDLE, std::uint32_t);
    bool Blit(SURFHANDLE, unsigned, unsigned, SURFHANDLE, unsigned, unsigned, unsigned, unsigned, std::uint32_t = 0);
    bool ScaleBlit(SURFHANDLE, unsigned, unsigned, unsigned, unsigned, SURFHANDLE,
        unsigned, unsigned, unsigned, unsigned, std::uint32_t = 0);

    struct BaseGeometry {
        const SurftileSpec* tiles = nullptr;
        MESHHANDLE* surfaces = nullptr;
        MESHHANDLE* buildings = nullptr;
        unsigned tileCount = 0, surfaceCount = 0, buildingCount = 0;
    };
    using BaseMeshes = std::function<BaseGeometry(OBJHANDLE)>;
    void Open(SDL_Window* window, BaseMeshes baseMeshes, bool baseShadows, int samples = 1);
    using SurfaceArchive = std::function<std::filesystem::path(const char*)>;
    using TextureLookup = std::function<std::filesystem::path(const char*)>;
#ifndef _WIN32
    void GatherLocalLights(bool enabled, unsigned limit) { scene_.GatherLocalLights(enabled, limit); }
    void SetEffects(orbiter::production::EffectFrame* frame) {
        if (frame) for (auto& batch : frame->batches)
            if (!Lookup(batch.texture)) batch.texture = nullptr;
        scene_.SetEffects(frame);
    }
#endif
    void SetStars(const std::vector<Vertex>& stars) { scene_.SetStars(stars); }
    void OpenWorld(const SurfaceArchive& archive, TextureLookup textures = {});
    void OpenWorld(std::filesystem::path archive);
    void CaptureFrame(std::filesystem::path path) { scene_.Capture(std::move(path)); }
    void CloseWorld() noexcept;
    using RegisterVisual = std::function<void(OBJHANDLE, VISHANDLE)>;
    void SetVisualRegistration(RegisterVisual callback) { registerVisual_ = std::move(callback); }
    MESHHANDLE DeviceMesh(VISHANDLE, unsigned);
    int ReadMeshGroup(DEVMESHHANDLE, unsigned, GROUPREQUESTSPEC*) const;
    int EditMeshGroup(DEVMESHHANDLE, int, GROUPEDITSPEC*);
    int SetMeshMaterial(DEVMESHHANDLE, int, const MATERIAL*);
    bool SetMeshTexture(DEVMESHHANDLE, int, SURFHANDLE);
    void UpdateAttachmentPoses();
    void VisualEvent(OBJHANDLE obj, VISHANDLE vis, oapi::UInt32 msg, std::uintptr_t context);
    void RemoveVessel(OBJHANDLE) noexcept;
    bool Present(unsigned width, unsigned height, bool vesselShadows, const std::vector<CockpitDisplay>& = {});
    std::string FlightTitle() const;
    void Close() noexcept;

private:
    SURFHANDLE Add(TextureData);
    struct SurfaceBase {
        unsigned index;
        OBJHANDLE handle;
        VECTOR3 position;
        double longitude, latitude;
        bool loaded = false;
    };
    void LoadBase(const SurfaceBase&, const SceneFrame&);
    bool UpdateBases(const VECTOR3& eye);
    struct MeshInstance {
        std::unique_ptr<void, decltype(&oapiDeleteMesh)> mesh{nullptr, &oapiDeleteMesh};
        std::map<unsigned, std::uint64_t> paintedRevisions;
    };
    struct VesselVisual {
        VesselPose pose;
        bool poseUploadPending = false;
        // An engaged null handle denotes an exterior, load-on-demand mesh.
        std::vector<std::optional<MESHHANDLE>> meshSlots;
        std::vector<MESHHANDLE> deviceTemplates;
        std::map<unsigned, MeshInstance> instances;
        std::map<SURFHANDLE, std::pair<unsigned, std::uint64_t>> cockpitTextures;
        std::vector<CockpitDisplay> displays;
        bool pilotSeat = false;
        bool meshChanged = false;
        bool registered = false;
        std::vector<Vertex> shadow;
        std::optional<double> shadowTime;
        bool retained = false;
        bool awaitingLiftoff = false;
    };
    struct VesselUpdate {
        bool poseUploaded = false, shadowDrawn = false;
    };
    VesselUpdate UpdateVessels(const SceneFrame& camera, const SceneFrame& ground,
        const BodyView& view, unsigned height, bool vesselShadows, bool refreshShadow, bool terrainRecentered,
        const std::vector<CockpitDisplay>& displays);
    void RefreshMeshes(const VESSEL&, VesselVisual&, bool pilotSeat, const std::vector<CockpitDisplay>&);
    void AppendMesh(MESHHANDLE, SceneMesh&, std::vector<VertexRange>&,
        std::map<SURFHANDLE, unsigned>& textureSlots, std::optional<DrawPass> pass = {},
        SURFHANDLE surfaceTexture = nullptr,
        unsigned meshIndex = ~0u, const std::vector<CockpitDisplay>& displays = {},
        bool dgCockpit = false) const;
    RegisterVisual registerVisual_;
    Scene scene_;
    BaseMeshes baseMeshes_;
    bool baseShadows_ = true;
    std::filesystem::path captureDirectory_;
    unsigned captureFps_ = 10;
    long long lastCapture_ = -1;
    std::vector<SurfaceBase> bases_;
    enum class BodyKind { Tree, LegacyTex, FallbackSphere };
    struct SurfaceBody {
        OBJHANDLE handle = nullptr;
        std::string name;
        BodyKind kind = BodyKind::FallbackSphere;
        std::filesystem::path archive;
        std::filesystem::path legacyCloudFile;
        std::filesystem::path ringFile;
        bool ring1D = false;
        double ringMin = 0.0, ringMax = 0.0;
        double legacyCloudAlt = 0.0;
        double radius = 1.0;
        std::array<float, 3> albedo{0.75f, 0.75f, 0.75f};
        std::unique_ptr<RunwayTerrain> tiles;
        TextureData sphereTex, legacyCloudTex, ringTex;
        bool legacyUploaded = false, legacyCloudUploaded = false, ringUploaded = false;
        bool resolved = false, cloudsChecked = false;
    };
    std::vector<SurfaceBody> bodies_;
    std::vector<OBJHANDLE> stars_;
    TextureData starTex_;
    OBJHANDLE activeBody_ = nullptr;
    std::string activeName_;
    double activeRadius_ = 1.0;
    RunwayTerrain* terrain_ = nullptr;
    std::vector<BodyView> distant_;
    void LoadBaseList(OBJHANDLE body);
    void SelectBodies(const VECTOR3& camera, unsigned width, unsigned height, CelestialFrame& celestial, float globalAmbient);

    std::map<OBJHANDLE, VesselVisual> vessels_;
    std::vector<VesselDraw> draws_;
    std::ofstream frameTrace_;
    Uint64 previousFrame_ = 0;
    OBJHANDLE focus_ = nullptr;
    bool worldOpen_ = false;
    std::map<SURFHANDLE, std::unique_ptr<TextureData>> surfaces_;
    std::map<SURFHANDLE, std::uint32_t> colorKeys_;
    void EnqueueOverlay(unsigned width, unsigned height);
    TextureData overlaySurface_;
    unsigned overlayWidth_ = 0, overlayHeight_ = 0;
    bool overlayDirty_ = false;
};

} // namespace orbiter::vulkan
