// Licensed under the MIT License
#include "CloudLayer.h"
#include <iostream>
#include <stdexcept>

using namespace orbiter::vulkan;

void Check(bool passed, const char* failure)
{
    if (!passed) throw std::runtime_error(failure);
}

void Test(const std::filesystem::path& archive)
{
    EarthView view;
    view.radius = 6371000;
    view.camera.origin = {0, 3*view.radius, 0};
    view.camera.axes = {{{1, 0, 0}, {0, 0, 1}, {0, -1, 0}}};
    constexpr unsigned height = 10000; // resolve every archive level in this fixture
    const TileKey west{4,0,0}, westChild{5,0,0}, east{4,0,1};
    const TileKey eastChild{5,0,2}, inherited{5,0,3}, grandchild{6,0,4};
    CloudLayer cloud;
    cloud.Open(archive, 3000, 8, 8, nullptr);
    const auto full = cloud.Visible(view,height);
    Check(!full.at(west) && full.at(westChild) == westChild, "lost child of empty routing node");
    Check(!full.count({5,0,1}), "empty region has no supplying ancestor");
    Check(full.at(inherited) == east, "missing quadrant should inherit its parent");
    Check(full.at(grandchild) == grandchild, "lost fine data in sparse quadrant");

    const auto mesh = cloud.Load(inherited,*full.at(inherited),view.radius);
    Check(mesh.texture.pixels.at(0) == 42, "wrong DDS supplied inherited quadrant");
    const auto& first = mesh.vertices.front().uv;
    const auto& last = mesh.vertices.back().uv;
    Check(first[0] == .5f && first[1] == 0 && last[0] == 1 && last[1] == .5f,
        "inherited texture not mapped to the matching quadrant");
    Check(cloud.Load(westChild,westChild,view.radius).texture.pixels.at(0) == 41,
        "could not load fine tile from beneath empty parent");

    std::set<TileKey> resident{westChild,east,inherited,grandchild};
    auto drawn = CloudLayer::DrawList(full,resident);
    Check(drawn == std::set<TileKey>{westChild,east}, "partial finer cut overlaps or leaves holes");
    for (const auto& [key, source] : full) if (source) resident.insert(key);
    drawn = CloudLayer::DrawList(full,resident);
    Check(!drawn.count(east) && !drawn.count(eastChild) && drawn.count(grandchild) &&
        drawn.count(inherited) && drawn.count(westChild), "resident cut double draws or misses a patch");

    for (auto caps : {std::pair<int,unsigned>{4,8}, {8,4}}) {
        cloud.Open(archive, 3000, caps.first, caps.second, nullptr);
        const auto capped = cloud.Visible(view,height);
        Check(capped.size() == 1 && capped.at(east) == east, "cloud or surface cap not applied");
    }

    cloud.Open(archive, 3000, 5, 8, nullptr);
    const auto limited = cloud.Visible(view,height);
    Check(limited.count(eastChild) && !limited.count(grandchild), "archive level numbering mismatch");
    const auto probe = cloud.Visible(view,height,true);
    view.camera.axes[2] = {0,1,0};
    Check(probe.count(eastChild) && cloud.Visible(view,height,true) == probe,
        "a reflection probe must cover clouds behind its current face");
    Check(cloud.Visible(view,height).empty(), "requested tiles while viewing away from Earth");
}

int main(int argc, char** argv)
{
    if (argc != 2) return 1;
    try { Test(argv[1]); }
    catch (const std::exception& failure) { std::cerr << failure.what() << '\n'; return 1; }
}
