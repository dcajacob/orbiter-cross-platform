// Licensed under the MIT License
#pragma once
#include "VulkanScene.h"
#include "ZTreeMgr.h"

#include <optional>

namespace orbiter::vulkan {

// A patch may use its own DDS or a subrectangle from an ancestor. Empty
// optional entries are routing nodes in sparse archives.
using CloudSelection = std::map<TileKey, std::optional<TileKey>>;

class CloudLayer {
public:
    void Open(const std::filesystem::path& archive, double altitude, int cloudMax,
        unsigned surfaceMax, const double* rotation);
    double Rotation() const { return rotation_ ? *rotation_ : 0.; }
    EarthView RotatedView(const EarthView& view) const { return RotatedView(view, Rotation()); }
    static EarthView RotatedView(const EarthView&, double rotation);
    CloudSelection Visible(const EarthView& rotatedView, unsigned height, bool allDirections = false) const;
    TerrainMesh Load(const TileKey& patch, const TileKey& texture, double planetRadius) const;
    static std::set<TileKey> DrawList(const CloudSelection&, const std::set<TileKey>& loaded);
    double Radius(double planetRadius) const { return planetRadius + altitude_; }

private:
    void Select(const TileKey&, std::uint32_t index, std::optional<TileKey> ancestor,
        const EarthView&, double horizon, double focal, bool allDirections, CloudSelection&) const;
    std::unique_ptr<ZTreeMgr> archive_;
    const double* rotation_ = nullptr;
    double altitude_ = 0;
    int maxLevel_ = 4;
};
} // namespace orbiter::vulkan
