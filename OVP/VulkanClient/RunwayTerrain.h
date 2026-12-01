// Licensed under the MIT License
#pragma once

#include "SceneFrame.h"
#include "VulkanScene.h"

#include <memory>
#include <deque>
#include <optional>

class ZTreeMgr;
struct ElevationTile;

namespace orbiter::vulkan {

struct TileTextureCache;

struct TerrainUpdate {
    unsigned staged = 0;
    unsigned imagery = 0;
    bool switched = false;
    bool recentered = false;
};

class RunwayTerrain {
public:
    RunwayTerrain();
    ~RunwayTerrain();
    void Open(OBJHANDLE body, const std::string& name, const std::filesystem::path& archive, const VECTOR3& origin);
    void Reanchor(const VECTOR3& origin);
    void Close();
    bool NeedsReanchor(const VECTOR3& position) const;
    TerrainUpdate Update(const BodyView& view, unsigned height, Scene&);
    BodyView View(unsigned width, unsigned height) const;
    size_t VisibleCount() const { return visible_.size(); }
    size_t DetailCount() const;
    double LeafArea() const;
    SceneFrame Frame() const;
    VECTOR3 DrapeSurfaceTile(const VECTOR3& local) const;
    VECTOR3 BasePosition(double longitude, double latitude) const;
    SceneFrame BaseFrame(double longitude, double latitude) const;
    void ProjectShadow(const SceneFrame& ground, const SceneFrame& ship, const std::vector<Vertex>&,
        std::vector<Vertex>& projected) const;

private:
    struct Tile {
        TileKey key{};
        VECTOR3 origin{};
        std::vector<std::array<float, 3>> points;
        int divisions = 0;
        bool regionalImagery = false;
        std::uint64_t lastUsedFrame = 0;

        double Height(double lng, double lat, const SceneFrame& ground) const;
    };

    struct Job {
        TileKey key;
        Tile tile;
        std::vector<double> elevations;
        double west, north, angle, radius;
        int maxLevel = 19;
    };
    struct Prepared {
        TileKey key;
        Tile tile;
        TerrainMesh mesh;
    };
    class Loader;
    Job StartTile(const TileKey&) const;
    void SampleRow(Job&);
    static Prepared BuildTile(Job, ZTreeMgr&, const std::filesystem::path&, const std::filesystem::path&,
        TileTextureCache* = nullptr, ZTreeMgr* maskArchive = nullptr, const std::filesystem::path& maskPath = {},
        TileTextureCache* maskCache = nullptr);
    void PrioritizePending(const BodyView& view, double longitude, double latitude, double altitude,
        double focal, double horizonCosine);
    void CollectVisible(const TileKey&, std::set<TileKey>&) const;
    void RetainTiles(Scene&, bool dropGrace = false);
    const Tile* FindTile(double lng, double lat) const;
    std::string bodyName_;
    OBJHANDLE body_ = nullptr;
    SceneFrame local_{};
    double longitude_ = 0, latitude_ = 0, radius_ = 0, altitude_ = 0, maxElevation_ = 9000.0;
    int maxLevel_ = 19;
    TileKey requested_{0, 0, 0};
    std::filesystem::path filename_;
    std::filesystem::path maskFilename_;
    std::filesystem::path imagery_;
    std::unique_ptr<ZTreeMgr> archive_;
    std::unique_ptr<ZTreeMgr> maskArchive_;
    std::vector<ElevationTile>* elevationCache_ = nullptr;
    std::map<TileKey, Tile> tiles_;
    std::set<TileKey> visible_, wanted_;
    const std::array<TileKey, 2> roots_{{{4, 0, 0}, {4, 0, 1}}};
    double selectedAltitude_ = -1, selectedFocal_ = 0;
    bool hasLastEye_ = false;
    VECTOR3 lastEye_{0, 0, 0};
    VECTOR3 wantedForward_{0, 0, 0};
    VECTOR3 prioritizedForward_{0, 0, 0};
    size_t priorityImageryRemaining_ = 0;
    size_t priorityInViewRemaining_ = 0;
    std::uint64_t frameCounter_ = 0;
    std::deque<TileKey> pending_;
    std::optional<Job> sampling_;
    std::unique_ptr<Loader> loader_;
};

void PopulateAtmosphereView(OBJHANDLE body, const std::string& name, double radius, BodyView& view);

} // namespace orbiter::vulkan
