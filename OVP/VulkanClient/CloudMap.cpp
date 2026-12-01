// Licensed under the MIT License
#include "VulkanScene.h"
#include "ZTreeMgr.h"

#include <algorithm>
#include <condition_variable>
#include <exception>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <thread>

namespace orbiter::vulkan {

// Assemble real DDS tiles into a global map or a bounded high-resolution window.
static TextureData ReadRegion(ZTreeMgr& tree, const std::filesystem::path& file, int level,
                             unsigned north, unsigned west, unsigned rows, unsigned columns)
{
    const unsigned worldColumns = 2u << (level - 4);
    auto* archive = &tree;
    TextureData atlas;
    bool complete = true;
    for (unsigned row = 0; row < rows && complete; ++row) {
        for (unsigned col = 0; col < columns; ++col) {
            unsigned char* raw = nullptr;
            const auto size = archive->ReadData(level, north+row, (west+col) % worldColumns, &raw);
            const auto release = [&](unsigned char* p) { archive->ReleaseData(p); };
            std::unique_ptr<unsigned char, decltype(release)> bytes(raw, release);
            if (!size) { complete = false; break; }
            auto tile = DecodeDds({raw, raw + size}, file);
            if (tile.width != tile.height || tile.width > 8192 / columns || tile.height > 8192 / rows ||
                (tile.blockBytes && tile.width % 4)) { complete = false; break; }
            // The stock BC3 tiles are white with their density in alpha.
            // The alpha blocks are already valid BC4 blocks, so drop the
            // white colour before upload (8192 x 4096 becomes 16 MiB).
            const bool alphaBlocks = tile.format == SDL_GPU_TEXTUREFORMAT_BC3_RGBA_UNORM;
            const auto format = alphaBlocks ? SDL_GPU_TEXTUREFORMAT_BC4_R_UNORM : tile.format;
            if (row == 0 && col == 0) {
                atlas.width = tile.width * columns;
                atlas.height = tile.height * rows;
                atlas.format = format;
                atlas.blockBytes = alphaBlocks ? 8 : tile.blockBytes;
            }
            if (tile.width * columns != atlas.width || format != atlas.format) {
                complete = false;
                break;
            }
            const auto lines = tile.height / (tile.blockBytes ? 4 : 1);
            const auto stride = lines * (atlas.blockBytes ? atlas.blockBytes : 4);
            if (atlas.pixels.empty()) atlas.pixels.resize(std::size_t(stride) * columns * lines * rows);
            for (unsigned y = 0; y < lines; ++y) {
                auto* dest = atlas.pixels.data() + (std::size_t(row * lines + y) * columns + col) * stride;
                if (alphaBlocks) {
                    const auto* src = tile.pixels.data() + y * lines * 16;
                    for (unsigned x = 0; x < lines; ++x) std::copy_n(src + 16*x, 8, dest + 8*x);
                } else {
                    std::copy_n(tile.pixels.data() + y * stride, stride, dest);
                }
            }
        }
    }
    return complete ? std::move(atlas) : TextureData{};
}

TextureData ReadCloudMap(const std::filesystem::path& file, int maxLevel)
{
    const auto archive = ZTreeMgr::OpenArchiveFile(file, ZTreeMgr::LAYER_CLOUD);
    for (int level = std::min(maxLevel, 7); level >= 4; --level) {
        const unsigned rows = 1u << (level - 4);
        auto map = ReadRegion(*archive, file, level, 0, 0, rows, 2*rows);
        if (map.width) return map;
    }
    return {};
}

struct Scene::CloudDetailLoader {
    CloudDetailLoader(std::filesystem::path path, int level)
        : path_(std::move(path)), level_(level)
        , thread_([this] {
            try {
                auto archive = ZTreeMgr::OpenArchiveFile(path_, ZTreeMgr::LAYER_CLOUD);
                std::unique_lock lock(mutex_);
                while (true) {
                    wake_.wait(lock, [this] { return stopping_ || hasRequest_; });
                    if (stopping_) return;
                    const int north = reqNorth_;
                    const int west = reqWest_;
                    hasRequest_ = false;
                    lock.unlock();
                    auto tile = ReadRegion(*archive, path_, level_, north, west, 12, 12);
                    lock.lock();
                    ready_ = Result{north, west, std::move(tile)};
                }
            } catch (...) {
                std::lock_guard lock(mutex_);
                error_ = std::current_exception();
            }
        }) {}

    ~CloudDetailLoader()
    {
        {
            std::lock_guard lock(mutex_);
            stopping_ = true;
        }
        wake_.notify_one();
        thread_.join();
    }

    void Request(int north, int west)
    {
        {
            std::lock_guard lock(mutex_);
            if (hasLastRequest_ && north == lastNorth_ && west == lastWest_) return;
            hasLastRequest_ = true;
            reqNorth_ = lastNorth_ = north;
            reqWest_ = lastWest_ = west;
            hasRequest_ = true;
        }
        wake_.notify_one();
    }

    struct Result {
        int north = -1, west = -1;
        TextureData tile;
    };

    std::optional<Result> Take()
    {
        std::lock_guard lock(mutex_);
        if (error_) std::rethrow_exception(error_);
        if (!ready_) return {};
        auto result = std::move(*ready_);
        ready_.reset();
        return result;
    }

private:
    std::filesystem::path path_;
    int level_ = 0;
    std::mutex mutex_;
    std::condition_variable wake_;
    bool stopping_ = false;
    bool hasRequest_ = false;
    bool hasLastRequest_ = false;
    int reqNorth_ = -1, reqWest_ = -1;
    int lastNorth_ = -1, lastWest_ = -1;
    std::optional<Result> ready_;
    std::exception_ptr error_;
    std::thread thread_;
};

void Scene::UpdateCloudDetail(BodyView& view)
{
    const auto found = cloudMaps_.find(view.body);
    if (found == cloudMaps_.end() || view.altitude > 0.2*view.radius) return;
    auto& layer = found->second;
    if (layer.level < 8) return;
    constexpr int span = 12, step = 4;
    constexpr double pi = 3.14159265358979323846;
    const int rows = 1 << (layer.level - 4), columns = 2*rows;
    const auto& eye = view.camera.origin;
    const double longitude = std::atan2(eye.z, eye.x) + view.cloudRotation;
    const double latitude = std::asin(std::clamp(eye.y / std::sqrt(Dot(eye,eye)), -1.0, 1.0));
    const double u = 0.5 + longitude/(2*pi);
    const int col = int((u-std::floor(u))*columns);
    const int row = std::min(rows-1, int((0.5-latitude/pi)*rows));
    const int west = (columns+(col/step)*step+(step-span)/2) % columns;
    const int north = std::clamp((row/step)*step+(step-span)/2, 0, rows-span);
    if (!layer.loader) layer.loader = std::make_shared<CloudDetailLoader>(layer.path, layer.level);
    if (auto done = layer.loader->Take()) {
        auto* detail = done->tile.width ? UploadTexture(done->tile, true) : nullptr;
        if (layer.detail) SDL_ReleaseGPUTexture(device_, layer.detail);
        layer.detail = detail;
        layer.west = done->west;
        layer.north = done->north;
    }
    if (west != layer.west || north != layer.north)
        layer.loader->Request(north, west);
    const int relCol = (col - layer.west + columns) % columns;
    const bool inWindow = layer.detail && layer.west >= 0 && layer.north >= 0
        && relCol < span && row >= layer.north && row < layer.north + span;
    if (inWindow)
        view.cloudWindow = {float(layer.west)/columns, float(layer.north)/rows, float(columns)/span, float(rows)/span};
    else
        view.cloudWindow = {};
}

} // namespace orbiter::vulkan
