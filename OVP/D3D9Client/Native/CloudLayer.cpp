// Licensed under the MIT License
#include "CloudLayer.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace orbiter::vulkan {
namespace {
constexpr double pi = 3.14159265358979323846;

VECTOR3 Radial(double lon, double lat)
{
    return {std::cos(lon) * std::cos(lat), std::sin(lat), std::sin(lon) * std::cos(lat)};
}

double Angle(const TileKey& key) { return std::ldexp(pi, 4 - key.level); }

VECTOR3 Center(const TileKey& key)
{
    const double angle = Angle(key);
    return Radial(-pi + (key.column + .5) * angle, pi / 2 - (key.row + .5) * angle);
}
std::array<TileKey,4> Children(const TileKey& key)
{
    std::array<TileKey,4> children;
    for (int i = 0; i < 4; ++i) children[i] = {key.level+1, 2*key.row+i/2, 2*key.column+i%2};
    return children;
}

bool OutsideFrustum(const EarthView& view, const VECTOR3& center, double bound)
{
    const auto offset = view.camera.ToLocal(center);
    return offset.z + bound < 0 ||
        std::abs(offset.x)*view.horizontal-offset.z > bound*std::hypot(1.,view.horizontal) ||
        std::abs(offset.y)*view.vertical-offset.z > bound*std::hypot(1.,view.vertical);
}

// Prefer a complete finer cut. A drawable parent supplies the whole region
// until its visible children are ready so their alpha never overlaps it.
bool Cover(const TileKey& key, const CloudSelection& wanted, const std::set<TileKey>& loaded,
    std::vector<TileKey>& draw)
{
    if (!wanted.count(key)) return true;
    const auto first = draw.size();
    bool split = false, complete = true;
    for (auto child : Children(key)) {
        if (!wanted.count(child)) continue;
        split = true;
        if (!Cover(child,wanted,loaded,draw)) complete = false;
    }
    if (split && complete) return true;
    if (!loaded.count(key)) return false;
    draw.resize(first);
    draw.push_back(key);
    return true;
}
} // namespace

void CloudLayer::Open(const std::filesystem::path& file, double altitude, int cloudMax,
    unsigned surfaceMax, const double* rotation)
{
    archive_ = ZTreeMgr::OpenArchiveFile(file, ZTreeMgr::LAYER_CLOUD);
    altitude_ = altitude;
    // Orbiter config uses archive levels directly. Level four contains the two roots.
    maxLevel_ = std::min(std::clamp(cloudMax,4,30), int(std::clamp(surfaceMax,4u,30u)));
    rotation_ = rotation;
}

EarthView CloudLayer::RotatedView(const EarthView& ground, double rotation)
{
    EarthView view = ground;
    if (rotation == 0.) return view;
    // CloudMgr2::Coverage adds the current cloud angle to surface longitude.
    const double c = std::cos(rotation), s = std::sin(rotation);
    const auto rotate = [&](VECTOR3 v) { return VECTOR3{c*v.x-s*v.z, v.y, s*v.x+c*v.z}; };
    view.camera.origin = rotate(ground.camera.origin);
    for (auto& axis : view.camera.axes) axis = rotate(axis);
    view.sun = rotate(ground.sun);
    return view;
}

CloudSelection CloudLayer::Visible(const EarthView& view, unsigned height, bool allDirections) const
{
    CloudSelection result;
    if (!archive_) return result;
    const double radius = Radius(view.radius);
    if (!allDirections && OutsideFrustum(view,{0,0,0},radius)) return result;
    const double distance = std::sqrt(Dot(view.camera.origin,view.camera.origin));
    const double horizon = std::acos(std::clamp(view.radius / distance, 0., 1.)) +
        std::acos(std::clamp(view.radius / radius, 0., 1.));
    for (int hemisphere = 0; hemisphere < 2; ++hemisphere) {
        const TileKey root{4,0,hemisphere};
        Select(root, archive_->Idx(4,0,hemisphere), {}, view, horizon, view.vertical*height/2,allDirections,result);
    }
    return result;
}

void CloudLayer::Select(const TileKey& key, std::uint32_t index, std::optional<TileKey> ancestor,
    const EarthView& view, double horizon, double focal, bool allDirections, CloudSelection& wanted) const
{
    if (index == UINT32_MAX && !ancestor) return;
    const auto center = Center(key);
    const double angle = Angle(key);
    const auto& camera = view.camera.origin;
    const double radius = Radius(view.radius);
    const double distance = std::sqrt(Dot(camera,camera));
    const double separation = std::acos(std::clamp(Dot(center,camera)/distance,-1.,1.));
    if (separation > horizon+angle) return;
    // From the patch center a meridian plus a parallel spans at most 'angle'.
    const double bound = 2*radius*std::sin(angle/2);
    if (!allDirections && OutsideFrustum(view,Scale(center,radius),bound)) return;

    if (archive_->NodeSizeInflated(index)) ancestor = key;
    const auto& toc = archive_->TOC();
    const double closest = std::max(0., separation-angle);
    const double range = std::hypot(distance-radius, 2*std::sqrt(distance*radius)*std::sin(closest/2));
    const bool refine = !ancestor || focal*radius*angle > 430*std::max(range,1.);
    if (index != UINT32_MAX && key.level < maxLevel_ && refine &&
        std::any_of(std::begin(toc[index].child),std::end(toc[index].child),[](auto i) { return i != UINT32_MAX; })) {
        const auto count = wanted.size();
        auto children = Children(key);
        for (size_t i = 0; i < children.size(); ++i)
            Select(children[i],toc[index].child[i],ancestor,view,horizon,focal,allDirections,wanted);
        if (wanted.size() > count) wanted.emplace(key,ancestor);
    } else if (ancestor) {
        wanted.emplace(key,ancestor);
    }
}

std::set<TileKey> CloudLayer::DrawList(const CloudSelection& wanted, const std::set<TileKey>& loaded)
{
    std::vector<TileKey> draw;
    for (int i = 0; i < 2; ++i) Cover({4,0,i},wanted,loaded,draw);
    return {draw.begin(),draw.end()};
}

TerrainMesh CloudLayer::Load(const TileKey& key, const TileKey& texture, double planetRadius) const
{
    unsigned char* raw = nullptr;
    const auto size = archive_->ReadData(texture.level,texture.row,texture.column,&raw);
    auto release = [&](unsigned char* p) { archive_->ReleaseData(p); };
    std::unique_ptr<unsigned char,decltype(release)> data(raw,release);
    if (!size) throw std::runtime_error("Cannot read visible Earth cloud tile");
    TerrainMesh mesh;
    mesh.texture = DecodeDds({raw,raw+size}, "Earth Cloud.tree");
    const double radius = Radius(planetRadius);
    const int stride = 1 << (key.level - texture.level);
    mesh.origin = Scale(Center(key),radius);
    const double angle = Angle(key);
    // Bound the chord error of coarse patches when viewing the layer from below.
    const int segments = std::clamp(int(std::ceil(angle / .015)), 6, 128);
    for (int y = 0; y <= segments; ++y) for (int x = 0; x <= segments; ++x) {
        const double u = double(x)/segments, v = double(y)/segments;
        const auto normal = Radial(-pi + (key.column+u)*angle, pi/2 - (key.row+v)*angle);
        const auto position = Subtract(Scale(normal,radius), mesh.origin);
        mesh.vertices.push_back({{float(position.x),float(position.y),float(position.z)},
            {float(normal.x),float(normal.y),float(normal.z)}, {float((key.column%stride+u)/stride),float((key.row%stride+v)/stride)}});
        if (x && y) {
            const unsigned a = y*(segments+1)+x, b = a-segments-1;
            mesh.indices.insert(mesh.indices.end(), {b-1,b,a, b-1,a,a-1});
        }
    }
    return mesh;
}
} // namespace orbiter::vulkan
