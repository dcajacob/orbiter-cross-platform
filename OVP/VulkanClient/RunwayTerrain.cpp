// Licensed under the MIT License
#include "RunwayTerrain.h"
#include "OrbiterPlanetData.h"
#include "ZTreeMgr.h"
#ifndef _WIN32
#include "Production/NativeInterpreterSdk.h"
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <exception>
#include <mutex>
#include <queue>
#include <thread>
#include <tuple>
#include <set>
#include <sstream>
#include <stdexcept>

namespace orbiter::vulkan {

struct TileTextureCache {
    static constexpr std::size_t capacity = 32;
    std::deque<std::pair<TileKey, TextureData>> entries;

    const TextureData* Find(const TileKey& key) const
    {
        for (const auto& [cachedKey, image] : entries) {
            if (cachedKey == key) return &image;
        }
        return nullptr;
    }

    void Put(const TileKey& key, const TextureData& image)
    {
        if (Find(key)) return;
        if (entries.size() >= capacity) entries.pop_front();
        entries.emplace_back(key, image);
    }
};

namespace {

constexpr double pi = 3.14159265358979323846;
constexpr int rootLevel = 4;
constexpr int detailLevel = 19;

VECTOR3 Cross(const VECTOR3& a, const VECTOR3& b)
{
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

int Rows(int level) { return 1 << (level - 4); }
double TileAngle(int level) { return pi / Rows(level); }
int WrapColumn(int level, int column)
{
    const auto columns = 2 * Rows(level);
    return (column % columns + columns) % columns;
}

TileKey At(int level, double lng, double lat)
{
    const auto angle = TileAngle(level);
    return {level, std::clamp(int(std::floor((pi / 2 - lat) / angle)), 0, Rows(level) - 1),
        WrapColumn(level, int(std::floor((std::remainder(lng, 2 * pi) + pi) / angle)))};
}

std::array<TileKey, 4> Children(const TileKey& key)
{
    return {{{key.level + 1, 2 * key.row, 2 * key.column},
        {key.level + 1, 2 * key.row, 2 * key.column + 1},
        {key.level + 1, 2 * key.row + 1, 2 * key.column},
        {key.level + 1, 2 * key.row + 1, 2 * key.column + 1}}};
}

VECTOR3 Radial(double lng, double lat)
{
    const double c = std::cos(lat);
    return {c * std::cos(lng), std::sin(lat), c * std::sin(lng)};
}

// Find the nearest point of the spherical latitude/longitude rectangle to the
// eye. This also works at the date line, poles and for the two hemisphere roots.
double ProjectedSize(const TileKey& key, double lng, double lat, double altitude, double radius,
    double focal, double horizonCosine, int maxLevel)
{
    if (key.level >= maxLevel) return 0;
    const double angle = TileAngle(key.level);
    const double mid = -pi + (key.column + 0.5) * angle;
    const double dlng = std::max(0.0, std::abs(std::remainder(lng - mid, 2 * pi)) - angle * 0.5);
    const double north = pi / 2 - key.row * angle;
    const double dx = std::cos(lat) * std::cos(dlng), dy = std::sin(lat);
    const double nearest = std::clamp(std::atan2(dy, dx), north - angle, north);
    const double cosine = std::clamp(dx * std::cos(nearest) + dy * std::sin(nearest), -1.0, 1.0);
    const double eyeRadius = radius + altitude;
    if (cosine < horizonCosine) return 0;
    const double range = std::sqrt(altitude * altitude + 2 * eyeRadius * radius * (1 - cosine));
    return radius * angle * focal / range;
}

bool HasArchiveChildren(ZTreeMgr& archive, const TileKey& parent)
{
    const auto idx = archive.Idx(parent.level, parent.row, parent.column);
    if (idx == UINT32_MAX || idx >= archive.TOC().size()) return false;
    const auto& node = archive.TOC()[idx];
    return std::any_of(std::begin(node.child), std::end(node.child),
        [](std::uint32_t child) { return child != UINT32_MAX; });
}

bool TileInView(const TileKey& key, const BodyView& view, double radius, double maxElevation, double* alignment)
{
    const double angle = TileAngle(key.level);
    const double lat = pi / 2 - (key.row + 0.5) * angle;
    const double lng = -pi + (key.column + 0.5) * angle;
    const VECTOR3 center = Scale(Radial(lng, lat), radius + 0.5 * maxElevation);
    const VECTOR3 offset = Subtract(center, view.camera.origin);
    const double cx = Dot(offset, view.camera.axes[0]);
    const double cy = Dot(offset, view.camera.axes[1]);
    const double cz = Dot(offset, view.camera.axes[2]);
    const double dist = std::sqrt(Dot(offset, offset));
    if (alignment) *alignment = dist > 1e-6 ? cz / dist : 1.0;
    if (key.level <= 5 || view.horizontal <= 0.0 || view.vertical <= 0.0) return true;
    const double halfDiag = std::min(pi, 0.5 * std::sqrt(2.0) * angle);
    const double bound = 2.0 * (radius + maxElevation) * std::sin(0.5 * halfDiag) + 1.5 * maxElevation;
    if (cz + bound < 0.0) return false;
    if (std::abs(view.horizontal * cx) > cz + bound * std::hypot(view.horizontal, 1.0)) return false;
    if (std::abs(view.vertical * cy) > cz + bound * std::hypot(view.vertical, 1.0)) return false;
    return true;
}

struct TileTexture {
    TextureData image;
    float u, v, scale;
};

TileTexture LoadTile(ZTreeMgr& archive, const std::filesystem::path& filename, const TileKey& key,
    TileTextureCache* cache = nullptr)
{
    for (int level = key.level, stride = 1; level >= 4; --level, stride *= 2) {
        const TileKey sourceKey{level, key.row / stride, key.column / stride};
        const auto idx = archive.Idx(sourceKey.level, sourceKey.row, sourceKey.column);
        if (idx == UINT32_MAX || archive.NodeSizeInflated(idx) == 0) continue;
        const float u = float(key.column % stride) / stride;
        const float v = float(key.row % stride) / stride;
        const float scale = 1.0f / stride;
        if (cache) {
            if (const auto* cached = cache->Find(sourceKey))
                return {*cached, u, v, scale};
        }
        unsigned char* raw = nullptr;
        const auto size = archive.ReadData(idx, &raw);
        const auto release = [&archive](unsigned char* ptr) { archive.ReleaseData(ptr); };
        const std::unique_ptr<unsigned char, decltype(release)> data(raw, release);
        if (!size) continue;
        const auto label = filename.string() + " [" + std::to_string(sourceKey.level) + "/" +
            std::to_string(sourceKey.row) + "/" + std::to_string(sourceKey.column) + "]";
        auto image = DecodeDds(std::vector<std::uint8_t>(raw, raw + size), label);
        GenerateTerrainMipChain(image);
        if (cache) cache->Put(sourceKey, image);
        return {std::move(image), u, v, scale};
    }
    throw std::runtime_error("Surface tile has no usable ancestor in " + filename.string());
}

void ExpandBc1MaskToRgba(TextureData& image)
{
    if (image.format != SDL_GPU_TEXTUREFORMAT_BC1_RGBA_UNORM || image.blockBytes != 8 || image.levels != 1 ||
        image.width < 4 || image.height < 4 || (image.width % 4) != 0 || (image.height % 4) != 0)
        return;
    const unsigned blocksX = image.width / 4;
    const unsigned blocksY = image.height / 4;
    if (image.pixels.size() < std::size_t(blocksX) * blocksY * 8) return;
    std::vector<std::uint8_t> rgba(std::size_t(image.width) * image.height * 4);
    const auto unpack565 = [](unsigned bits) -> std::array<int, 3> {
        const int r5 = int((bits >> 11) & 31);
        const int g6 = int((bits >> 5) & 63);
        const int b5 = int(bits & 31);
        return {(r5 << 3) | (r5 >> 2), (g6 << 2) | (g6 >> 4), (b5 << 3) | (b5 >> 2)};
    };
    for (unsigned by = 0; by < blocksY; ++by) {
        for (unsigned bx = 0; bx < blocksX; ++bx) {
            const auto* block = image.pixels.data() + (std::size_t(by) * blocksX + bx) * 8;
            const unsigned first = block[0] | (unsigned(block[1]) << 8);
            const unsigned second = block[2] | (unsigned(block[3]) << 8);
            const auto c0 = unpack565(first);
            const auto c1 = unpack565(second);
            std::array<std::array<std::uint8_t, 4>, 4> pal{};
            pal[0] = {std::uint8_t(c0[0]), std::uint8_t(c0[1]), std::uint8_t(c0[2]), 255};
            pal[1] = {std::uint8_t(c1[0]), std::uint8_t(c1[1]), std::uint8_t(c1[2]), 255};
            if (first > second) {
                pal[2] = {std::uint8_t((2 * c0[0] + c1[0] + 1) / 3), std::uint8_t((2 * c0[1] + c1[1] + 1) / 3),
                          std::uint8_t((2 * c0[2] + c1[2] + 1) / 3), 255};
                pal[3] = {std::uint8_t((c0[0] + 2 * c1[0] + 1) / 3), std::uint8_t((c0[1] + 2 * c1[1] + 1) / 3),
                          std::uint8_t((c0[2] + 2 * c1[2] + 1) / 3), 255};
            } else {
                pal[2] = {std::uint8_t((c0[0] + c1[0] + 1) / 2), std::uint8_t((c0[1] + c1[1] + 1) / 2),
                          std::uint8_t((c0[2] + c1[2] + 1) / 2), 255};
                pal[3] = {0, 0, 0, 0};
            }
            for (unsigned j = 0; j < 4; ++j) {
                const unsigned codes = block[4 + j];
                const unsigned y = by * 4 + j;
                for (unsigned i = 0; i < 4; ++i) {
                    const auto& c = pal[(codes >> (2 * i)) & 3];
                    auto* dst = rgba.data() + (std::size_t(y) * image.width + bx * 4 + i) * 4;
                    dst[0] = c[0]; dst[1] = c[1]; dst[2] = c[2]; dst[3] = c[3];
                }
            }
        }
    }
    image.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    image.blockBytes = 0;
    image.pixels = std::move(rgba);
}

std::optional<TileTexture> LoadOptionalMaskTile(ZTreeMgr* archive, const std::filesystem::path& filename,
    const TileKey& key, TileTextureCache* cache = nullptr)
{
    if (!archive) return {};
    for (int level = key.level, stride = 1; level >= 4; --level, stride *= 2) {
        const TileKey sourceKey{level, key.row / stride, key.column / stride};
        const auto idx = archive->Idx(sourceKey.level, sourceKey.row, sourceKey.column);
        if (idx == UINT32_MAX || archive->NodeSizeInflated(idx) == 0) continue;
        const float u = float(key.column % stride) / stride;
        const float v = float(key.row % stride) / stride;
        const float scale = 1.0f / stride;
        if (cache) {
            if (const auto* cached = cache->Find(sourceKey))
                return TileTexture{*cached, u, v, scale};
        }
        unsigned char* raw = nullptr;
        const auto size = archive->ReadData(idx, &raw);
        const auto release = [archive](unsigned char* ptr) { archive->ReleaseData(ptr); };
        const std::unique_ptr<unsigned char, decltype(release)> data(raw, release);
        if (!size) continue;
        const auto label = filename.string() + " [" + std::to_string(sourceKey.level) + "/" +
            std::to_string(sourceKey.row) + "/" + std::to_string(sourceKey.column) + "]";
        auto image = DecodeDds(std::vector<std::uint8_t>(raw, raw + size), label);
        // GenerateTerrainMipChain drops BC1 1-bit alpha on mip >= 1, turning ocean into land.
        ExpandBc1MaskToRgba(image);
        GenerateTerrainMipChain(image);
        if (cache) cache->Put(sourceKey, image);
        return TileTexture{std::move(image), u, v, scale};
    }
    return {};
}

} // namespace

// The worker owns its archive cursor. Jobs contain body-fixed geometry and
// sampled elevations, so no SDK or GPU calls cross threads.
class RunwayTerrain::Loader {
public:
    Loader(std::filesystem::path filename, std::filesystem::path maskFilename, std::filesystem::path imagery)
    {
        const unsigned workerCount = std::clamp<unsigned>(std::thread::hardware_concurrency() / 2, 2u, 4u);
        threads_.reserve(workerCount);
        for (unsigned i = 0; i < workerCount; ++i) {
            threads_.emplace_back([this, filename, maskFilename, imagery] {
                try {
                    auto archive = ZTreeMgr::OpenArchiveFile(filename, ZTreeMgr::LAYER_SURF);
                    std::unique_ptr<ZTreeMgr> maskArchive;
                    if (!maskFilename.empty() && std::filesystem::is_regular_file(maskFilename))
                        maskArchive = ZTreeMgr::OpenArchiveFile(maskFilename, ZTreeMgr::LAYER_MASK);
                    TileTextureCache cache;
                    TileTextureCache maskCache;
                    std::unique_lock lock(mutex_);
                    while (true) {
                        wake_.wait(lock, [this] { return stopping_ || !jobs_.empty(); });
                        if (stopping_) return;
                        Job job = std::move(jobs_.front());
                        jobs_.pop_front();
                        active_.insert(job.key);
                        lock.unlock();
                        Prepared result = BuildTile(std::move(job), *archive, filename, imagery, &cache,
                            maskArchive.get(), maskFilename, &maskCache);
                        lock.lock();
                        active_.erase(result.key);
                        if (wanted_.count(result.key)) ready_.push_back(std::move(result));
                        readyWake_.notify_all();
                    }
                } catch (...) {
                    std::lock_guard lock(mutex_);
                    error_ = std::current_exception();
                    readyWake_.notify_all();
                }
            });
        }
    }

    ~Loader()
    {
        {
            std::lock_guard lock(mutex_);
            stopping_ = true;
        }
        wake_.notify_all();
        readyWake_.notify_all();
        for (auto& thread : threads_) thread.join();
    }

    std::set<TileKey> Retarget(const std::set<TileKey>& wanted)
    {
        std::lock_guard lock(mutex_);
        std::set<TileKey> retained;
        const auto obsolete = [&](const auto& item) {
            if (!wanted.count(item.key)) return true;
            retained.insert(item.key);
            return false;
        };
        jobs_.erase(std::remove_if(jobs_.begin(), jobs_.end(), obsolete), jobs_.end());
        ready_.erase(std::remove_if(ready_.begin(), ready_.end(), obsolete), ready_.end());
        for (const auto& key : active_) retained.insert(key);
        wanted_ = wanted;
        return retained;
    }

    bool HasRoom(size_t limit = 24)
    {
        std::lock_guard lock(mutex_);
        if (error_) std::rethrow_exception(error_);
        return jobs_.size() + ready_.size() + active_.size() < limit;
    }

    void Submit(Job job)
    {
        {
            std::lock_guard lock(mutex_);
            jobs_.push_back(std::move(job));
        }
        wake_.notify_one();
    }

    std::optional<Prepared> Take()
    {
        std::lock_guard lock(mutex_);
        if (error_) std::rethrow_exception(error_);
        if (ready_.empty()) return {};
        Prepared tile = std::move(ready_.front());
        ready_.pop_front();
        return tile;
    }

    std::optional<Prepared> TakeBlocking()
    {
        std::unique_lock lock(mutex_);
        readyWake_.wait(lock, [this] {
            return error_ || !ready_.empty() || (jobs_.empty() && active_.empty());
        });
        if (error_) std::rethrow_exception(error_);
        if (ready_.empty()) return {};
        Prepared tile = std::move(ready_.front());
        ready_.pop_front();
        return tile;
    }

private:
    std::mutex mutex_;
    std::condition_variable wake_;
    std::condition_variable readyWake_;
    std::deque<Job> jobs_;
    std::deque<Prepared> ready_;
    std::set<TileKey> active_;
    std::set<TileKey> wanted_;
    std::exception_ptr error_;
    bool stopping_ = false;
    std::vector<std::thread> threads_;
};

RunwayTerrain::RunwayTerrain() = default;
RunwayTerrain::~RunwayTerrain()
{
    Close();
}

void RunwayTerrain::Open(OBJHANDLE body, const std::string& name, const std::filesystem::path& filename, const VECTOR3& origin)
{
    Close();
    body_ = body;
    bodyName_ = name;
    filename_ = filename;
    if (const char* path = SDL_getenv("ORBITER_VULKAN_KENNEDY_IMAGERY"); name == "Earth" && path && *path) {
        imagery_ = std::filesystem::path(path);
        if (!std::filesystem::is_directory(imagery_))
            throw std::runtime_error("Kennedy imagery directory does not exist: " + imagery_.string());
    }
    archive_ = ZTreeMgr::OpenArchiveFile(filename_, ZTreeMgr::LAYER_SURF);
    const auto candidateMask = filename_.parent_path() / "Mask.tree";
    if (std::filesystem::is_regular_file(candidateMask)) {
        maskFilename_ = candidateMask;
        maskArchive_ = ZTreeMgr::OpenArchiveFile(maskFilename_, ZTreeMgr::LAYER_MASK);
    }
    loader_ = std::make_unique<Loader>(filename_, maskFilename_, imagery_);
    elevationCache_ = InitTileCache(128);
    Reanchor(origin);
    const auto* maxLevPtr = static_cast<const oapi::UInt32*>(oapiGetObjectParam(body_, OBJPRM_PLANET_SURFACEMAXLEVEL));
    maxLevel_ = maxLevPtr ? std::clamp(int(*maxLevPtr), rootLevel, detailLevel) : detailLevel;
    const auto* maxElevPtr = static_cast<const double*>(oapiGetObjectParam(body_, OBJPRM_PLANET_MAXELEVATION));
    const auto* excessPtr = static_cast<const double*>(oapiGetObjectParam(body_, OBJPRM_PLANET_HORIZONEXCESS));
    const double bodyMaxElev = maxElevPtr ? *maxElevPtr : 0.0;
    const double horizonExcess = excessPtr ? *excessPtr : 0.002;
    maxElevation_ = std::max(9000.0, std::max(bodyMaxElev, radius_ * std::max(0.0015, horizonExcess)));
}

void RunwayTerrain::Reanchor(const VECTOR3& origin)
{
    double distance;
    oapiGlobalToEqu(body_, origin, &longitude_, &latitude_, &distance);
    radius_ = oapiGetSize(body_);
    altitude_ = oapiSurfaceElevationEx(body_, longitude_, latitude_, 0, elevationCache_);
    const auto slat = std::sin(latitude_);
    const auto clat = std::cos(latitude_);
    const auto slng = std::sin(longitude_);
    const auto clng = std::cos(longitude_);
    local_.axes = {{{-slng, 0, clng}, {clat * clng, slat, clat * slng}, {-slat * clng, clat, -slat * slng}}};
    local_.origin = Scale(local_.axes[1], radius_ + altitude_);
}

bool RunwayTerrain::NeedsReanchor(const VECTOR3& position) const
{
    // Keep the regional meshes in a well-conditioned float coordinate frame
    // during long flights and camera jumps, including across the antimeridian.
    const auto radial = ObjectFrame(body_).ToLocal(position);
    constexpr double cosTwoDegrees = 0.9993908270190958;
    return Dot(radial, local_.axes[1]) < cosTwoDegrees * std::sqrt(Dot(radial, radial));
}

void RunwayTerrain::Close()
{
    loader_.reset();
    sampling_.reset();
    tiles_.clear();
    archive_.reset();
    maskArchive_.reset();
    maskFilename_.clear();
    imagery_.clear();
    visible_.clear();
    wanted_.clear();
    pending_.clear();
    requested_ = {0, 0, 0};
    selectedAltitude_ = -1;
    selectedFocal_ = 0;
    hasLastEye_ = false;
    lastEye_ = {0, 0, 0};
    wantedForward_ = {0, 0, 0};
    prioritizedForward_ = {0, 0, 0};
    priorityImageryRemaining_ = 0;
    priorityInViewRemaining_ = 0;
    frameCounter_ = 0;
    if (elevationCache_) ReleaseTileCache(elevationCache_);
    elevationCache_ = nullptr;
    body_ = nullptr;
}

void RunwayTerrain::RetainTiles(Scene& scene, bool dropGrace)
{
    for (const auto& key : visible_) {
        if (auto it = tiles_.find(key); it != tiles_.end()) it->second.lastUsedFrame = frameCounter_;
    }
    for (const auto& key : wanted_) {
        if (auto it = tiles_.find(key); it != tiles_.end()) it->second.lastUsedFrame = frameCounter_;
    }
    std::set<TileKey> keep = wanted_;
    if (!dropGrace) {
        std::vector<std::pair<std::uint64_t, TileKey>> grace;
        for (const auto& [key, tile] : tiles_) {
            if (!visible_.count(key) && !wanted_.count(key))
                grace.emplace_back(tile.lastUsedFrame, key);
        }
        constexpr std::size_t maxGraceTiles = 256;
        if (grace.size() > maxGraceTiles) {
            std::partial_sort(grace.begin(), grace.begin() + maxGraceTiles, grace.end(),
                [](const auto& a, const auto& b) { return a.first > b.first; });
            grace.resize(maxGraceTiles);
        }
        for (const auto& entry : grace) keep.insert(entry.second);
    }
    scene.SelectTiles(body_, visible_, keep);
    for (auto it = tiles_.begin(); it != tiles_.end();) {
        if (visible_.count(it->first) || keep.count(it->first)) ++it;
        else it = tiles_.erase(it);
    }
}

void RunwayTerrain::CollectVisible(const TileKey& key, std::set<TileKey>& selected) const
{
    const auto children = Children(key);
    const auto ready = [this](const TileKey& child) { return tiles_.count(child) != 0; };
    if (key.level >= maxLevel_ || !wanted_.count(children.front()) ||
        !std::all_of(children.begin(), children.end(), ready)) {
        selected.insert(key);
        return;
    }
    for (const auto& child : children) CollectVisible(child, selected);
}

void RunwayTerrain::PrioritizePending(const BodyView& view, double longitude, double latitude,
    double altitude, double focal, double horizonCosine)
{
    struct ParentMeta {
        bool inView = false;
        bool hasNewImagery = false;
        bool isCameraParent = false;
        double score = 0.0;
    };
    std::map<TileKey, ParentMeta> parents;
    const bool hasImageryDir = !imagery_.empty();
    for (const auto& key : pending_) {
        const TileKey parent{key.level - 1, key.row / 2, key.column / 2};
        if (parents.count(parent)) continue;
        double alignment = 1.0;
        ParentMeta meta;
        meta.inView = TileInView(parent, view, radius_, maxElevation_, &alignment);
        meta.hasNewImagery = HasArchiveChildren(*archive_, parent) || (hasImageryDir && key.level >= 16);
        meta.isCameraParent = (parent == At(parent.level, longitude, latitude));
        meta.score = ProjectedSize(parent, longitude, latitude, altitude, radius_, focal, horizonCosine, maxLevel_)
            * (0.25 + 0.75 * std::max(0.0, alignment));
        parents.emplace(parent, meta);
    }
    const auto rank = [&](const TileKey& key) {
        const TileKey parent{key.level - 1, key.row / 2, key.column / 2};
        const auto& meta = parents.at(parent);
        return std::make_tuple(!meta.inView, !meta.hasNewImagery, key.level, !meta.isCameraParent, -meta.score,
            parent.row, parent.column, key.row, key.column);
    };
    std::sort(pending_.begin(), pending_.end(), [&](const TileKey& a, const TileKey& b) {
        return rank(a) < rank(b);
    });
    prioritizedForward_ = view.camera.axes[2];
    priorityImageryRemaining_ = size_t(std::count_if(pending_.begin(), pending_.end(), [&](const TileKey& key) {
        const TileKey parent{key.level - 1, key.row / 2, key.column / 2};
        const auto& meta = parents.at(parent);
        return meta.inView && meta.hasNewImagery;
    }));
    priorityInViewRemaining_ = size_t(std::count_if(pending_.begin(), pending_.end(), [&](const TileKey& key) {
        const TileKey parent{key.level - 1, key.row / 2, key.column / 2};
        return parents.at(parent).inView;
    }));
}

TerrainUpdate RunwayTerrain::Update(const BodyView& view, unsigned height, Scene& scene)
{
    ++frameCounter_;
    const auto& eye = view.camera.origin;
    const double longitude = std::atan2(eye.z, eye.x);
    const double latitude = std::atan2(eye.y, std::hypot(eye.x, eye.z));
    // LOD depends on clearance. Brighton Beach lies below the lunar datum.
    const double altitude = std::max(1.0, view.altitude - altitude_);
    const double focal = height * 0.5 * view.vertical;
    const double horizon = std::acos(radius_ / (radius_ + altitude))
                         + std::acos(radius_ / (radius_ + maxElevation_));
    const double horizonCosine = std::cos(horizon);
    // Quantize motion only for selection. Rendering always uses the exact eye.
    const int tracking = std::clamp(int(std::ceil(std::log2(radius_ * pi * focal /
        (std::max(100.0, altitude) * 510.0)))) + rootLevel + 1, rootLevel, maxLevel_);
    const auto center = At(tracking, longitude, latitude);
    const VECTOR3 eyeDelta = hasLastEye_ ? Subtract(eye, lastEye_) : VECTOR3{0, 0, 0};
    const bool hardCut = !hasLastEye_ ||
        (Dot(eyeDelta, eyeDelta) > 35000.0 * 35000.0 && oapiGetTimeAcceleration() <= 1.01);
    TerrainUpdate result;
    result.recentered = hardCut || !(center == requested_) || selectedAltitude_ < 0 ||
        std::abs(altitude - selectedAltitude_) > 0.1 * std::max(20.0, selectedAltitude_) ||
        std::abs(focal - selectedFocal_) > 0.05 * selectedFocal_ ||
        Dot(view.camera.axes[2], wantedForward_) < 0.85;
    const auto publish = [&](Prepared tile) {
        scene.StageTile(body_, tile.key, tile.mesh);
        result.imagery += tile.tile.regionalImagery;
        tile.tile.lastUsedFrame = frameCounter_;
        tiles_.emplace(tile.key, std::move(tile.tile));
        ++result.staged;
    };
    if (result.recentered) {
        wanted_.clear();
        // Refine the largest apparent patches first. Limit the resident target,
        // particularly near a pole where all longitude wedges meet.
        constexpr size_t maxDesiredTiles = 1024;
        std::priority_queue<std::pair<double, TileKey>> candidates;
        const auto consider = [&](const TileKey& key) {
            wanted_.insert(key);
            double pixels = ProjectedSize(key, longitude, latitude, altitude, radius_, focal, horizonCosine, maxLevel_);
            if (key.level >= 9) {
                double alignment = 1.0;
                const bool inView = TileInView(key, view, radius_, maxElevation_, &alignment);
                if (!inView && alignment < -0.15) pixels *= 0.55;
            }
            if (pixels > 510.0) candidates.emplace(pixels, key);
        };
        for (const auto& key : roots_) consider(key);
        while (!candidates.empty() && wanted_.size() + 4 <= maxDesiredTiles) {
            const auto parent = candidates.top().second;
            candidates.pop();
            for (const auto& child : Children(parent)) consider(child);
        }
        if (hardCut) visible_.clear();
        wantedForward_ = view.camera.axes[2];
        RetainTiles(scene, hardCut);
        selectedAltitude_ = altitude;
        selectedFocal_ = focal;
        const auto retained = loader_->Retarget(wanted_);
        if (hardCut || (sampling_ && !wanted_.count(sampling_->key))) sampling_.reset();

        for (const auto& key : roots_) {
            if (!tiles_.count(key)) publish(BuildTile(StartTile(key), *archive_, filename_, imagery_, nullptr,
                maskArchive_.get(), maskFilename_, nullptr));
        }
        pending_.clear();
        for (const auto& key : wanted_) {
            if (!tiles_.count(key) && !retained.count(key) && !(sampling_ && sampling_->key == key))
                pending_.push_back(key);
        }
        PrioritizePending(view, longitude, latitude, altitude, focal, horizonCosine);
        requested_ = center;

        if (hardCut && priorityInViewRemaining_ > 0 && !pending_.empty()) {
            size_t prewarmTarget = std::min<size_t>(priorityInViewRemaining_, 768);
            prewarmTarget = std::min(prewarmTarget, pending_.size());
            const auto parentOf = [](const TileKey& key) {
                return TileKey{key.level - 1, key.row / 2, key.column / 2};
            };
            while (prewarmTarget > 0 && prewarmTarget < pending_.size() &&
                parentOf(pending_[prewarmTarget]) == parentOf(pending_[prewarmTarget - 1])) {
                ++prewarmTarget;
            }
            size_t submitted = 0;
            std::set<TileKey> prewarmKeys;
            while (submitted < prewarmTarget || !prewarmKeys.empty()) {
                while (submitted < prewarmTarget && loader_->HasRoom(48)) {
                    const TileKey key = pending_.front();
                    pending_.pop_front();
                    if (priorityImageryRemaining_ > 0) --priorityImageryRemaining_;
                    if (priorityInViewRemaining_ > 0) --priorityInViewRemaining_;
                    Job job = StartTile(key);
                    const auto stride = size_t(job.tile.divisions + 1);
                    while (job.elevations.size() < stride * stride) SampleRow(job);
                    prewarmKeys.insert(key);
                    loader_->Submit(std::move(job));
                    ++submitted;
                }
                while (auto prepared = loader_->Take()) {
                    const TileKey doneKey = prepared->key;
                    publish(std::move(*prepared));
                    prewarmKeys.erase(doneKey);
                }
                if (!prewarmKeys.empty() && (submitted >= prewarmTarget || !loader_->HasRoom(48))) {
                    auto prepared = loader_->TakeBlocking();
                    if (!prepared) break;
                    const TileKey doneKey = prepared->key;
                    publish(std::move(*prepared));
                    prewarmKeys.erase(doneKey);
                }
            }
        }
    } else if (!pending_.empty() && Dot(view.camera.axes[2], prioritizedForward_) < 0.965) {
        PrioritizePending(view, longitude, latitude, altitude, focal, horizonCosine);
    }

    using Clock = std::chrono::steady_clock;
    const auto publishDeadline = Clock::now() + std::chrono::milliseconds(2);
    while (result.staged < 16 && (result.staged == 0 || Clock::now() < publishDeadline)) {
        auto prepared = loader_->Take();
        if (!prepared) break;
        publish(std::move(*prepared));
    }
    // The engine elevation service shares archive cursors and plugin filters
    // with the simulation. Sample one raster row at a time within the budget.
    const auto sampleDeadline = Clock::now() + std::chrono::milliseconds(
        priorityImageryRemaining_ > 0 || priorityInViewRemaining_ > 0 ? 4 : 2);
    while (Clock::now() < sampleDeadline && (sampling_ || !pending_.empty())) {
        if (!sampling_) {
            if (!loader_->HasRoom()) break;
            sampling_ = StartTile(pending_.front());
            pending_.pop_front();
            if (priorityImageryRemaining_ > 0) --priorityImageryRemaining_;
            if (priorityInViewRemaining_ > 0) --priorityInViewRemaining_;
        }
        SampleRow(*sampling_);
        const auto stride = size_t(sampling_->tile.divisions + 1);
        if (sampling_->elevations.size() == stride * stride) {
            loader_->Submit(std::move(*sampling_));
            sampling_.reset();
        }
    }

    const auto ready = [this](const TileKey& key) { return tiles_.count(key) != 0; };
    if ((result.recentered || result.staged) && std::all_of(roots_.begin(), roots_.end(), ready)) {
        std::set<TileKey> selected;
        for (const auto& root : roots_) CollectVisible(root, selected);
        result.switched = selected != visible_;
        if (result.switched) {
            visible_.swap(selected);
            RetainTiles(scene);
        }
    }
    if (result.recentered) {
        std::ostringstream message;
        message << clientName << " " << bodyName_ << " tiles: center " << center.level << '/' << center.row << '/' << center.column
                << ", " << visible_.size() << " visible, "
                << std::count_if(wanted_.begin(), wanted_.end(), [&](const TileKey& key) { return !tiles_.count(key); })
                << " waiting";
        SceneLog(message.str());
    }
    lastEye_ = eye;
    hasLastEye_ = true;
    return result;
}

RunwayTerrain::Job RunwayTerrain::StartTile(const TileKey& key) const
{
    const auto angle = TileAngle(key.level);
    const double west = -pi + key.column * angle;
    const double north = pi / 2 - key.row * angle;
    Job job{key, {}, {}, west, north, angle, radius_, maxLevel_};
    auto& tile = job.tile;
    tile.key = key;
    tile.origin = Scale(Radial(west + angle * 0.5, north - angle * 0.5), radius_);
    tile.divisions = key.level <= 6 || key.level == maxLevel_ ? 64 : 16;
    const auto stride = tile.divisions + 1;
    if (key.level <= 6) job.elevations.assign(stride * stride, 0.0);
    else job.elevations.reserve(stride * stride);
    return job;
}

void RunwayTerrain::SampleRow(Job& job)
{
    const auto steps = job.tile.divisions;
    const int row = int(job.elevations.size()) / (steps + 1);
    if (row > steps) return;
    const double eps = std::min(1e-11, job.angle * 1e-6);
    double lat = job.north - double(row) / steps * job.angle;
    if (row == 0) lat -= eps;
    else if (row == steps) lat += eps;
    const int level = job.key.level == job.maxLevel ? 0 : job.key.level + 3;
    for (int column = 0; column <= steps; ++column) {
        double lng = job.west + double(column) / steps * job.angle;
        if (column == 0) lng += eps;
        else if (column == steps) lng -= eps;
        lng = std::remainder(lng, 2 * pi);
        job.elevations.push_back(oapiSurfaceElevationEx(body_, lng, lat, level, elevationCache_));
    }
}

RunwayTerrain::Prepared RunwayTerrain::BuildTile(Job job, ZTreeMgr& archive,
    const std::filesystem::path& filename, const std::filesystem::path& imagery, TileTextureCache* cache,
    ZTreeMgr* maskArchive, const std::filesystem::path& maskFilename, TileTextureCache* maskCache)
{
    const auto& key = job.key;
    auto& tile = job.tile;
    TerrainMesh mesh;
    TileTexture texture;
    if (!imagery.empty() && key.level >= 16) {
        const auto override = imagery / std::to_string(key.level) / std::to_string(key.row)
            / (std::to_string(key.column) + ".dds");
        if (std::filesystem::is_regular_file(override)) {
            auto image = ReadDds(override);
            GenerateTerrainMipChain(image);
            texture = {std::move(image), 0, 0, 1};
            tile.regionalImagery = true;
        }
    }
    if (!tile.regionalImagery) texture = LoadTile(archive, filename, key, cache);
    mesh.texture = std::move(texture.image);
    if (auto mask = LoadOptionalMaskTile(maskArchive, maskFilename, key, maskCache)) {
        mesh.maskTexture = std::move(mask->image);
        const float ratio = mask->scale / texture.scale;
        mesh.maskUv = {ratio, ratio, mask->u - texture.u * ratio, mask->v - texture.v * ratio};
    }
    mesh.origin = tile.origin;
    const auto steps = tile.divisions;
    const auto stride = steps + 1;
    mesh.vertices.reserve(stride * stride + 4 * stride);
    mesh.indices.reserve(6 * steps * (steps + 4));
    std::vector<VECTOR3> ups(std::size_t(stride) * stride);

    for (int row = 0; row <= steps; ++row) {
        const auto v = double(row) / steps;
        const auto lat = job.north - v * job.angle;
        const auto clat = std::cos(lat), slat = std::sin(lat);
        for (int column = 0; column <= steps; ++column) {
            const auto u = double(column) / steps;
            const auto lng = std::remainder(job.west + u * job.angle, 2 * pi);
            const auto elevation = job.elevations[row * stride + column];
            const VECTOR3 up{clat * std::cos(lng), slat, clat * std::sin(lng)};
            ups[std::size_t(row) * stride + column] = up;
            const auto pos = Subtract(Scale(up, job.radius + elevation), tile.origin);
            if (key.level >= 9) tile.points.push_back({float(pos.x), float(pos.y), float(pos.z)});
            mesh.vertices.push_back({{float(pos.x), float(pos.y), float(pos.z)}, {float(up.x), float(up.y), float(up.z)},
                {texture.u + texture.scale * float(u), texture.v + texture.scale * float(v)}});
        }
    }
    if (key.level >= 7) {
        const auto at = [&](int r, int c) -> VECTOR3 {
            const auto& p = mesh.vertices[std::size_t(r) * stride + c].position;
            return {p[0], p[1], p[2]};
        };
        for (int row = 0; row <= steps; ++row) {
            const int r0 = std::max(0, row - 1);
            const int r1 = std::min(steps, row + 1);
            for (int col = 0; col <= steps; ++col) {
                const int c0 = std::max(0, col - 1);
                const int c1 = std::min(steps, col + 1);
                const auto dEast = Subtract(at(row, c1), at(row, c0));
                const auto dSouth = Subtract(at(r1, col), at(r0, col));
                VECTOR3 n = Cross(dEast, dSouth);
                const double len = std::sqrt(Dot(n, n));
                const auto& up = ups[std::size_t(row) * stride + col];
                if (len > 1e-6) {
                    const double sign = Dot(n, up) < 0.0 ? -1.0 : 1.0;
                    n = Scale(n, sign / len);
                    auto& v = mesh.vertices[std::size_t(row) * stride + col];
                    v.normal[0] = float(n.x);
                    v.normal[1] = float(n.y);
                    v.normal[2] = float(n.z);
                }
            }
        }
    }
    for (unsigned row = 0; row < unsigned(steps); ++row) {
        for (unsigned col = 0; col < unsigned(steps); ++col) {
            const auto a = row * stride + col;
            const auto b = a + stride;
            mesh.indices.insert(mesh.indices.end(), {a, a + 1, b, a + 1, b + 1, b});
        }
    }

    // Extend the edge below the surface to cover gaps between different LODs.
    const float skirt = float(std::max(30.0, 4 * job.radius * (1 - std::cos(job.angle / steps))
        + std::min(10000.0, 0.6 * job.radius * job.angle / steps)));
    const auto edge = [&mesh, &ups, steps, skirt](unsigned start, unsigned increment) {
        const auto first = unsigned(mesh.vertices.size());
        for (unsigned i = 0; i <= unsigned(steps); ++i) {
            const unsigned idx = start + increment * i;
            auto vertex = mesh.vertices[idx];
            const auto& up = ups[idx];
            for (int axis = 0; axis < 3; ++axis) {
                vertex.position[axis] -= skirt * float(up.data[axis]);
                vertex.normal[axis] = float(up.data[axis]);
            }
            mesh.vertices.push_back(vertex);
        }
        for (unsigned i = 0; i < unsigned(steps); ++i) {
            const auto a = start + increment * i;
            const auto b = first + i;
            mesh.indices.insert(mesh.indices.end(), {a, a + increment, b, a + increment, b + 1, b});
        }
    };
    edge(0, 1);
    edge(steps * stride, 1);
    edge(0, stride);
    edge(steps, stride);
    return {key, std::move(tile), std::move(mesh)};
}

double RunwayTerrain::Tile::Height(double lng, double lat, const SceneFrame& ground) const
{
    const double angle = TileAngle(key.level);
    const double west = -pi + key.column * angle, north = pi / 2 - key.row * angle;
    const double gx = std::clamp(std::remainder(lng - west, 2*pi) / angle * divisions, 0.0, double(divisions));
    const double gz = std::clamp((north - lat) / angle * divisions, 0.0, double(divisions));
    const auto col = std::min(int(gx), divisions - 1);
    const auto row = std::min(int(gz), divisions - 1);
    const auto u = gx - col;
    const auto v = gz - row;
    const auto stride = divisions + 1;
    const auto a = row * stride + col;
    const auto b = a + stride;
    const double offset = Dot(Subtract(origin, ground.origin), ground.axes[1]);
    const auto y = [&](int i) { const auto& p = points[i]; return Dot({p[0],p[1],p[2]}, ground.axes[1]); };
    if (u + v <= 1) return offset + (1 - u - v) * y(a) + u * y(a + 1) + v * y(b);
    return offset + (u + v - 1) * y(b + 1) + (1 - u) * y(b) + (1 - v) * y(a + 1);
}

const RunwayTerrain::Tile* RunwayTerrain::FindTile(double lng, double lat) const
{
    for (int level = maxLevel_; level >= 9; --level) {
        const auto key = At(level, lng, lat);
        if (visible_.count(key)) return &tiles_.at(key);
    }
    return nullptr;
}

void RunwayTerrain::ProjectShadow(const SceneFrame& ground, const SceneFrame& ship, const std::vector<Vertex>& vertices,
    std::vector<Vertex>& projected) const
{
    projected.clear();
    const auto origin = ground.ToLocal(ship.origin);
    // The terrain origin can be hundreds of kilometres behind a low-flying vessel.
    // Cull by height above the body's reference sphere, independently of reanchoring.
    const auto radial = local_.ToGlobal(origin);
    const double limit = radius_ + 100000.0;
    if (Dot(radial, radial) > limit * limit || Dot(radial, local_.axes[1]) <= 0) return;
    const auto sun = Subtract(ground.ToLocal(SunPosition()), origin);
    if (sun.y <= 0) return;
    const auto rayX = sun.x / sun.y;
    const auto rayZ = sun.z / sun.y;
    const SceneFrame localShip{origin, {{
        {Dot(ground.axes[0], ship.axes[0]), Dot(ground.axes[1], ship.axes[0]), Dot(ground.axes[2], ship.axes[0])},
        {Dot(ground.axes[0], ship.axes[1]), Dot(ground.axes[1], ship.axes[1]), Dot(ground.axes[2], ship.axes[1])},
        {Dot(ground.axes[0], ship.axes[2]), Dot(ground.axes[1], ship.axes[2]), Dot(ground.axes[2], ship.axes[2])}
    }}};
    const Tile* tile = nullptr;
    projected.reserve(vertices.size());
    for (const auto& vertex : vertices) {
        const auto p = localShip.ToGlobal({vertex.position[0], vertex.position[1], vertex.position[2]});
        double east = p.x, north = p.z, groundHeight = 0;
        for (int step = 0; step < 4; ++step) {
            const auto point = local_.ToGlobal({east, groundHeight, north});
            const double lng = std::atan2(point.z, point.x), lat = std::atan2(point.y, std::hypot(point.x, point.z));
            if (!tile || !(At(tile->key.level, lng, lat) == tile->key)) tile = FindTile(lng, lat);
            if (!tile) {
                // At sunrise or sunset the shadow may extend beyond visible terrain.
                projected.clear();
                return;
            }
            groundHeight = tile->Height(lng, lat, local_);
            if (step == 3) break;
            const double height = std::max(0.0, p.y - groundHeight);
            const double nextEast = p.x - height * rayX, nextNorth = p.z - height * rayZ;
            const bool converged = std::abs(nextEast - east) + std::abs(nextNorth - north) < 0.001;
            east = nextEast;
            north = nextNorth;
            if (converged) break;
        }
        const auto y = groundHeight + 0.025;
        projected.push_back({{float(east), float(y), float(north)}, {0, 1, 0}, {vertex.uv[0], vertex.uv[1]}});
    }
}

VECTOR3 RunwayTerrain::DrapeSurfaceTile(const VECTOR3& local) const
{
    // Orbiter exports legacy tile meshes on a sphere, without surface elevation.
    const auto point = local_.ToGlobal(local);
    const double lng = std::atan2(point.z, point.x);
    const double lat = std::atan2(point.y, std::hypot(point.x, point.z));
    const double elevation = oapiSurfaceElevationEx(body_, lng, lat, 0, elevationCache_);
    return local_.ToLocal(Scale(point, (radius_ + elevation) / std::sqrt(Dot(point, point))));
}

VECTOR3 RunwayTerrain::BasePosition(double lng, double lat) const
{
    const double c = std::cos(lat);
    return local_.ToLocal(Scale({c * std::cos(lng), std::sin(lat), c * std::sin(lng)}, radius_));
}

SceneFrame RunwayTerrain::BaseFrame(double lng, double lat) const
{
    const double slng = std::sin(lng), clng = std::cos(lng), slat = std::sin(lat), clat = std::cos(lat);
    // Orbiter base axes are south, up, east. Derive them from the configured
    // location so the very first paused frame also has a valid base pose.
    const std::array<VECTOR3, 3> axes = {{{clng*slat, -clat, slng*slat},
        {clng*clat, slat, slng*clat}, {-slng, 0, clng}}};
    const double elevation = oapiSurfaceElevationEx(body_, lng, lat, 0, elevationCache_);
    SceneFrame result;
    result.origin = local_.ToLocal(Scale(axes[1], radius_ + elevation));
    for (unsigned i = 0; i < 3; ++i)
        result.axes[i] = {Dot(axes[i], local_.axes[0]), Dot(axes[i], local_.axes[1]), Dot(axes[i], local_.axes[2])};
    return result;
}

double RunwayTerrain::LeafArea() const
{
    // Fraction of the two root rectangles covered by the selected leaves.
    double area = 0;
    for (const auto& key : visible_) area += std::ldexp(0.5, -2 * (key.level - rootLevel));
    return area;
}

size_t RunwayTerrain::DetailCount() const
{
    return std::count_if(visible_.begin(), visible_.end(), [this](const TileKey& key) { return key.level == maxLevel_; });
}

void PopulateAtmosphereView(OBJHANDLE body, const std::string& name, double radius, BodyView& view)
{
    if (!view.atmosphere) return;
#ifndef _WIN32
    using orbiter::production::RenderConfig;
    const double mu = Dot(view.camera.origin, view.sun) / std::max(1.0, radius + view.altitude);
    view.orbital = orbiter::graphics::EarthAppearance(body, radius, view.altitude, mu,
        *static_cast<const bool*>(RenderConfig(CFGPRM_ATMHAZE)),
        *static_cast<const bool*>(RenderConfig(CFGPRM_ATMFOG)));
#endif
    if (name == "Earth") {
        view.atmScatter = {0.0058f, 0.0135f, 0.0331f, 80.0f};
        view.atmColor = {0.46f, 0.67f, 0.86f, 8.0f};
        return;
    }
    const auto* atm = oapiGetPlanetAtmConstants(body);
    if (!atm) return;
    const auto* haze = static_cast<const VECTOR3*>(oapiGetObjectParam(body, OBJPRM_PLANET_HAZECOLOUR));
    VECTOR3 tint = haze ? *haze : atm->color0;
    const double peak = std::max({tint.x, tint.y, tint.z, 1e-4});
    tint = Scale(tint, 1.0 / peak);
    const double topKm = std::clamp((atm->horizonalt > 0.0 ? atm->horizonalt : atm->altlimit * 0.3) * 0.001, 15.0, 400.0);
    const double scaleKm = std::max(2.0, topKm * 0.12);
    const double density = std::clamp(std::log1p(std::max(0.0, atm->rho0)) / std::log1p(1.225), 0.12, 2.5);
    view.atmScatter = {
        float(0.025 * density * tint.x),
        float(0.025 * density * tint.y),
        float(0.025 * density * tint.z),
        float(topKm)
    };
    view.atmColor = {float(atm->color0.x), float(atm->color0.y), float(atm->color0.z), float(scaleKm)};
}

BodyView RunwayTerrain::View(unsigned width, unsigned height) const
{
    const auto body = ObjectFrame(body_);
    VECTOR3 camera;
    MATRIX3 rotation;
    oapiCameraGlobalPos(&camera);
    oapiCameraRotationMatrix(&rotation);
    BodyView view;
    view.body = body_;
    view.atmosphere = oapiPlanetHasAtmosphere(body_);
    view.camera.origin = body.ToLocal(camera);
    const auto axes = Axes(rotation);
    for (int i = 0; i < 3; ++i) view.camera.axes[i] = DirectionIn(body, axes[i]);
    view.ground = local_;
    const auto sun = body.ToLocal(SunPosition());
    view.sun = Scale(sun, 1.0 / std::sqrt(Dot(sun, sun)));
    const bool allowClouds =
#ifndef _WIN32
        *static_cast<const bool*>(orbiter::production::RenderConfig(CFGPRM_CLOUDS));
#else
        true;
#endif
    if (allowClouds && *static_cast<const bool*>(oapiGetObjectParam(body_, OBJPRM_PLANET_HASCLOUDS))) {
        view.cloudAltitude = *static_cast<const double*>(oapiGetObjectParam(body_, OBJPRM_PLANET_CLOUDALT));
        view.cloudRotation = *static_cast<const double*>(oapiGetObjectParam(body_, OBJPRM_PLANET_CLOUDROTATION));
        const bool cloudShadows =
#ifndef _WIN32
            *static_cast<const bool*>(orbiter::production::RenderConfig(CFGPRM_CLOUDSHADOWS));
#else
            true;
#endif
        view.cloudShadow = cloudShadows ? 1.0 - *static_cast<const float*>(oapiGetObjectParam(body_, OBJPRM_PLANET_CLOUDSHADOWCOL)) : 0.0;
    }
    view.radius = radius_;
    view.altitude = std::sqrt(Dot(view.camera.origin, view.camera.origin)) - radius_;
    view.vertical = 1.0 / std::tan(oapiCameraAperture());
    view.horizontal = view.vertical * height / width;
    PopulateAtmosphereView(body_, bodyName_, radius_, view);
    return view;
}

SceneFrame RunwayTerrain::Frame() const
{
    const auto body = ObjectFrame(body_);
    return {body.ToGlobal(local_.origin),
        {body.Rotate(local_.axes[0]), body.Rotate(local_.axes[1]), body.Rotate(local_.axes[2])}};
}

} // namespace orbiter::vulkan
