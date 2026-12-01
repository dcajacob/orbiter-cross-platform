// Licensed under the MIT License
#include "VulkanScene.h"
#ifndef _WIN32
#include "Config.h"
#include "Production/NativeGraphics.h"
#endif
#ifdef ORBITER_VULKAN_IMGUI
#include "imgui_impl_sdlgpu3.h"
#endif
#include "ShipShaders.h"
#include "SceneFrame.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>

namespace orbiter::vulkan {
namespace {

SDL_GPUShader* Shader(SDL_GPUDevice* device, const std::uint8_t* bytes, std::size_t size, SDL_GPUShaderStage stage, unsigned samplers, unsigned uniforms)
{
    SDL_GPUShaderCreateInfo info{};
    info.code = bytes;
    info.code_size = size;
    info.entrypoint = "main";
    info.format = SDL_GPU_SHADERFORMAT_SPIRV;
    info.stage = stage;
    info.num_samplers = samplers;
    info.num_uniform_buffers = uniforms;
    auto* shader = SDL_CreateGPUShader(device, &info);
    Require(shader != nullptr, "Create Vulkan shader");
    return shader;
}

SDL_GPUTransferBuffer* Upload(SDL_GPUDevice* device, const void* data, std::size_t size)
{
    if (!size || size > std::numeric_limits<Uint32>::max())
        throw std::runtime_error("Invalid GPU upload size");
    SDL_GPUTransferBufferCreateInfo info{};
    info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    info.size = static_cast<Uint32>(size);
    auto* buffer = SDL_CreateGPUTransferBuffer(device, &info);
    Require(buffer != nullptr, "Create Vulkan transfer buffer");
    auto* mapped = SDL_MapGPUTransferBuffer(device, buffer, false);
    if (!mapped) {
        SDL_ReleaseGPUTransferBuffer(device, buffer);
        Require(false, "Map Vulkan transfer buffer");
    }
    std::memcpy(mapped, data, size);
    SDL_UnmapGPUTransferBuffer(device, buffer);
    return buffer;
}

// Inward-facing left, right, bottom and top clip planes, in local terrain
// metres. The GPU performs the final near/far and per-triangle clipping.
using ViewPlanes = std::array<std::array<double, 4>, 4>;

ViewPlanes CameraPlanes(const SceneUniform& ground)
{
    ViewPlanes planes{};
    for (unsigned side = 0; side < planes.size(); ++side) {
        auto& plane = planes[side];
        for (unsigned i = 0; i < 4; ++i) {
            const auto* column = ground.projection + 4 * i;
            plane[i] = double(column[3]) + (side % 2 ? -double(column[side / 2]) : double(column[side / 2]));
        }
        // Expand by one metre to keep grazing bounds conservative.
        plane[3] += std::hypot(plane[0], plane[1], plane[2]);
    }
    return planes;
}

} // namespace

Scene::Scene() = default;

Scene::~Scene()
{
    Close();
}

void Scene::SetPlanet(const std::filesystem::path&, OBJHANDLE) {}

std::uint64_t Scene::GuiTexture(const TextureData* image)
{
    return reinterpret_cast<std::uintptr_t>(PanelTextureFor(image));
}

void Scene::Open(SDL_Window* window, bool trace, int requestedSamples)
{
    window_ = window;
    trace_ = trace;
    const char* debugEnv = SDL_getenv("ORBITER_VULKAN_DEBUG");
    const bool debugMode = debugEnv && std::strcmp(debugEnv, "1") == 0;
    device_ = SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_SPIRV, debugMode, "vulkan");
    Require(device_ != nullptr, "Create native Vulkan GPU device");
    Require(std::string(SDL_GetGPUDeviceDriver(device_)) == "vulkan", "Select Vulkan driver");
    Require(SDL_ClaimWindowForGPUDevice(device_, window_), "Create Vulkan swapchain");
    claimed_ = true;
#ifndef _WIN32
    if (const auto* config = orbiter::production::GetNativeRenderContext().configuration;
        config && config->CfgDevPrm.bNoVsync) {
        if (SDL_WindowSupportsGPUPresentMode(device_, window_, SDL_GPU_PRESENTMODE_IMMEDIATE))
            SDL_SetGPUSwapchainParameters(device_, window_, SDL_GPU_SWAPCHAINCOMPOSITION_SDR, SDL_GPU_PRESENTMODE_IMMEDIATE);
        else if (SDL_WindowSupportsGPUPresentMode(device_, window_, SDL_GPU_PRESENTMODE_MAILBOX))
            SDL_SetGPUSwapchainParameters(device_, window_, SDL_GPU_SWAPCHAINCOMPOSITION_SDR, SDL_GPU_PRESENTMODE_MAILBOX);
    }
#endif
    TextureData transparent;
    transparent.width = transparent.height = 1;
    transparent.pixels = {0, 0, 0, 0};
    emptyCloud_ = UploadTexture(transparent);
    TextureData defaultMask;
    defaultMask.width = defaultMask.height = 1;
    defaultMask.pixels = {0, 0, 0, 255};
    emptyMask_ = UploadTexture(defaultMask);

    SDL_GPUSamplerCreateInfo sampler{};
    sampler.min_filter = sampler.mag_filter = SDL_GPU_FILTER_LINEAR;
    sampler.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_LINEAR;
    sampler.address_mode_u = sampler.address_mode_v = sampler.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
    sampler.max_lod = 15;
    sampler_ = SDL_CreateGPUSampler(device_, &sampler);
    Require(sampler_ != nullptr, "Create Vulkan sampler");
    auto cloudSampler = sampler;
    cloudSampler.enable_anisotropy = true;
    cloudSampler.max_anisotropy = 8.0f;
    cloudSampler_ = SDL_CreateGPUSampler(device_, &cloudSampler);
    Require(cloudSampler_ != nullptr, "Create orbital cloud sampler");
    auto vesselSampler = sampler;
    vesselSampler.enable_anisotropy = true;
    vesselSampler.max_anisotropy = 4.0f;
    vesselSampler_ = SDL_CreateGPUSampler(device_, &vesselSampler);
    Require(vesselSampler_ != nullptr, "Create Vulkan vessel sampler");
    sampler.address_mode_u = sampler.address_mode_v = sampler.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    auto terrainSampler = sampler;
    terrainSampler.enable_anisotropy = true;
    terrainSampler.max_anisotropy = 8.0f;
    terrainSampler_ = SDL_CreateGPUSampler(device_, &terrainSampler);
    Require(terrainSampler_ != nullptr, "Create Vulkan terrain sampler");

    for (auto format : {SDL_GPU_TEXTUREFORMAT_D32_FLOAT_S8_UINT, SDL_GPU_TEXTUREFORMAT_D24_UNORM_S8_UINT}) {
        if (SDL_GPUTextureSupportsFormat(device_, format, SDL_GPU_TEXTURETYPE_2D, SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET)) {
            depthFormat_ = format;
            break;
        }
    }
    if (depthFormat_ == SDL_GPU_TEXTUREFORMAT_INVALID)
        throw std::runtime_error("Vulkan device has no supported depth and stencil format");
    shadowDepthFormat_ = depthFormat_;
    for (auto format : {SDL_GPU_TEXTUREFORMAT_D16_UNORM, SDL_GPU_TEXTUREFORMAT_D32_FLOAT, depthFormat_}) {
        if (SDL_GPUTextureSupportsFormat(device_, format, SDL_GPU_TEXTURETYPE_2D,
                SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER)) {
            shadowDepthFormat_ = format;
            break;
        }
    }

    const auto colorFormat = SDL_GetGPUSwapchainTextureFormat(device_, window_);
    samples_ = SDL_GPU_SAMPLECOUNT_1;
    for (auto count : {SDL_GPU_SAMPLECOUNT_8, SDL_GPU_SAMPLECOUNT_4, SDL_GPU_SAMPLECOUNT_2}) {
        if ((1 << count) <= requestedSamples && SDL_GPUTextureSupportsSampleCount(device_, colorFormat, count)
            && SDL_GPUTextureSupportsSampleCount(device_, depthFormat_, count)) {
            samples_ = count;
            break;
        }
    }
    SceneLog("Native Vulkan scene samples: " + std::to_string(1 << samples_)
        + " (requested " + std::to_string(requestedSamples) + ")");
    const auto release = [this](SDL_GPUShader* shader) { SDL_ReleaseGPUShader(device_, shader); };
    const auto shader = [&](const auto& code, SDL_GPUShaderStage stage, unsigned samplers, unsigned uniforms) {
        return std::unique_ptr<SDL_GPUShader, decltype(release)>(
            Shader(device_, code, sizeof(code), stage, samplers, uniforms), release);
    };
    const auto vertex = shader(Ship_vert, SDL_GPU_SHADERSTAGE_VERTEX, 0, 1);
    const auto fragment = shader(Ship_frag, SDL_GPU_SHADERSTAGE_FRAGMENT, 2, 2);
    const auto surface = shader(Earth_frag, SDL_GPU_SHADERSTAGE_FRAGMENT, 4, 2);
#ifndef _WIN32
    const auto fxVertex = shader(Effect_vert, SDL_GPU_SHADERSTAGE_VERTEX, 0, 1);
    const auto fxFragment = shader(Effect_frag, SDL_GPU_SHADERSTAGE_FRAGMENT, 1, 0);
    effectsAlpha_ = CreatePipeline(fxVertex.get(),fxFragment.get(),DrawPass::EffectAlpha);
    effectsAdd_ = CreatePipeline(fxVertex.get(),fxFragment.get(),DrawPass::EffectAdd);
#endif
    terrain_ = CreatePipeline(vertex.get(), surface.get(), DrawPass::Terrain);
    const auto skyVertex = shader(Sky_vert, SDL_GPU_SHADERSTAGE_VERTEX, 0, 0);
    const auto skyFragment = shader(Sky_frag, SDL_GPU_SHADERSTAGE_FRAGMENT, 2, 1);
    SDL_GPUColorTargetDescription skyColor{};
    skyColor.format = SDL_GetGPUSwapchainTextureFormat(device_, window_);
    SDL_GPUGraphicsPipelineCreateInfo sky{};
    sky.multisample_state.sample_count = samples_;
    sky.vertex_shader = skyVertex.get();
    sky.fragment_shader = skyFragment.get();
    sky.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    sky.depth_stencil_state.enable_depth_test = true;
    sky.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_GREATER_OR_EQUAL;
    sky.target_info.color_target_descriptions = &skyColor;
    sky.target_info.num_color_targets = 1;
    sky.target_info.has_depth_stencil_target = true;
    sky.target_info.depth_stencil_format = depthFormat_;
    sky_ = SDL_CreateGPUGraphicsPipeline(device_, &sky);
    Require(sky_ != nullptr, "Create Vulkan atmosphere pipeline");
    const auto starVertex = shader(Star_vert, SDL_GPU_SHADERSTAGE_VERTEX, 0, 1);
    const auto starFragment = shader(Star_frag, SDL_GPU_SHADERSTAGE_FRAGMENT, 0, 0);
    {
        SDL_GPUVertexBufferDescription starBuf{};
        starBuf.pitch = sizeof(Vertex);
        const SDL_GPUVertexAttribute starAttr[] = {
            {0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, offsetof(Vertex, position)},
            {1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, offsetof(Vertex, normal)},
            {2, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, offsetof(Vertex, uv)}
        };
        SDL_GPUColorTargetDescription starColor{};
        starColor.format = colorFormat;
        starColor.blend_state.enable_blend = true;
        starColor.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
        starColor.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
        starColor.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
        starColor.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
        starColor.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
        starColor.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
        SDL_GPUGraphicsPipelineCreateInfo starInfo{};
        starInfo.multisample_state.sample_count = samples_;
        starInfo.vertex_shader = starVertex.get();
        starInfo.fragment_shader = starFragment.get();
        starInfo.vertex_input_state = {&starBuf, 1, starAttr, 3};
        starInfo.primitive_type = SDL_GPU_PRIMITIVETYPE_POINTLIST;
        starInfo.depth_stencil_state.enable_depth_test = true;
        starInfo.depth_stencil_state.enable_depth_write = false;
        starInfo.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_GREATER_OR_EQUAL;
        starInfo.target_info.color_target_descriptions = &starColor;
        starInfo.target_info.num_color_targets = 1;
        starInfo.target_info.has_depth_stencil_target = true;
        starInfo.target_info.depth_stencil_format = depthFormat_;
        starPipeline_ = SDL_CreateGPUGraphicsPipeline(device_, &starInfo);
        Require(starPipeline_ != nullptr, "Create Vulkan celestial star pipeline");
    }
    const auto ringFragment = shader(Ring_frag, SDL_GPU_SHADERSTAGE_FRAGMENT, 1, 1);
    ringPipeline_ = CreatePipeline(vertex.get(), ringFragment.get(), DrawPass::Translucent, true);
    spherePipeline_ = CreatePipeline(vertex.get(), fragment.get(), DrawPass::Opaque, true);
    sphereCloudPipeline_ = CreatePipeline(vertex.get(), fragment.get(), DrawPass::Translucent, true);
    opaque_ = CreatePipeline(vertex.get(), fragment.get(), DrawPass::Opaque);
    mfd_ = CreatePipeline(vertex.get(), fragment.get(), DrawPass::CockpitMfd);
    hud_ = CreatePipeline(vertex.get(), fragment.get(), DrawPass::CockpitHud);
    translucent_ = CreatePipeline(vertex.get(), fragment.get(), DrawPass::Translucent);
    shadow_ = CreatePipeline(vertex.get(), fragment.get(), DrawPass::Shadow);
    const auto receiver = shader(Terrain_frag, SDL_GPU_SHADERSTAGE_FRAGMENT, 2, 0);
    pavement_ = CreatePipeline(vertex.get(), fragment.get(), DrawPass::Pavement);
    groundShadow_ = CreatePipeline(vertex.get(), receiver.get(), DrawPass::GroundShadow);
    pavementShadow_ = CreatePipeline(vertex.get(), receiver.get(), DrawPass::PavementShadow);

    const auto casterVertex = shader(BaseDepth_vert, SDL_GPU_SHADERSTAGE_VERTEX, 0, 1);
    const auto casterFragment = shader(BaseDepth_frag, SDL_GPU_SHADERSTAGE_FRAGMENT, 0, 0);
    SDL_GPUVertexBufferDescription positionBuffer{};
    positionBuffer.pitch = sizeof(Vertex);
    const SDL_GPUVertexAttribute position{0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, offsetof(Vertex, position)};
    SDL_GPUGraphicsPipelineCreateInfo caster{};
    caster.vertex_shader = casterVertex.get();
    caster.fragment_shader = casterFragment.get();
    caster.vertex_input_state = {&positionBuffer, 1, &position, 1};
    caster.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    caster.depth_stencil_state.enable_depth_test = caster.depth_stencil_state.enable_depth_write = true;
    caster.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_GREATER;
    caster.target_info.has_depth_stencil_target = true;
    caster.target_info.depth_stencil_format = shadowDepthFormat_;
    shadowMapPipeline_ = SDL_CreateGPUGraphicsPipeline(device_, &caster);
    Require(shadowMapPipeline_ != nullptr, "Create base shadow map pipeline");
    sampler.enable_compare = true;
    sampler.compare_op = SDL_GPU_COMPAREOP_GREATER_OR_EQUAL;
    shadowSampler_ = SDL_CreateGPUSampler(device_, &sampler);
    Require(shadowSampler_ != nullptr, "Create base shadow comparison sampler");
    const auto panelVertex = shader(Panel_vert, SDL_GPU_SHADERSTAGE_VERTEX, 0, 1);
    const auto panelFragment = shader(Panel_frag, SDL_GPU_SHADERSTAGE_FRAGMENT, 1, 1);
    OpenPanel(panelVertex.get(), panelFragment.get());
    const auto properties = SDL_GetGPUDeviceProperties(device_);
    const auto* name = SDL_GetStringProperty(properties, SDL_PROP_GPU_DEVICE_NAME_STRING, "unknown");
    SceneLog(std::string("Vulkan device: ") + name);
}

SDL_GPUGraphicsPipeline* Scene::CreatePipeline(SDL_GPUShader* vertex, SDL_GPUShader* fragment, DrawPass kind, bool doubleSided)
{
    const bool decal = kind == DrawPass::Pavement || kind == DrawPass::PavementShadow;
    const bool projected = kind == DrawPass::GroundShadow || kind == DrawPass::PavementShadow;
    const bool additive = kind == DrawPass::EffectAdd || kind == DrawPass::CockpitHud;
    const bool cockpitMfd = kind == DrawPass::CockpitMfd;
    const bool blend = kind == DrawPass::EffectAlpha || additive || decal || projected || kind == DrawPass::Translucent || kind == DrawPass::Shadow || cockpitMfd;
    SDL_GPUVertexBufferDescription buffer{};
    buffer.pitch = sizeof(Vertex);
    const SDL_GPUVertexAttribute attributes[] = {
        {0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, offsetof(Vertex, position)},
        {1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, offsetof(Vertex, normal)},
        {2, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, offsetof(Vertex, uv)}
    };
    SDL_GPUColorTargetDescription target{};
    target.format = SDL_GetGPUSwapchainTextureFormat(device_, window_);
    target.blend_state.enable_blend = blend;
    target.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
    target.blend_state.dst_color_blendfactor = additive ? SDL_GPU_BLENDFACTOR_ONE : SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    target.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
    target.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    target.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    target.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;

    SDL_GPUGraphicsPipelineCreateInfo info{};
    info.multisample_state.sample_count = samples_;
    info.vertex_shader = vertex;
    info.fragment_shader = fragment;
    info.vertex_input_state = {&buffer, 1, attributes, 3};
    info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    // Stock ship panels supply separate front and back faces at the same positions.
    const bool ship = kind == DrawPass::Opaque || kind == DrawPass::Translucent;
    info.rasterizer_state.cull_mode = (ship && !doubleSided) ? SDL_GPU_CULLMODE_BACK : SDL_GPU_CULLMODE_NONE;
    info.rasterizer_state.front_face = SDL_GPU_FRONTFACE_CLOCKWISE;
    info.depth_stencil_state.enable_depth_test = true;
    info.depth_stencil_state.enable_depth_write = !blend || kind == DrawPass::Pavement;
    if (decal || kind == DrawPass::Shadow) {
        info.rasterizer_state.enable_depth_bias = true;
        info.rasterizer_state.depth_bias_constant_factor = 2.0f;
        info.rasterizer_state.depth_bias_slope_factor = 1.0f;
    }
    info.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_GREATER_OR_EQUAL;
    if (kind == DrawPass::Shadow || projected) {
        // Blend once per pixel even when several projected triangles overlap.
        const SDL_GPUStencilOpState stamp{
            SDL_GPU_STENCILOP_KEEP, SDL_GPU_STENCILOP_REPLACE, SDL_GPU_STENCILOP_KEEP, SDL_GPU_COMPAREOP_NOT_EQUAL};
        info.depth_stencil_state.front_stencil_state = info.depth_stencil_state.back_stencil_state = stamp;
        info.depth_stencil_state.compare_mask = info.depth_stencil_state.write_mask = projected ? 2 : 1;
        info.depth_stencil_state.enable_stencil_test = true;
    }
    info.target_info.color_target_descriptions = &target;
    info.target_info.num_color_targets = 1;
    info.target_info.depth_stencil_format = depthFormat_;
    info.target_info.has_depth_stencil_target = true;
    auto* pipeline = SDL_CreateGPUGraphicsPipeline(device_, &info);
    Require(pipeline != nullptr, "Create Vulkan mesh pipeline");
    return pipeline;
}

void Scene::ResizeDepth(unsigned width, unsigned height)
{
    if (depth_ && width == width_ && height == height_) return;
    SDL_GPUTextureCreateInfo info{};
    info.type = SDL_GPU_TEXTURETYPE_2D;
    info.format = depthFormat_;
    info.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET;
    info.width = width;
    info.height = height;
    info.layer_count_or_depth = info.num_levels = 1;
    info.sample_count = samples_;
    auto* depth = SDL_CreateGPUTexture(device_, &info);
    Require(depth != nullptr, "Create Vulkan depth image");
    SDL_GPUTexture* color = nullptr;
    if (samples_ != SDL_GPU_SAMPLECOUNT_1) {
        info.format = SDL_GetGPUSwapchainTextureFormat(device_, window_);
        info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
        color = SDL_CreateGPUTexture(device_, &info);
        if (!color) {
            SDL_ReleaseGPUTexture(device_, depth);
            Require(false, "Create multisampled Vulkan color target");
        }
    }
    if (depth_) SDL_ReleaseGPUTexture(device_, depth_);
    if (sceneColor_) SDL_ReleaseGPUTexture(device_, sceneColor_);
    depth_ = depth;
    sceneColor_ = color;
    width_ = width;
    height_ = height;
}

SDL_GPUCopyPass* Scene::UploadPass()
{
    if (!uploadCommands_) {
        uploadCommands_ = SDL_AcquireGPUCommandBuffer(device_);
        Require(uploadCommands_ != nullptr, "Acquire Vulkan upload commands");
    }
    if (!uploadPass_) uploadPass_ = SDL_BeginGPUCopyPass(uploadCommands_);
    return uploadPass_;
}

SDL_GPUBuffer* Scene::UploadBuffer(SDL_GPUBufferUsageFlags usage, const void* data, std::size_t size)
{
    auto* pass = UploadPass();
    auto* transfer = Upload(device_, data, size);
    const SDL_GPUBufferCreateInfo info{usage, static_cast<Uint32>(size), 0};
    auto* buffer = SDL_CreateGPUBuffer(device_, &info);
    if (!buffer) {
        SDL_ReleaseGPUTransferBuffer(device_, transfer);
        Require(false, "Allocate Vulkan buffer");
    }
    const SDL_GPUTransferBufferLocation source{transfer, 0};
    const SDL_GPUBufferRegion target{buffer, 0, info.size};
    SDL_UploadToGPUBuffer(pass, &source, &target, false);
    SDL_ReleaseGPUTransferBuffer(device_, transfer);
    return buffer;
}

namespace {
void UploadTextureLevels(SDL_GPUDevice* device, SDL_GPUCopyPass* pass, SDL_GPUTexture* image,
    const TextureData& texture, bool cycle)
{
    auto* transfer = Upload(device, texture.pixels.data(), texture.pixels.size());
    auto width = texture.width;
    auto height = texture.height;
    SDL_GPUTextureTransferInfo source{};
    source.transfer_buffer = transfer;
    for (unsigned level = 0; level < texture.levels; ++level) {
        SDL_GPUTextureRegion region{};
        region.texture = image;
        region.mip_level = level;
        region.w = width;
        region.h = height;
        region.d = 1;
        SDL_UploadToGPUTexture(pass, &source, &region, cycle && level == 0);
        source.offset += LevelSize(texture, width, height);
        width = std::max(1u, width / 2);
        height = std::max(1u, height / 2);
    }
    SDL_ReleaseGPUTransferBuffer(device, transfer);
}
} // namespace

void Scene::UpdateTexture(SDL_GPUTexture* image, const TextureData& texture)
{
    if (image) UploadTextureLevels(device_, UploadPass(), image, texture, true);
}

SDL_GPUTexture* Scene::UploadTexture(const TextureData& texture, bool completeMipChain)
{
    auto* pass = UploadPass();
    SDL_GPUTextureCreateInfo info{};
    info.type = SDL_GPU_TEXTURETYPE_2D;
    info.format = texture.format;
    info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
    info.width = texture.width;
    info.height = texture.height;
    info.layer_count_or_depth = 1;
    info.num_levels = texture.levels;
    auto* image = SDL_CreateGPUTexture(device_, &info);
    Require(image != nullptr, "Allocate Vulkan texture");
    UploadTextureLevels(device_, pass, image, texture, false);
    const unsigned levels = completeMipChain ? MipCount(texture.width, texture.height) : texture.levels;
    if (texture.levels == levels) return image;

    // Many stock skins contain only a BC-compressed base level. BC images
    // cannot be render targets. Preserve the supplied levels and filter the
    // missing tail once on upload into a renderable RGBA texture.
    info.format = texture.format == SDL_GPU_TEXTUREFORMAT_BC4_R_UNORM
        ? SDL_GPU_TEXTUREFORMAT_R8_UNORM : SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    info.usage |= SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
    info.num_levels = levels;
    auto* chain = SDL_CreateGPUTexture(device_, &info);
    if (!chain) {
        SDL_ReleaseGPUTexture(device_, image);
        Require(false, "Allocate Vulkan vessel mip chain");
    }
    SDL_EndGPUCopyPass(uploadPass_);
    uploadPass_ = nullptr;
    for (unsigned level = 0; level < levels; ++level) {
        const bool authored = level < texture.levels;
        const auto sourceLevel = authored ? level : level - 1;
        SDL_GPUBlitInfo blit{};
        blit.source.texture = authored ? image : chain;
        blit.source.mip_level = sourceLevel;
        blit.source.w = std::max(1u, texture.width >> sourceLevel);
        blit.source.h = std::max(1u, texture.height >> sourceLevel);
        blit.destination.texture = chain;
        blit.destination.mip_level = level;
        blit.destination.w = std::max(1u, texture.width >> level);
        blit.destination.h = std::max(1u, texture.height >> level);
        blit.load_op = SDL_GPU_LOADOP_DONT_CARE;
        blit.filter = authored ? SDL_GPU_FILTER_NEAREST : SDL_GPU_FILTER_LINEAR;
        SDL_BlitGPUTexture(uploadCommands_, &blit);
    }
    SDL_ReleaseGPUTexture(device_, image);
    return chain;
}

void Scene::SetStars(const std::vector<Vertex>& stars)
{
    if (!device_) return;
    if (starsBuffer_) {
        SDL_ReleaseGPUBuffer(device_, starsBuffer_);
        starsBuffer_ = nullptr;
    }
    starCount_ = 0;
    if (stars.empty()) return;
    starsBuffer_ = UploadBuffer(SDL_GPU_BUFFERUSAGE_VERTEX, stars.data(), stars.size() * sizeof(Vertex));
    starCount_ = unsigned(stars.size());
}

void Scene::SetLegacyBody(OBJHANDLE handle, const SceneMesh& mesh)
{
    if (!device_ || mesh.indices.empty()) return;
    auto& gpu = legacyBodies_[handle];
    Release(gpu);
    UploadMesh(mesh, gpu, false);
}

void Scene::SetLegacyCloud(OBJHANDLE handle, const SceneMesh& mesh)
{
    if (!device_ || mesh.indices.empty()) return;
    auto& gpu = legacyClouds_[handle];
    Release(gpu);
    UploadMesh(mesh, gpu, false);
}

void Scene::SetPlanetaryRing(OBJHANDLE handle, const SceneMesh& mesh)
{
    if (!device_ || mesh.indices.empty()) return;
    auto& gpu = planetaryRings_[handle];
    Release(gpu);
    UploadMesh(mesh, gpu, false);
}

void Scene::RemoveLegacyBody(OBJHANDLE handle) noexcept
{
    if (!device_) return;
    if (auto it = legacyBodies_.find(handle); it != legacyBodies_.end()) {
        Release(it->second);
        legacyBodies_.erase(it);
    }
    if (auto it = legacyClouds_.find(handle); it != legacyClouds_.end()) {
        Release(it->second);
        legacyClouds_.erase(it);
    }
    if (auto it = planetaryRings_.find(handle); it != planetaryRings_.end()) {
        Release(it->second);
        planetaryRings_.erase(it);
    }
}

void Scene::SetShip(OBJHANDLE handle, const SceneMesh& mesh)
{
    RemoveShip(handle);
    if (mesh.indices.empty()) return;
    auto& ship = ships_[handle];
    UploadMesh(mesh, ship.mesh, true);
    std::vector<std::uint32_t> casters;
    for (const auto& group : mesh.groups) {
        if (!group.castsShadow) continue;
        const auto first = mesh.indices.begin() + group.firstIndex;
        casters.insert(casters.end(), first, first + group.indexCount);
    }
    ship.shadowIndexCount = Uint32(casters.size());
    if (!casters.empty() && casters.size() < mesh.indices.size())
        ship.shadowIndices = UploadBuffer(SDL_GPU_BUFFERUSAGE_INDEX, casters.data(),
            casters.size() * sizeof(casters.front()));
    ship.vertexBytes = Uint32(mesh.vertices.size() * sizeof(Vertex));
}

void Scene::UploadMesh(const SceneMesh& mesh, GpuMesh& dest, bool vesselSkin)
{
    dest.sampler = vesselSkin ? vesselSampler_ : sampler_;
    dest.vertices = UploadBuffer(SDL_GPU_BUFFERUSAGE_VERTEX, mesh.vertices.data(), mesh.vertices.size() * sizeof(Vertex));
    dest.indices = UploadBuffer(SDL_GPU_BUFFERUSAGE_INDEX, mesh.indices.data(), mesh.indices.size() * sizeof(std::uint32_t));
    TextureData white;
    white.width = white.height = 1;
    white.pixels.assign(4, 255);
    dest.textures.reserve(mesh.textures.size());
    for (auto* texture : mesh.textures) {
        if (vesselSkin && texture && texture->path.filename() == "dg_flightdeck.dds") {
            const auto path = texture->path.parent_path() / "dg_flightdeck_surface.dds";
            std::error_code ec;
            if (std::filesystem::is_regular_file(path, ec)) {
                dest.flightdeckFinish = UploadTexture(ReadDds(path), true);
                dest.flightdeckSlot = unsigned(dest.textures.size());
            }
        }
        dest.textures.push_back(UploadTexture(texture ? *texture : white, vesselSkin));
    }
    dest.groups = mesh.groups;
    if (dest.flightdeckFinish) {
        for (auto& group : dest.groups) {
            if (group.textureIndex == dest.flightdeckSlot)
                group.material.ambient[3] = group.material.ambient[3] == 3.0f ? 5.0f : 4.0f;
        }
    }
}

Scene::Bounds::Bounds()
{
    low.fill(std::numeric_limits<float>::max());
    high.fill(std::numeric_limits<float>::lowest());
}

void Scene::Bounds::Include(const Vertex& vertex)
{
    for (unsigned axis = 0; axis < 3; ++axis) {
        low[axis] = std::min(low[axis], vertex.position[axis]);
        high[axis] = std::max(high[axis], vertex.position[axis]);
    }
}

bool Scene::Bounds::InView(const ViewPlanes& planes) const
{
    for (const auto& plane : planes) {
        // If even the furthest corner is outside, the whole tile is clipped.
        double distance = plane[3];
        for (unsigned axis = 0; axis < 3; ++axis)
            distance += plane[axis] * (plane[axis] < 0 ? low[axis] : high[axis]);
        if (distance < 0) return false;
    }
    return true;
}

bool Scene::Bounds::InShadowFootprint(const std::array<float, 16>& m) const
{
    if (low[0] > high[0]) return false;
    // Project this receiver's bounds onto the shadow map. Only overlapping
    // terrain tiles and base surfaces need a second draw.
    for (unsigned row = 0; row < 2; ++row) {
        float minimum = m[12 + row], maximum = minimum;
        for (int axis = 0; axis < 3; ++axis) {
            const float a = m[4 * axis + row] * low[axis];
            const float b = m[4 * axis + row] * high[axis];
            minimum += std::min(a, b);
            maximum += std::max(a, b);
        }
        if (maximum < 0 || minimum > 1) return false;
    }
    return true;
}

void Scene::AddBase(unsigned index, const SceneMesh& mesh, bool shadows)
{
    RemoveBase(index);
    auto& base = bases_.try_emplace(index).first->second;
    if (mesh.indices.empty()) return;
    UploadMesh(mesh, base.mesh, false);
    // Stock structures often split one surface into many consecutive groups.
    // Coalesce identical draw states without changing triangle or blending order.
    base.mesh.groups.clear();
    for (const auto& group : mesh.groups) {
        if (!base.mesh.groups.empty()) {
            auto& last = base.mesh.groups.back();
            if (last.firstIndex + last.indexCount == group.firstIndex && last.pass == group.pass &&
                last.textureIndex == group.textureIndex && last.material.diffuse == group.material.diffuse &&
                last.material.ambient == group.material.ambient && last.material.emission == group.material.emission &&
                last.material.specular == group.material.specular) {
                last.indexCount += group.indexCount;
                continue;
            }
        }
        base.mesh.groups.push_back(group);
    }
    for (const auto& group : mesh.groups) {
        if (group.pass != DrawPass::BaseTile && group.pass != DrawPass::Pavement) continue;
        for (unsigned i = group.firstIndex; i < group.firstIndex + group.indexCount; ++i)
            base.surfaces.Include(mesh.vertices[mesh.indices[i]]);
    }
    if (!shadows) return;
    std::vector<std::uint32_t> indices;
    for (const auto& group : mesh.groups) {
        if (!group.castsShadow) continue;
        const auto begin = mesh.indices.begin() + group.firstIndex;
        indices.insert(indices.end(), begin, begin + group.indexCount);
    }
    if (indices.empty()) return;
    for (const auto index : indices) base.casters.Include(mesh.vertices[index]);
    base.casterIndices = UploadBuffer(SDL_GPU_BUFFERUSAGE_INDEX, indices.data(), indices.size() * sizeof(indices[0]));
    base.casterCount = unsigned(indices.size());
    SDL_GPUTextureCreateInfo map{};
    map.type = SDL_GPU_TEXTURETYPE_2D;
    map.format = shadowDepthFormat_;
    map.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
    map.width = map.height = 4096;
    map.layer_count_or_depth = map.num_levels = 1;
    base.shadowMap = SDL_CreateGPUTexture(device_, &map);
    Require(base.shadowMap != nullptr, "Allocate base shadow map");
}

void Scene::PrepareBaseShadow(SDL_GPUCommandBuffer* commands, Base& base, const SceneUniform& ground)
{
    base.sunlit = base.shadowMap && ground.light[1] >= 0.07f;
    if (!base.sunlit) return;
    const float sx = ground.light[0] / ground.light[1], sz = ground.light[2] / ground.light[1];
    // Reuse the map until the tip of the highest shadow moves by about half a metre.
    const float height = base.casters.high[1] - base.casters.low[1] + 2;
    if (!base.mapValid || std::max(std::abs(sx - base.slopeX), std::abs(sz - base.slopeZ)) * height > 0.5f) {
        for (unsigned axis : {0u, 2u}) {
            const auto row = axis / 2;
            const float slope = axis == 0 ? sx : sz;
            const float a = slope * base.casters.low[1], b = slope * base.casters.high[1];
            const float lo = base.casters.low[axis] - std::max(a, b) - 2;
            const float hi = base.casters.high[axis] - std::min(a, b) + 2;
            base.transform[4 * axis + row] = 1 / (hi - lo);
            base.transform[4 + row] = -slope / (hi - lo);
            base.transform[12 + row] = -lo / (hi - lo);
        }
        base.transform[6] = 1 / height;
        base.transform[14] = (1 - base.casters.low[1]) / height;
        base.transform[15] = 1;
        SDL_GPUDepthStencilTargetInfo target{};
        target.texture = base.shadowMap;
        target.load_op = SDL_GPU_LOADOP_CLEAR;
        target.store_op = SDL_GPU_STOREOP_STORE;
        auto* pass = SDL_BeginGPURenderPass(commands, nullptr, 0, &target);
        SDL_BindGPUGraphicsPipeline(pass, shadowMapPipeline_);
        SDL_PushGPUVertexUniformData(commands, 0, base.transform.data(), sizeof(base.transform));
        const SDL_GPUBufferBinding vb{base.mesh.vertices, 0}, ib{base.casterIndices, 0};
        SDL_BindGPUVertexBuffers(pass, 0, &vb, 1);
        SDL_BindGPUIndexBuffer(pass, &ib, SDL_GPU_INDEXELEMENTSIZE_32BIT);
        SDL_DrawGPUIndexedPrimitives(pass, base.casterCount, 1, 0, 0, 0);
        SDL_EndGPURenderPass(pass);
        base.slopeX = sx;
        base.slopeZ = sz;
        base.mapValid = mapUpdated_ = true;
    }
}

void Scene::Release(GroundTile& tile) noexcept
{
    if (tile.vertices) SDL_ReleaseGPUBuffer(device_, tile.vertices);
    if (tile.indices) SDL_ReleaseGPUBuffer(device_, tile.indices);
    if (tile.texture) SDL_ReleaseGPUTexture(device_, tile.texture);
    if (tile.maskTexture) SDL_ReleaseGPUTexture(device_, tile.maskTexture);
}

void Scene::SetCloudMap(OBJHANDLE body, const TextureData& cloud, const std::filesystem::path& path, int maxLevel)
{
    if (auto it = cloudMaps_.find(body); it != cloudMaps_.end()) {
        if (it->second.global) SDL_ReleaseGPUTexture(device_, it->second.global);
        if (it->second.detail) SDL_ReleaseGPUTexture(device_, it->second.detail);
        cloudMaps_.erase(it);
    }
    cloudMaps_.emplace(body, CloudMaps{UploadTexture(cloud, true), path, std::min(maxLevel,9)});
}

void Scene::BindCloudMap(SDL_GPURenderPass* pass, OBJHANDLE body, unsigned slot, bool orbital)
{
    const auto it = cloudMaps_.find(body);
    const auto* layer = it == cloudMaps_.end() ? nullptr : &it->second;
    const SDL_GPUTextureSamplerBinding bindings[] = {
        {layer ? layer->global : emptyCloud_, orbital ? cloudSampler_ : sampler_},
        {layer && layer->detail ? layer->detail : emptyCloud_, orbital ? cloudSampler_ : terrainSampler_}};
    SDL_BindGPUFragmentSamplers(pass, slot, bindings, 2);
}

void Scene::StageTile(OBJHANDLE body, const TileKey& key, const TerrainMesh& mesh)
{
    auto& tile = terrainTiles_[body].try_emplace(key).first->second;
    Release(tile);
    tile = {};
    tile.origin = mesh.origin;
    tile.vertices = UploadBuffer(SDL_GPU_BUFFERUSAGE_VERTEX, mesh.vertices.data(),
        mesh.vertices.size() * sizeof(Vertex));
    tile.indices = UploadBuffer(SDL_GPU_BUFFERUSAGE_INDEX, mesh.indices.data(),
        mesh.indices.size() * sizeof(std::uint32_t));
    tile.texture = UploadTexture(mesh.texture);
    if (mesh.maskTexture.width > 0) tile.maskTexture = UploadTexture(mesh.maskTexture);
    tile.maskUv = mesh.maskUv;
    tile.indexCount = unsigned(mesh.indices.size());
    for (const auto& vertex : mesh.vertices) tile.bounds.Include(vertex);
}

void Scene::SelectTiles(OBJHANDLE body, const std::set<TileKey>& visible, const std::set<TileKey>& pending)
{
    auto& tiles_ = terrainTiles_[body];
    for (auto it = tiles_.begin(); it != tiles_.end();) {
        it->second.visible = visible.count(it->first) != 0;
        if (it->second.visible || pending.count(it->first)) ++it;
        else {
            Release(it->second);
            it = tiles_.erase(it);
        }
    }
}

void Scene::SetShadow(OBJHANDLE handle, const std::vector<Vertex>& vertices)
{
    auto& ship = ships_.at(handle);
    ship.showShadow = !vertices.empty() && ship.shadowIndexCount != 0;
    if (!ship.showShadow) return;
    if (!ship.shadowVertices) {
        const SDL_GPUBufferCreateInfo info{SDL_GPU_BUFFERUSAGE_VERTEX, ship.vertexBytes, 0};
        ship.shadowVertices = SDL_CreateGPUBuffer(device_, &info);
        Require(ship.shadowVertices != nullptr, "Allocate Vulkan shadow vertices");
    }
    UpdateVesselVertices(vertices, ship.shadowVertices, ship.shadowUpload, ship.vertexBytes);
}

void Scene::UpdateCockpitTexture(OBJHANDLE handle, unsigned slot, const TextureData& texture)
{
    auto* transfer = Upload(device_, texture.pixels.data(), texture.pixels.size());
    SDL_GPUTextureTransferInfo source{};
    source.transfer_buffer = transfer;
    SDL_GPUTextureRegion region{};
    region.texture = ships_.at(handle).mesh.textures.at(slot);
    region.w = texture.width;
    region.h = texture.height;
    region.d = 1;
    SDL_UploadToGPUTexture(UploadPass(), &source, &region, true);
    SDL_ReleaseGPUTransferBuffer(device_, transfer);
    if (texture.width > 1 || texture.height > 1) {
        SDL_EndGPUCopyPass(uploadPass_);
        uploadPass_ = nullptr;
        SDL_GenerateMipmapsForGPUTexture(uploadCommands_, region.texture);
    }
}

void Scene::SetShipPose(OBJHANDLE handle, const std::vector<Vertex>& vertices)
{
    auto& ship = ships_.at(handle);
    UpdateVesselVertices(vertices, ship.mesh.vertices, ship.poseUpload, ship.vertexBytes);
}

void Scene::UpdateVesselVertices(const std::vector<Vertex>& vertices, SDL_GPUBuffer* buffer,
    SDL_GPUTransferBuffer*& transfer, Uint32 bytes)
{
    if (vertices.size() * sizeof(Vertex) != bytes)
        throw std::runtime_error("Vulkan pose vertex count differs from the vessel mesh");
    if (!transfer) {
        const SDL_GPUTransferBufferCreateInfo info{SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, bytes, 0};
        transfer = SDL_CreateGPUTransferBuffer(device_, &info);
        Require(transfer != nullptr, "Allocate Vulkan vessel upload buffer");
    }
    auto* mapped = SDL_MapGPUTransferBuffer(device_, transfer, true);
    Require(mapped != nullptr, "Map Vulkan pose upload");
    std::memcpy(mapped, vertices.data(), bytes);
    SDL_UnmapGPUTransferBuffer(device_, transfer);
    auto* copy = UploadPass();
    const SDL_GPUTransferBufferLocation source{transfer, 0};
    const SDL_GPUBufferRegion target{buffer, 0, bytes};
    SDL_UploadToGPUBuffer(copy, &source, &target, true);
}

void Scene::DrawMesh(SDL_GPURenderPass* pass, SDL_GPUCommandBuffer* commands, const GpuMesh& mesh, DrawPass kind, bool receiver)
{
    if (mesh.groups.empty()) return;
    const SDL_GPUBufferBinding vertex{mesh.vertices, 0};
    const SDL_GPUBufferBinding index{mesh.indices, 0};
    SDL_BindGPUVertexBuffers(pass, 0, &vertex, 1);
    SDL_BindGPUIndexBuffer(pass, &index, SDL_GPU_INDEXELEMENTSIZE_32BIT);
    if (!receiver) {
        const SDL_GPUTextureSamplerBinding finish{mesh.flightdeckFinish ? mesh.flightdeckFinish : mesh.textures.front(), mesh.sampler};
        SDL_BindGPUFragmentSamplers(pass, 1, &finish, 1);
    }
    for (const auto& group : mesh.groups) {
        if (group.pass != kind) continue;
        const bool clampSampler = kind == DrawPass::BaseTile || kind == DrawPass::CockpitMfd || kind == DrawPass::CockpitHud;
        const SDL_GPUTextureSamplerBinding binding{mesh.textures.at(group.textureIndex), clampSampler ? terrainSampler_ : mesh.sampler};
        SDL_BindGPUFragmentSamplers(pass, 0, &binding, 1);
        SDL_PushGPUFragmentUniformData(commands, 0, &group.material, sizeof(group.material));
        SDL_DrawGPUIndexedPrimitives(pass, group.indexCount, 1, group.firstIndex, 0, 0);
    }
}

void Scene::DrawTile(SDL_GPURenderPass* pass, const GroundTile& tile, bool bindMask)
{
    const SDL_GPUBufferBinding vertex{tile.vertices, 0};
    const SDL_GPUBufferBinding index{tile.indices, 0};
    const SDL_GPUTextureSamplerBinding binding{tile.texture, terrainSampler_};
    SDL_BindGPUVertexBuffers(pass, 0, &vertex, 1);
    SDL_BindGPUIndexBuffer(pass, &index, SDL_GPU_INDEXELEMENTSIZE_32BIT);
    SDL_BindGPUFragmentSamplers(pass, 0, &binding, 1);
    if (bindMask) {
        const SDL_GPUTextureSamplerBinding maskBinding{
            tile.maskTexture ? tile.maskTexture : emptyMask_, terrainSampler_};
        SDL_BindGPUFragmentSamplers(pass, 3, &maskBinding, 1);
    }
    SDL_DrawGPUIndexedPrimitives(pass, tile.indexCount, 1, 0, 0, 0);
}

void Scene::DrawGroundShadows(SDL_GPURenderPass* pass, SDL_GPUCommandBuffer* commands, SceneUniform ground, const BodyView& view)
{
    SDL_SetGPUStencilReference(pass, 2);
    for (const auto& entry : bases_) {
        const auto& caster = entry.second;
        if (!caster.sunlit) continue;
        ground.shadowTransform = caster.transform;
        ground.shadowTransform[14] += 0.2f * caster.transform[6];
        SDL_PushGPUVertexUniformData(commands, 0, &ground, sizeof(ground));
        const SDL_GPUTextureSamplerBinding map{caster.shadowMap, shadowSampler_};
        SDL_BindGPUGraphicsPipeline(pass, groundShadow_);
        SDL_BindGPUFragmentSamplers(pass, 1, &map, 1);
        const auto tilesIt = terrainTiles_.find(view.body);
        if (tilesIt != terrainTiles_.end()) {
            for (const auto& tile : tilesIt->second) {
                const auto& patch = tile.second;
                if (!patch.inView) continue;
                auto uniform = patch.uniform;
                const auto offset = view.ground.ToLocal(patch.origin);
                for (int row = 0; row < 4; ++row) {
                    const auto& m = ground.shadowTransform;
                    const auto axis = view.ground.Rotate({m[row], m[4+row], m[8+row]});
                    uniform.shadowTransform[row] = float(axis.x);
                    uniform.shadowTransform[4+row] = float(axis.y);
                    uniform.shadowTransform[8+row] = float(axis.z);
                    uniform.shadowTransform[12+row] = float(m[12+row] + m[row]*offset.x + m[4+row]*offset.y + m[8+row]*offset.z);
                }
                if (!patch.bounds.InShadowFootprint(uniform.shadowTransform)) continue;
                SDL_PushGPUVertexUniformData(commands, 0, &uniform, sizeof(uniform));
                DrawTile(pass, patch);
            }
        }
        SDL_PushGPUVertexUniformData(commands, 0, &ground, sizeof(ground));
        SDL_BindGPUGraphicsPipeline(pass, pavementShadow_);
        for (const auto& receiver : bases_) {
            if (!receiver.second.surfaces.InShadowFootprint(caster.transform)) continue;
            DrawMesh(pass, commands, receiver.second.mesh, DrawPass::BaseTile, true);
            DrawMesh(pass, commands, receiver.second.mesh, DrawPass::Pavement, true);
        }
    }
}

#ifdef ORBITER_VULKAN_IMGUI
void Scene::InitGui()
{
    ImGui::GetIO().ConfigFlags &= ~ImGuiConfigFlags_ViewportsEnable;
    ImGui_ImplSDLGPU3_InitInfo info{};
    info.Device = device_;
    info.ColorTargetFormat = SDL_GetGPUSwapchainTextureFormat(device_, window_);
    Require(ImGui_ImplSDLGPU3_Init(&info), "Initialize Vulkan dialog renderer");
    guiInitialized_ = true;
}

void Scene::NewGuiFrame()
{
    ReleaseRetiredPanelTextures();
    ImGui_ImplSDLGPU3_NewFrame();
}

void Scene::FinishGui()
{
    ImGui::Render();
    guiDrawPending_ = true;
}

void Scene::ShutdownGui()
{
    if (!guiInitialized_) return;
    ImGui_ImplSDLGPU3_Shutdown();
    ReleaseRetiredPanelTextures();
    guiInitialized_ = false;
    guiDrawPending_ = false;
}
#else
void Scene::InitGui() {}
void Scene::NewGuiFrame() {}
void Scene::FinishGui() {}
void Scene::ShutdownGui() {}
#endif

namespace {
struct AirUniform { float eye[4], sun[4], right[4], up[4], forward[4], clouds[4]; std::array<float,4> cloudWindow; orbiter::graphics::OrbitalAppearance orbital; std::array<float,4> scatter, airColor, distantBg, surfaceFlags; };
AirUniform Atmosphere(const BodyView& view, const std::array<float, 4>& distantBg = {})
{
    AirUniform air{};
    for (int i = 0; i < 3; ++i) {
        air.eye[i] = float(view.camera.origin.data[i] * 0.001);
        air.sun[i] = float(view.sun.data[i]);
        air.right[i] = float(view.camera.axes[0].data[i] / view.horizontal);
        air.up[i] = float(view.camera.axes[1].data[i] / view.vertical);
        air.forward[i] = float(view.camera.axes[2].data[i]);
    }
    air.eye[3] = float(view.radius * 0.001);
    air.clouds[0] = float(view.cloudAltitude * 0.001);
    air.clouds[1] = float(std::cos(view.cloudRotation));
    air.clouds[2] = float(std::sin(view.cloudRotation));
    air.clouds[3] = float(view.cloudShadow);
    air.cloudWindow = view.cloudWindow;
    air.orbital = view.orbital;
    air.scatter = view.atmScatter;
    air.airColor = view.atmColor;
    air.distantBg = distantBg;
    bool lightsOn = false, reflectOn = false, rippleOn = false;
    double lightBrt = 1.0;
#ifndef _WIN32
    if (const auto* p = static_cast<const bool*>(orbiter::production::RenderConfig(CFGPRM_SURFACELIGHTS)))
        lightsOn = *p;
    if (const auto* p = static_cast<const double*>(orbiter::production::RenderConfig(CFGPRM_SURFACELIGHTBRT)))
        lightBrt = *p;
    if (const auto* p = static_cast<const bool*>(orbiter::production::RenderConfig(CFGPRM_SURFACEREFLECT)))
        reflectOn = *p;
    if (const auto* p = static_cast<const bool*>(orbiter::production::RenderConfig(CFGPRM_SURFACERIPPLE)))
        rippleOn = *p;
#endif
    const float glintVariance = rippleOn ? 0.032268f : 0.030f;
    air.surfaceFlags = {lightsOn ? float(std::max(0.0, lightBrt)) : 0.0f, reflectOn ? 1.0f : 0.0f, glintVariance, 0.0f};
    air.sun[3] = view.atmosphere ? 1.0f : 0.0f;
    return air;
}
} // namespace

void Scene::DrawTerrain(SDL_GPURenderPass* pass, SDL_GPUCommandBuffer* commands, const BodyView& view, const std::array<float, 4>& distantBg)
{
    SDL_BindGPUGraphicsPipeline(pass, terrain_);
    BindCloudMap(pass, view.body, 1, view.orbital.parameters[0]>0);
    // The view translation is evaluated in double before the GPU sees it.
    // Neighbouring patches meet in body-fixed coordinates at every altitude.
    SceneUniform bodyProjection{};
    for (int i = 0; i < 3; ++i) {
        bodyProjection.projection[4*i] = float(view.horizontal * view.camera.axes[0].data[i]);
        bodyProjection.projection[4*i+1] = float(view.vertical * view.camera.axes[1].data[i]);
        bodyProjection.projection[4*i+3] = float(view.camera.axes[2].data[i]);
        bodyProjection.light[i] = float(view.sun.data[i]);
    }
    bodyProjection.projection[14] = 0.1f;
    const auto local = localLights_.ForReceiver(bodyProjection.projection);
    SDL_PushGPUFragmentUniformData(commands, 1, &local, sizeof(local));
    bodyProjection.light[3] = view.atmosphere ? 0.0f : 1.0f;
    const auto air = Atmosphere(view, distantBg);
    SDL_PushGPUFragmentUniformData(commands, 0, &air, sizeof(air));
    for (auto& [key, tile] : terrainTiles_[view.body]) {
        tile.inView = false;
        if (!tile.visible) continue;
        auto& u = tile.uniform;
        u = bodyProjection;
        const auto offset = Subtract(tile.origin, view.camera.origin);
        u.projection[12] = float(view.horizontal * Dot(offset, view.camera.axes[0]));
        u.projection[13] = float(view.vertical * Dot(offset, view.camera.axes[1]));
        u.projection[15] = float(Dot(offset, view.camera.axes[2]));
        for (int i = 0; i < 3; ++i) u.eye[i] = -float(offset.data[i]);
        tile.inView = tile.bounds.InView(CameraPlanes(u));
        if (!tile.inView) continue;
        u.maskUv = tile.maskUv;
        SDL_PushGPUVertexUniformData(commands, 0, &u, sizeof(u));
        DrawTile(pass, tile, true);
        ++timings_.terrainDraws;
    }
}

bool Scene::Present(const std::vector<VesselDraw>& ships, const SceneUniform& ground, const BodyView& view, const std::vector<BodyView>& distant, const std::filesystem::path& sample, const CelestialFrame& celestial)
{
    timings_ = {};
    mapUpdated_ = false;
    // Record transfers and dependent draws in submission order. SDL tracks
    // the resources referenced by the command buffer until execution finishes.
    PreparePanel();
    if (dotsBuffer_) {
        SDL_ReleaseGPUBuffer(device_, dotsBuffer_);
        dotsBuffer_ = nullptr;
    }
    if (!celestial.dots.empty()) {
        dotsBuffer_ = UploadBuffer(SDL_GPU_BUFFERUSAGE_VERTEX, celestial.dots.data(),
            celestial.dots.size() * sizeof(Vertex));
    }
    if (sunBuffer_) {
        SDL_ReleaseGPUBuffer(device_, sunBuffer_);
        sunBuffer_ = nullptr;
    }
    if (!celestial.suns.empty()) {
        std::vector<Vertex> sunVerts;
        sunVerts.reserve(celestial.suns.size() * 6);
        for (const auto& s : celestial.suns) {
            sunVerts.insert(sunVerts.end(), s.vertices.begin(), s.vertices.end());
            if (s.texture) PanelTextureFor(s.texture);
        }
        sunBuffer_ = UploadBuffer(SDL_GPU_BUFFERUSAGE_VERTEX, sunVerts.data(),
            sunVerts.size() * sizeof(Vertex));
    }
#ifndef _WIN32
    if (effectsBuffer_) SDL_ReleaseGPUBuffer(device_,effectsBuffer_);
    effectsBuffer_ = nullptr;
    if (effects_ && !effects_->vertices.empty()) {
        static_assert(sizeof(orbiter::production::EffectVertex) == sizeof(Vertex));
        effectsBuffer_ = UploadBuffer(SDL_GPU_BUFFERUSAGE_VERTEX,effects_->vertices.data(),
                                      effects_->vertices.size()*sizeof(Vertex));
        for (const auto& batch : effects_->batches)
            if (batch.texture) PanelTextureFor(static_cast<const TextureData*>(batch.texture));
    }
#endif
    auto* commands = uploadCommands_;
    const bool hadUploads = commands != nullptr;
    if (commands) {
        if (uploadPass_) SDL_EndGPUCopyPass(uploadPass_);
        uploadCommands_ = nullptr;
        uploadPass_ = nullptr;
    } else {
        commands = SDL_AcquireGPUCommandBuffer(device_);
        Require(commands != nullptr, "Acquire Vulkan commands");
    }
    SDL_GPUTexture* back = nullptr;
    unsigned width = 0;
    unsigned height = 0;
    const auto beforeAcquire = SDL_GetTicksNS();
    // SDL's Vulkan backend waits for the oldest frame slot and retires GPU
    // resources before acquiring the next presentation image. Split those
    // stages only when profiling. Keep blocking acquisition in both paths.
    if (trace_) {
        if (!SDL_WaitForGPUSwapchain(device_, window_)) {
            SDL_CancelGPUCommandBuffer(commands);
            Require(false, "Wait for Vulkan frame slot");
        }
        timings_.fenceNS = SDL_GetTicksNS() - beforeAcquire;
    }
    const bool acquired = SDL_WaitAndAcquireGPUSwapchainTexture(commands, window_, &back, &width, &height);
    const auto acquiredAt = SDL_GetTicksNS();
    timings_.acquireNS = acquiredAt - beforeAcquire;
    if (!acquired) {
        if (hadUploads) SDL_SubmitGPUCommandBuffer(commands);
        else SDL_CancelGPUCommandBuffer(commands);
        static bool logged = false;
        if (!logged) {
            logged = true;
            SceneLog("Acquire Vulkan swapchain image skipped");
        }
        return true;
    }
#ifdef ORBITER_VULKAN_IMGUI
    auto* dialogs = guiDrawPending_ ? ImGui::GetDrawData() : nullptr;
    guiDrawPending_ = false;
#endif
    if (!back || !width || !height) return SDL_SubmitGPUCommandBuffer(commands);
    ResizeDepth(width, height);

    const bool capture = (!capture_.empty() || !sample.empty()) && (!ships_.empty() || !legacyBodies_.empty() || !terrainTiles_.empty());
    SDL_GPUTexture* frame = back;
    if (capture) {
        SDL_GPUTextureCreateInfo info{};
        info.type = SDL_GPU_TEXTURETYPE_2D;
        info.format = SDL_GetGPUSwapchainTextureFormat(device_, window_);
        info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
        info.width = width;
        info.height = height;
        info.layer_count_or_depth = info.num_levels = 1;
        frame = SDL_CreateGPUTexture(device_, &info);
        if (!frame) {
            SDL_SubmitGPUCommandBuffer(commands);
            Require(false, "Create Vulkan capture target");
        }
    }
    SDL_GPUColorTargetInfo color{};
    color.texture = frame;
    color.clear_color = {0.0f, 0.0f, 0.0f, 1.0f};
    color.load_op = SDL_GPU_LOADOP_CLEAR;
    color.store_op = SDL_GPU_STOREOP_STORE;
    if (sceneColor_) {
        color.texture = sceneColor_;
        color.resolve_texture = frame;
        color.store_op = SDL_GPU_STOREOP_RESOLVE;
    }
    SDL_GPUDepthStencilTargetInfo depth{};
    depth.texture = depth_;
    depth.clear_depth = 0;
    depth.load_op = SDL_GPU_LOADOP_CLEAR;
    depth.store_op = SDL_GPU_STOREOP_DONT_CARE;
    depth.stencil_load_op = SDL_GPU_LOADOP_CLEAR;
    depth.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
    auto surface = ground;
    surface.light[3] = view.atmosphere ? 0.0f : 1.0f;
    for (auto& entry : bases_) PrepareBaseShadow(commands, entry.second, surface);
    auto* pass = SDL_BeginGPURenderPass(commands, &color, 1, &depth);
    std::array<float, 4> distantBg{};
    if (view.atmosphere) {
        const float r = std::clamp(view.atmColor[0], 0.0f, 1.0f) * celestial.skyBrightness;
        const float g = std::clamp(view.atmColor[1], 0.0f, 1.0f) * celestial.skyBrightness;
        const float b = std::clamp(view.atmColor[2], 0.0f, 1.0f) * celestial.skyBrightness;
        const float a = view.orbital.dayBase[3];
        distantBg = {r * (1.0f - a) + view.orbital.dayBase[0] * a,
                     g * (1.0f - a) + view.orbital.dayBase[1] * a,
                     b * (1.0f - a) + view.orbital.dayBase[2] * a, 0.0f};
    }
    for (const auto& body : distant) DrawTerrain(pass, commands, body, distantBg);
    if (view.body && terrainTiles_.find(view.body) != terrainTiles_.end()) DrawTerrain(pass, commands, view);
    if (!celestial.legacyBodies.empty()) {
        const auto noLights = localLights_.ForReceiver(ground.projection);
        SDL_BindGPUGraphicsPipeline(pass, spherePipeline_);
        SDL_PushGPUFragmentUniformData(commands, 1, &noLights, sizeof(noLights));
        bool anyCloud = false;
        for (const auto& body : celestial.legacyBodies) {
            if (body.isCloud) { anyCloud = true; continue; }
            const auto it = legacyBodies_.find(body.handle);
            if (it == legacyBodies_.end()) continue;
            SDL_PushGPUVertexUniformData(commands, 0, &body.uniform, sizeof(body.uniform));
            DrawMesh(pass, commands, it->second, DrawPass::Opaque);
        }
        if (anyCloud) {
            SDL_BindGPUGraphicsPipeline(pass, sphereCloudPipeline_);
            SDL_PushGPUFragmentUniformData(commands, 1, &noLights, sizeof(noLights));
            for (const auto& body : celestial.legacyBodies) {
                if (!body.isCloud) continue;
                const auto it = legacyClouds_.find(body.handle);
                if (it == legacyClouds_.end()) continue;
                SDL_PushGPUVertexUniformData(commands, 0, &body.uniform, sizeof(body.uniform));
                DrawMesh(pass, commands, it->second, DrawPass::Translucent);
            }
        }
    }
    const auto air = Atmosphere(view);
    SDL_BindGPUGraphicsPipeline(pass, pavement_);
    SDL_PushGPUVertexUniformData(commands, 0, &surface, sizeof(surface));
    const auto groundLights = localLights_.ForReceiver(surface.projection);
    SDL_PushGPUFragmentUniformData(commands, 1, &groundLights, sizeof(groundLights));
    for (auto kind : {DrawPass::BaseTile, DrawPass::Pavement}) {
        for (const auto& entry : bases_) DrawMesh(pass, commands, entry.second.mesh, kind);
    }
    DrawGroundShadows(pass, commands, surface, view);
    for (const auto& entry : ships_) {
        const auto& ship = entry.second;
        if (!ship.showShadow) continue;
        SDL_PushGPUVertexUniformData(commands, 0, &surface, sizeof(surface));
        SDL_BindGPUGraphicsPipeline(pass, shadow_);
        SDL_SetGPUStencilReference(pass, 1);
        const SDL_GPUBufferBinding vertex{ship.shadowVertices, 0};
        const SDL_GPUBufferBinding index{ship.shadowIndices ? ship.shadowIndices : ship.mesh.indices, 0};
        const SDL_GPUTextureSamplerBinding binding{ship.mesh.textures.front(), sampler_};
        const MaterialUniform shade{{0.015f, 0.015f, 0.015f, 0.63f}, {0, 0, 0, 2}};
        SDL_BindGPUVertexBuffers(pass, 0, &vertex, 1);
        SDL_BindGPUIndexBuffer(pass, &index, SDL_GPU_INDEXELEMENTSIZE_32BIT);
        SDL_BindGPUFragmentSamplers(pass, 0, &binding, 1);
        SDL_BindGPUFragmentSamplers(pass, 1, &binding, 1);
        SDL_PushGPUFragmentUniformData(commands, 0, &shade, sizeof(shade));
        SDL_DrawGPUIndexedPrimitives(pass, ship.shadowIndexCount, 1, 0, 0, 0);
    }
    for (auto kind : {DrawPass::Opaque, DrawPass::Translucent}) {
        SDL_BindGPUGraphicsPipeline(pass, kind == DrawPass::Opaque ? opaque_ : translucent_);
        SDL_PushGPUVertexUniformData(commands, 0, &surface, sizeof(surface));
        SDL_PushGPUFragmentUniformData(commands, 1, &groundLights, sizeof(groundLights));
        for (const auto& entry : bases_) DrawMesh(pass, commands, entry.second.mesh, kind);
        for (const auto& draw : ships) {
            const auto lamps = localLights_.ForReceiver(draw.uniform.projection,
                oapiCameraInternal() && draw.handle == oapiGetFocusObject());
            SDL_PushGPUFragmentUniformData(commands, 1, &lamps, sizeof(lamps));
            SDL_PushGPUVertexUniformData(commands, 0, &draw.uniform, sizeof(draw.uniform));
            DrawMesh(pass, commands, ships_.at(draw.handle).mesh, kind);
        }
        if (kind == DrawPass::Opaque) {
            // The sky supplies the background for translucent vessel materials.
            if (view.body) {
                SDL_BindGPUGraphicsPipeline(pass, sky_);
                BindCloudMap(pass, view.body, 0, view.orbital.parameters[0]>0);
                SDL_PushGPUFragmentUniformData(commands, 0, &air, sizeof(air));
                SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
            }
            if ((starsBuffer_ && starCount_) || (dotsBuffer_ && !celestial.dots.empty())) {
                SDL_BindGPUGraphicsPipeline(pass, starPipeline_);
                if (starsBuffer_ && starCount_) {
                    auto u = celestial.directionUniform;
                    u.eye[3] = 1.5f;
                    SDL_PushGPUVertexUniformData(commands, 0, &u, sizeof(u));
                    const SDL_GPUBufferBinding buf{starsBuffer_, 0};
                    SDL_BindGPUVertexBuffers(pass, 0, &buf, 1);
                    SDL_DrawGPUPrimitives(pass, starCount_, 1, 0, 0);
                }
                if (dotsBuffer_ && !celestial.dots.empty()) {
                    auto u = celestial.directionUniform;
                    u.eye[3] = 2.5f;
                    SDL_PushGPUVertexUniformData(commands, 0, &u, sizeof(u));
                    const SDL_GPUBufferBinding buf{dotsBuffer_, 0};
                    SDL_BindGPUVertexBuffers(pass, 0, &buf, 1);
                    SDL_DrawGPUPrimitives(pass, unsigned(celestial.dots.size()), 1, 0, 0);
                }
            }
            if (sunBuffer_ && !celestial.suns.empty()) {
                SDL_BindGPUGraphicsPipeline(pass, effectsAdd_);
                const SDL_GPUBufferBinding buf{sunBuffer_, 0};
                SDL_BindGPUVertexBuffers(pass, 0, &buf, 1);
                const float projection[4]{float(view.horizontal), float(view.vertical)};
                SDL_PushGPUVertexUniformData(commands, 0, projection, sizeof(projection));
                Uint32 firstVertex = 0;
                for (const auto& sb : celestial.suns) {
                    if (sb.texture) {
                        const auto it = panelTextures_.find(sb.texture);
                        if (it != panelTextures_.end() && it->second.gpu) {
                            const SDL_GPUTextureSamplerBinding binding{it->second.gpu, terrainSampler_};
                            SDL_BindGPUFragmentSamplers(pass, 0, &binding, 1);
                            SDL_DrawGPUPrimitives(pass, 6, 1, firstVertex, 0);
                        }
                    }
                    firstVertex += 6;
                }
            }
            if (!celestial.rings.empty()) {
                SDL_BindGPUGraphicsPipeline(pass, ringPipeline_);
                for (const auto& ring : celestial.rings) {
                    const auto it = planetaryRings_.find(ring.handle);
                    if (it == planetaryRings_.end() || it->second.groups.empty()) continue;
                    const auto& mesh = it->second;
                    SDL_PushGPUVertexUniformData(commands, 0, &ring.uniform, sizeof(ring.uniform));
                    const SDL_GPUBufferBinding vertex{mesh.vertices, 0};
                    const SDL_GPUBufferBinding index{mesh.indices, 0};
                    SDL_BindGPUVertexBuffers(pass, 0, &vertex, 1);
                    SDL_BindGPUIndexBuffer(pass, &index, SDL_GPU_INDEXELEMENTSIZE_32BIT);
                    const auto& group = mesh.groups.front();
                    const SDL_GPUTextureSamplerBinding binding{mesh.textures.at(group.textureIndex), terrainSampler_};
                    SDL_BindGPUFragmentSamplers(pass, 0, &binding, 1);
                    auto mat = group.material;
                    mat.ambient[0] = celestial.globalAmbient;
                    SDL_PushGPUFragmentUniformData(commands, 0, &mat, sizeof(mat));
                    SDL_DrawGPUIndexedPrimitives(pass, group.indexCount, 1, group.firstIndex, 0, 0);
                }
            }
        }
    }
#ifndef _WIN32
    if (effectsBuffer_) {
        const SDL_GPUBufferBinding buffer{effectsBuffer_,0};
        SDL_BindGPUVertexBuffers(pass,0,&buffer,1);
        const float projection[4]{float(view.horizontal),float(view.vertical)};
        SDL_PushGPUVertexUniformData(commands,0,projection,sizeof(projection));
        for (const auto& batch : effects_->batches) {
            if (!batch.texture) continue;
            const auto texture=panelTextures_.at(static_cast<const TextureData*>(batch.texture)).gpu;
            const SDL_GPUTextureSamplerBinding binding{texture,terrainSampler_};
            SDL_BindGPUGraphicsPipeline(pass,batch.additive ? effectsAdd_ : effectsAlpha_);
            SDL_BindGPUFragmentSamplers(pass,0,&binding,1);
            SDL_DrawGPUPrimitives(pass,batch.count,1,batch.first,0);
        }
    }
#endif
    for (auto kind : {DrawPass::CockpitMfd, DrawPass::CockpitHud}) {
        SDL_BindGPUGraphicsPipeline(pass, kind == DrawPass::CockpitHud ? hud_ : mfd_);
        for (const auto& draw : ships) {
            const auto lamps = localLights_.ForReceiver(draw.uniform.projection,
                oapiCameraInternal() && draw.handle == oapiGetFocusObject());
            SDL_PushGPUFragmentUniformData(commands, 1, &lamps, sizeof(lamps));
            SDL_PushGPUVertexUniformData(commands, 0, &draw.uniform, sizeof(draw.uniform));
            DrawMesh(pass, commands, ships_.at(draw.handle).mesh, kind);
        }
    }
    DrawPanel(pass, commands, width, height);
    SDL_EndGPURenderPass(pass);
#ifdef ORBITER_VULKAN_IMGUI
    if (dialogs) {
        ImGui_ImplSDLGPU3_PrepareDrawData(dialogs, commands);
        color.texture = frame;
        color.resolve_texture = nullptr;
        color.store_op = SDL_GPU_STOREOP_STORE;
        color.load_op = SDL_GPU_LOADOP_LOAD;
        pass = SDL_BeginGPURenderPass(commands, &color, 1, nullptr);
        ImGui_ImplSDLGPU3_RenderDrawData(dialogs, commands, pass);
        SDL_EndGPURenderPass(pass);
    }
#endif
    if (!capture) {
        const auto beforeSubmit = SDL_GetTicksNS();
        const bool submitted = SDL_SubmitGPUCommandBuffer(commands);
        timings_.encodeNS = beforeSubmit - acquiredAt;
        timings_.submitNS = SDL_GetTicksNS() - beforeSubmit;
        return submitted;
    }
    try {
        SaveFrame(commands, frame, back, width, height, sample);
    } catch (...) {
        SDL_ReleaseGPUTexture(device_, frame);
        throw;
    }
    SDL_ReleaseGPUTexture(device_, frame);
    capture_.clear();
    return true;
}

void Scene::SaveFrame(SDL_GPUCommandBuffer* commands, SDL_GPUTexture* frame, SDL_GPUTexture* back,
    unsigned width, unsigned height, const std::filesystem::path& sample)
{
    SDL_GPUBlitInfo blit{};
    blit.source = {frame, 0, 0, 0, 0, width, height};
    blit.destination = {back, 0, 0, 0, 0, width, height};
    blit.load_op = SDL_GPU_LOADOP_DONT_CARE;
    blit.filter = SDL_GPU_FILTER_NEAREST;
    SDL_BlitGPUTexture(commands, &blit);
    const SDL_GPUTransferBufferCreateInfo info{SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD, width * height * 4, 0};
    auto* transfer = SDL_CreateGPUTransferBuffer(device_, &info);
    if (!transfer) {
        SDL_SubmitGPUCommandBuffer(commands);
        Require(false, "Create Vulkan frame readback buffer");
    }
    auto* copy = SDL_BeginGPUCopyPass(commands);
    const SDL_GPUTextureRegion region{frame, 0, 0, 0, 0, 0, width, height, 1};
    const SDL_GPUTextureTransferInfo destination{transfer, 0, 0, 0};
    SDL_DownloadFromGPUTexture(copy, &region, &destination);
    SDL_EndGPUCopyPass(copy);
    auto* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(commands);
    bool saved = false;
    if (fence && SDL_WaitForGPUFences(device_, true, &fence, 1)) {
        if (auto* pixels = SDL_MapGPUTransferBuffer(device_, transfer, false)) {
            const auto gpuFormat = SDL_GetGPUSwapchainTextureFormat(device_, window_);
            const auto pixelFormat = gpuFormat == SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM ||
                gpuFormat == SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM_SRGB ? SDL_PIXELFORMAT_BGRA32 : SDL_PIXELFORMAT_RGBA32;
            std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> surface(
                SDL_CreateSurfaceFrom(int(width), int(height), pixelFormat, pixels, int(width * 4)), SDL_DestroySurface);
            if (surface) {
                saved = (capture_.empty() || SDL_SaveBMP(surface.get(), capture_.string().c_str())) &&
                    (sample.empty() || SDL_SaveBMP(surface.get(), sample.string().c_str()));
            }
            surface.reset();
            SDL_UnmapGPUTransferBuffer(device_, transfer);
        }
    }
    if (fence) SDL_ReleaseGPUFence(device_, fence);
    SDL_ReleaseGPUTransferBuffer(device_, transfer);
    Require(saved, "Save Vulkan frame");
}

void Scene::ClearMesh() noexcept
{
    if (!device_) return;
    if (uploadPass_) {
        SDL_EndGPUCopyPass(uploadPass_);
        uploadPass_ = nullptr;
    }
    if (uploadCommands_) {
        // Persistent textures (emptyCloud_, menu/GUI panelTextures_) outlive
        // world loads; flush recorded uploads before idling so their GPU
        // contents are never discarded.
        SDL_SubmitGPUCommandBuffer(uploadCommands_);
        uploadCommands_ = nullptr;
    }
    SDL_WaitForGPUIdle(device_);
    ClearPanel();
    ClearGround();
    while (!ships_.empty()) RemoveShip(ships_.begin()->first);
    while (!legacyBodies_.empty()) RemoveLegacyBody(legacyBodies_.begin()->first);
    while (!legacyClouds_.empty()) RemoveLegacyBody(legacyClouds_.begin()->first);
    while (!planetaryRings_.empty()) RemoveLegacyBody(planetaryRings_.begin()->first);
    if (starsBuffer_) {
        SDL_ReleaseGPUBuffer(device_, starsBuffer_);
        starsBuffer_ = nullptr;
    }
    starCount_ = 0;
    if (dotsBuffer_) {
        SDL_ReleaseGPUBuffer(device_, dotsBuffer_);
        dotsBuffer_ = nullptr;
    }
    if (sunBuffer_) {
        SDL_ReleaseGPUBuffer(device_, sunBuffer_);
        sunBuffer_ = nullptr;
    }
    for (const auto& entry : cloudMaps_) {
        SDL_ReleaseGPUTexture(device_, entry.second.global);
        if (entry.second.detail) SDL_ReleaseGPUTexture(device_, entry.second.detail);
    }
    cloudMaps_.clear();
}

void Scene::ClearGround() noexcept
{
    for (auto& body : terrainTiles_)
        for (auto& entry : body.second) Release(entry.second);
    terrainTiles_.clear();
    while (!bases_.empty()) RemoveBase(bases_.begin()->first);
}

void Scene::Release(GpuMesh& mesh) noexcept
{
    if (mesh.flightdeckFinish) SDL_ReleaseGPUTexture(device_, mesh.flightdeckFinish);
    mesh.flightdeckFinish = nullptr;
    for (auto* texture : mesh.textures) SDL_ReleaseGPUTexture(device_, texture);
    mesh.textures.clear();
    mesh.groups.clear();
    if (mesh.vertices) SDL_ReleaseGPUBuffer(device_, mesh.vertices);
    if (mesh.indices) SDL_ReleaseGPUBuffer(device_, mesh.indices);
    mesh.vertices = mesh.indices = nullptr;
}

void Scene::RemoveBase(unsigned index) noexcept
{
    const auto it = bases_.find(index);
    if (it == bases_.end()) return;
    auto& base = it->second;
    Release(base.mesh);
    if (base.casterIndices) SDL_ReleaseGPUBuffer(device_, base.casterIndices);
    if (base.shadowMap) SDL_ReleaseGPUTexture(device_, base.shadowMap);
    bases_.erase(it);
}

void Scene::RemoveShip(OBJHANDLE handle) noexcept
{
    const auto it = ships_.find(handle);
    if (it == ships_.end()) return;
    auto& ship = it->second;
    Release(ship.mesh);
    if (ship.shadowIndices) SDL_ReleaseGPUBuffer(device_, ship.shadowIndices);
    if (ship.shadowVertices) SDL_ReleaseGPUBuffer(device_, ship.shadowVertices);
    if (ship.poseUpload) SDL_ReleaseGPUTransferBuffer(device_, ship.poseUpload);
    if (ship.shadowUpload) SDL_ReleaseGPUTransferBuffer(device_, ship.shadowUpload);
    ships_.erase(it);
}

void Scene::Close() noexcept
{
    if (!device_) return;
    if (uploadCommands_) {
        if (uploadPass_) SDL_EndGPUCopyPass(uploadPass_);
        SDL_CancelGPUCommandBuffer(uploadCommands_);
        uploadPass_ = nullptr;
        uploadCommands_ = nullptr;
    }
    SDL_WaitForGPUIdle(device_);
#ifdef ORBITER_VULKAN_IMGUI
    ShutdownGui();
#endif
    capture_.clear();
    if (effectsBuffer_) SDL_ReleaseGPUBuffer(device_,effectsBuffer_);
    if (effectsAlpha_) SDL_ReleaseGPUGraphicsPipeline(device_,effectsAlpha_);
    if (effectsAdd_) SDL_ReleaseGPUGraphicsPipeline(device_,effectsAdd_);
    effectsBuffer_ = nullptr;
    effectsAlpha_ = effectsAdd_ = nullptr;
    ClearMesh();
    // Menu surfaces outlive world changes. Keep their GPU handles until the
    // surface owner releases them or the device shuts down.
    while (!panelTextures_.empty()) ForgetPanelTexture(panelTextures_.begin()->first);
    if (emptyCloud_) SDL_ReleaseGPUTexture(device_, emptyCloud_);
    emptyCloud_ = nullptr;
    if (emptyMask_) SDL_ReleaseGPUTexture(device_, emptyMask_);
    emptyMask_ = nullptr;
    for (auto& pipeline : panelPipeline_) {
        if (pipeline) SDL_ReleaseGPUGraphicsPipeline(device_, pipeline);
        pipeline = nullptr;
    }
    if (depth_) SDL_ReleaseGPUTexture(device_, depth_);
    if (sceneColor_) SDL_ReleaseGPUTexture(device_, sceneColor_);
    sceneColor_ = nullptr;
    if (cloudSampler_) SDL_ReleaseGPUSampler(device_, cloudSampler_);
    cloudSampler_ = nullptr;
    if (vesselSampler_) SDL_ReleaseGPUSampler(device_, vesselSampler_);
    if (sampler_) SDL_ReleaseGPUSampler(device_, sampler_);
    if (terrainSampler_) SDL_ReleaseGPUSampler(device_, terrainSampler_);
    if (shadowSampler_) SDL_ReleaseGPUSampler(device_, shadowSampler_);
    if (shadowMapPipeline_) SDL_ReleaseGPUGraphicsPipeline(device_, shadowMapPipeline_);
    if (groundShadow_) SDL_ReleaseGPUGraphicsPipeline(device_, groundShadow_);
    if (pavementShadow_) SDL_ReleaseGPUGraphicsPipeline(device_, pavementShadow_);
    if (pavement_) SDL_ReleaseGPUGraphicsPipeline(device_, pavement_);
    shadowSampler_ = nullptr;
    shadowMapPipeline_ = groundShadow_ = pavementShadow_ = pavement_ = nullptr;
    if (sky_) SDL_ReleaseGPUGraphicsPipeline(device_, sky_);
    sky_ = nullptr;
    if (starPipeline_) SDL_ReleaseGPUGraphicsPipeline(device_, starPipeline_);
    if (ringPipeline_) SDL_ReleaseGPUGraphicsPipeline(device_, ringPipeline_);
    if (spherePipeline_) SDL_ReleaseGPUGraphicsPipeline(device_, spherePipeline_);
    if (sphereCloudPipeline_) SDL_ReleaseGPUGraphicsPipeline(device_, sphereCloudPipeline_);
    starPipeline_ = ringPipeline_ = spherePipeline_ = sphereCloudPipeline_ = nullptr;
    if (terrain_) SDL_ReleaseGPUGraphicsPipeline(device_, terrain_);
    if (opaque_) SDL_ReleaseGPUGraphicsPipeline(device_, opaque_);
    if (mfd_) SDL_ReleaseGPUGraphicsPipeline(device_, mfd_);
    if (hud_) SDL_ReleaseGPUGraphicsPipeline(device_, hud_);
    if (translucent_) SDL_ReleaseGPUGraphicsPipeline(device_, translucent_);
    if (shadow_) SDL_ReleaseGPUGraphicsPipeline(device_, shadow_);
    if (claimed_) SDL_ReleaseWindowFromGPUDevice(device_, window_);
    SDL_DestroyGPUDevice(device_);
    device_ = nullptr;
    depth_ = nullptr;
    sampler_ = vesselSampler_ = terrainSampler_ = nullptr;
    terrain_ = opaque_ = mfd_ = translucent_ = hud_ = shadow_ = nullptr;
    claimed_ = false;
}

} // namespace orbiter::vulkan
