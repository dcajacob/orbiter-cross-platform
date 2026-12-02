// Licensed under the MIT License
#include "OrbitalDepth.h"
#include <SDL3/SDL.h>
#include <cstring>
#include <fstream>
#include <string>

// DXVK reads its per-process options when constructing the D3D interface.
// A caller's explicit config file or inline depth option takes precedence.
IDirect3D9* CreateOrbitalD3D()
{
    const char* configFile = SDL_getenv_unsafe("DXVK_CONFIG_FILE");
    std::ifstream optionsFile(configFile && *configFile ? configFile : "dxvk.conf");
    for (std::string line; std::getline(optionsFile, line); ) {
        const auto key = line.find_first_not_of(" \t");
        constexpr char option[] = "d3d9.useD32forD24";
        if (key != std::string::npos && line.compare(key, sizeof(option)-1, option) == 0)
            return Direct3DCreate9(D3D_SDK_VERSION);
    }
    const char* previous = SDL_getenv_unsafe("DXVK_CONFIG");
    if (previous && std::strstr(previous, "d3d9.useD32forD24") != nullptr)
        return Direct3DCreate9(D3D_SDK_VERSION);
    const bool hadOptions = previous != nullptr;
    const std::string saved = previous ? previous : "";
    const std::string options = "d3d9.useD32forD24 = True;" + saved;
    if (SDL_setenv_unsafe("DXVK_CONFIG", options.c_str(), 1) != 0)
        return Direct3DCreate9(D3D_SDK_VERSION);
    auto* api = Direct3DCreate9(D3D_SDK_VERSION);
    if (hadOptions) SDL_setenv_unsafe("DXVK_CONFIG", saved.c_str(), 1);
    else SDL_unsetenv_unsafe("DXVK_CONFIG");
    return api;
}

namespace {
// Test the actual attachment once on a freshly created device. With fixed-point
// depth both lunar distances quantize to the same value, so the far triangle
// leaks through. A second query verifies that the triangle covers samples.
bool HasFloatingDepth(IDirect3DDevice9& gpu)
{
    IDirect3DQuery9* query = nullptr;
    if (FAILED(gpu.CreateQuery(D3DQUERYTYPE_OCCLUSION, &query))) return false;
    const float far = float(.1 / 201000000.);
    struct Vertex { float x, y, z, rhw; };
    const Vertex triangle[] = {{0,0,far,1},{32,0,far,1},{0,32,far,1}};
    gpu.SetFVF(D3DFVF_XYZRHW);
    gpu.SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    gpu.SetRenderState(D3DRS_ZENABLE, TRUE);
    gpu.SetRenderState(D3DRS_ZFUNC, D3DCMP_GREATEREQUAL);
    const auto visible = [&](float depth) -> int {
        if (FAILED(gpu.Clear(0, nullptr, D3DCLEAR_ZBUFFER, 0, depth, 0)) ||
            FAILED(gpu.BeginScene())) return -1;
        const bool issued = SUCCEEDED(query->Issue(D3DISSUE_BEGIN)) &&
            SUCCEEDED(gpu.DrawPrimitiveUP(D3DPT_TRIANGLELIST, 1, triangle, sizeof(Vertex))) &&
            SUCCEEDED(query->Issue(D3DISSUE_END));
        if (FAILED(gpu.EndScene()) || !issued) return -1;
        DWORD fragments = 0;
        const auto deadline = SDL_GetTicks() + 5000;
        HRESULT result;
        while ((result = query->GetData(&fragments, sizeof(fragments), D3DGETDATA_FLUSH)) == S_FALSE) {
            if (SDL_GetTicks() >= deadline) return -1;
            SDL_Delay(1);
        }
        return result == D3D_OK ? int(fragments > 0) : -1;
    };
    const bool precise = visible(float(.1 / 200000000.)) == 0 && visible(0) == 1;
    query->Release();
    return precise;
}
} // namespace

HRESULT CreateOrbitalDevice(IDirect3D9& api, D3DPRESENT_PARAMETERS& presentation,
                            int requestedSamples, DWORD flags, IDirect3DDevice9** device)
{
    const auto create = [&](D3DPRESENT_PARAMETERS& params) {
        return api.CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, params.hDeviceWindow, flags, &params, device);
    };
    for (auto samples : {D3DMULTISAMPLE_8_SAMPLES, D3DMULTISAMPLE_4_SAMPLES, D3DMULTISAMPLE_2_SAMPLES}) {
        if (int(samples) > requestedSamples) continue;
        auto candidate = presentation;
        candidate.MultiSampleType = samples;
        // DXVK's useD32forD24 maps D24S8 to VK_FORMAT_D32_SFLOAT_S8_UINT.
        // Check sample support and depth precision before using that mapping.
        candidate.AutoDepthStencilFormat = D3DFMT_D24S8;
        const auto supported = [&](D3DFORMAT format) {
            return api.CheckDeviceMultiSampleType(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, format,
                candidate.Windowed, samples, nullptr) == D3D_OK;
        };
        if (!supported(candidate.BackBufferFormat) || !supported(candidate.AutoDepthStencilFormat) ||
            FAILED(create(candidate))) continue;
        if (HasFloatingDepth(**device)) {
            presentation = candidate;
            return D3D_OK;
        }
        (*device)->Release();
        *device = nullptr;
        break; // A lower sample count cannot fix a fixed-point depth mapping.
    }
    presentation.MultiSampleType = D3DMULTISAMPLE_NONE;
    presentation.AutoDepthStencilFormat = orbitalDepthFormat;
    return create(presentation);
}
