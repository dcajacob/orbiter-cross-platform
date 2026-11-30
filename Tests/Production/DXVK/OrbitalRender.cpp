// Licensed under the MIT License
#include "CommunityShaders.h"
#include "OrbitalDepth.h"
#include "OrbitalLight.h"
#include <SDL3/SDL.h>
#include <wsi/native_sdl3.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <stdexcept>
#include <string_view>

void CheckCloudPasses(IDirect3DDevice9& gpu);

namespace {
void Require(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}

void Check(HRESULT result, const char* message)
{
    Require(SUCCEEDED(result), message);
}

void CheckEclipse()
{
    constexpr double radius = 6371000, orbit = radius + 400000, sun = 0.00465;
    const double radians = std::acos(-1.) / 180.;
    using orbiter::vulkan::SolarVisibility;
    Require(SolarVisibility(radius, radius, sun, std::sin(-10*radians)) == 0, "surface night");
    Require(SolarVisibility(radius, orbit, sun, std::sin(-10*radians)) == 1, "sunlit orbit over night side");
    Require(SolarVisibility(radius, orbit, sun, std::sin(-30*radians)) == 0, "orbital umbra");
    const double limb = -std::acos(radius/orbit);
    const double partial = SolarVisibility(radius, orbit, sun, std::sin(limb));
    Require(std::abs(partial - 0.5) < .01, "half-sun at apparent limb");
    Require(SolarVisibility(radius, orbit, sun, std::sin(limb - sun/2)) < partial &&
            SolarVisibility(radius, orbit, sun, std::sin(limb + sun/2)) > partial, "orbital penumbra");
    const double annular = SolarVisibility(radius, radius/std::sin(sun/2), sun, -1);
    Require(std::abs(annular - 0.75) < 1e-8, "annular eclipse");
}

struct ReleaseCom {
    template<class T> void operator()(T* p) const { p->Release(); }
};
template<class T> using Com = std::unique_ptr<T, ReleaseCom>;

void DrawTriangle(IDirect3DDevice9& gpu, double distance, D3DCOLOR color)
{
    // Screen-space depth after the flight camera's infinite reverse-Z projection.
    const float depth = float(0.1 / distance);
    struct Vertex { float x,y,z,rhw; D3DCOLOR color; };
    const Vertex triangle[] = {{0,0,depth,1,color},{30.68f,1.37f,depth,1,color},{1.42f,29.27f,depth,1,color}};
    Check(gpu.DrawPrimitiveUP(D3DPT_TRIANGLELIST, 1, triangle, sizeof(Vertex)), "draw depth fixture");
}

void CheckShadowReceiver(IDirect3DDevice9& gpu, IDirect3DSurface9& target, IDirect3DSurface9& readback)
{
    // Real receiver shaders on a white base tile. The right half of a two-texel
    // coverage map holds a projected footprint five metres from the eye.
    IDirect3DVertexShader9* rawVS = nullptr;
    IDirect3DPixelShader9* rawPS = nullptr;
    Check(gpu.CreateVertexShader(BaseTileVS, &rawVS), "create base receiver vertex shader");
    Com<IDirect3DVertexShader9> vs(rawVS);
    Check(gpu.CreatePixelShader(ShadowedBasePS, &rawPS), "create base receiver pixel shader");
    Com<IDirect3DPixelShader9> ps(rawPS);
    gpu.SetVertexShader(vs.get());
    gpu.SetPixelShader(ps.get());

    IDirect3DTexture9* raw = nullptr;
    Check(gpu.CreateTexture(1,1,1,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,&raw,nullptr), "create white tile");
    Com<IDirect3DTexture9> tile(raw);
    D3DLOCKED_RECT lock{};
    Check(tile->LockRect(0,&lock,nullptr,0), "lock white tile");
    *static_cast<DWORD*>(lock.pBits) = 0xffffffff;
    tile->UnlockRect(0);
    Check(gpu.CreateTexture(2,1,1,0,D3DFMT_R32F,D3DPOOL_MANAGED,&raw,nullptr), "create shadow depth map");
    Com<IDirect3DTexture9> shadow(raw);
    Check(shadow->LockRect(0,&lock,nullptr,0), "lock shadow depth map");
    static_cast<float*>(lock.pBits)[0] = 0;
    static_cast<float*>(lock.pBits)[1] = 5;
    shadow->UnlockRect(0);
    gpu.SetTexture(0,tile.get());
    gpu.SetTexture(3,shadow.get());
    gpu.SetSamplerState(3,D3DSAMP_MINFILTER,D3DTEXF_POINT);
    gpu.SetSamplerState(3,D3DSAMP_MAGFILTER,D3DTEXF_POINT);
    gpu.SetFVF(D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_TEX1);
    gpu.SetRenderState(D3DRS_ZENABLE,FALSE);
    const float world[] = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    const float projection[] = {1,0,0,0, 0,1,0,0, 0,0,0,0, 0,0,.5f,1};
    const float sun[] = {0,0,-1,0, .5f,.5f,.5f,1, .25f,.25f,.25f,1};
    const float forward[] = {0,0,1,0};
    D3DSURFACE_DESC desc{};
    Check(target.GetDesc(&desc), "get receiver viewport size");
    const float viewport[] = {1.f/desc.Width,1.f/desc.Height,0,0};
    gpu.SetVertexShaderConstantF(0,world,4);
    gpu.SetVertexShaderConstantF(4,projection,4);
    gpu.SetPixelShaderConstantF(8,sun,3);
    gpu.SetPixelShaderConstantF(28,viewport,1);
    gpu.SetPixelShaderConstantF(31,forward,1);
    for (float distance : {5.f, 2.f}) {
        struct Vertex { float x,y,z,nx,ny,nz,u,v; };
        const Vertex quad[] = {{-1,1,distance,0,0,1,0,0},{1,1,distance,0,0,1,0,0},
                               {-1,-1,distance,0,0,1,0,0},{1,-1,distance,0,0,1,0,0}};
        Check(gpu.BeginScene(), "begin receiver test");
        Check(gpu.DrawPrimitiveUP(D3DPT_TRIANGLESTRIP,2,quad,sizeof(Vertex)), "draw receiver");
        Check(gpu.EndScene(), "end receiver test");
        Check(gpu.GetRenderTargetData(&target,&readback), "read receiver colors");
        Check(readback.LockRect(&lock,nullptr,D3DLOCK_READONLY), "lock receiver colors");
        auto* row = reinterpret_cast<DWORD*>(static_cast<char*>(lock.pBits) + (desc.Height/2)*lock.Pitch);
        const int clear = row[desc.Width/4] & 255, covered = row[3*desc.Width/4] & 255;
        readback.UnlockRect();
        Require(std::abs(clear-191) <= 1, "uncovered receiver lost sunlight");
        Require(std::abs(covered-(distance == 5.f ? 64 : 191)) <= 1,
            "projected shadow must keep ambient light and leave a closer receiver lit");
    }
    gpu.SetTexture(0,nullptr);
    gpu.SetTexture(3,nullptr);
}

void CheckVesselDiffuse(IDirect3DDevice9& gpu, IDirect3DSurface9& target, IDirect3DSurface9& readback)
{
    IDirect3DVertexShader9* rawVS = nullptr;
    IDirect3DPixelShader9* rawPS = nullptr;
    Check(gpu.CreateVertexShader(FAST_VS, &rawVS), "create vessel vertex shader");
    Com<IDirect3DVertexShader9> vs(rawVS);
    Check(gpu.CreatePixelShader(VesselPS, &rawPS), "create vessel diffuse shader");
    Com<IDirect3DPixelShader9> ps(rawPS);
    IDirect3DTexture9* rawTexture = nullptr;
    Check(gpu.CreateTexture(64,32,0,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,&rawTexture,nullptr),
        "create sampler calibration texture");
    Com<IDirect3DTexture9> texture(rawTexture);
    for (unsigned mip = 0; mip < texture->GetLevelCount(); ++mip) {
        D3DSURFACE_DESC desc{};
        D3DLOCKED_RECT lock{};
        Check(texture->GetLevelDesc(mip,&desc), "get calibration mip");
        Check(texture->LockRect(mip,&lock,nullptr,0), "lock calibration mip");
        for (unsigned y = 0; y < desc.Height; ++y) {
            auto* row = reinterpret_cast<DWORD*>(static_cast<char*>(lock.pBits) + y*lock.Pitch);
            for (unsigned x = 0; x < desc.Width; ++x)
                row[x] = D3DCOLOR_XRGB(mip*24, (x%8 == 0 ? 255 : 0), 0);
        }
        Check(texture->UnlockRect(mip), "unlock calibration mip");
    }
    const float identity[] = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    const float flags[] = {1,0,0,0}, white[] = {1,1,1,1}, size[] = {64,32,0,0};
    gpu.SetVertexShaderConstantF(0,identity,4);
    gpu.SetVertexShaderConstantF(4,identity,4);
    gpu.SetPixelShaderConstantF(11,white,1); // Unit atmospheric transmission.
    gpu.SetPixelShaderConstantF(13,white,1);
    gpu.SetPixelShaderConstantF(16,white,1);
    gpu.SetPixelShaderConstantF(27,flags,1); // Fully lit to expose diffuse RGB.
    gpu.SetPixelShaderConstantF(59,size,1);
    gpu.SetVertexShader(vs.get());
    gpu.SetPixelShader(ps.get());
    gpu.SetFVF(D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_TEX1);
    gpu.SetRenderState(D3DRS_ZENABLE,FALSE);
    gpu.SetRenderState(D3DRS_CULLMODE,D3DCULL_NONE);
    gpu.SetTexture(0,texture.get());
    for (auto filter : {D3DSAMP_MINFILTER, D3DSAMP_MAGFILTER, D3DSAMP_MIPFILTER})
        gpu.SetSamplerState(0,filter,D3DTEXF_LINEAR);
    gpu.SetSamplerState(0,D3DSAMP_ADDRESSU,D3DTADDRESS_WRAP);
    gpu.SetSamplerState(0,D3DSAMP_ADDRESSV,D3DTADDRESS_WRAP);
    D3DSURFACE_DESC desc{};
    Check(target.GetDesc(&desc), "get sampler viewport");
    const auto sample = [&](float dudx, float dvdx, float dudy, float dvdy, float centerU = .5f) {
        struct Vertex { float x,y,z,nx,ny,nz,u,v; };
        // Sample (8,8) at a known texel phase for every gradient.
        const float u = (centerU-8*(dudx+dudy))/64, v = (.5f-8*(dvdx+dvdy))/32;
        const float ux = dudx*desc.Width/64, vx = dvdx*desc.Width/32;
        const float uy = dudy*desc.Height/64, vy = dvdy*desc.Height/32;
        const Vertex quad[] = {{-1,1,.5f,0,0,1,u,v}, {1,1,.5f,0,0,1,u+ux,v+vx},
                               {-1,-1,.5f,0,0,1,u+uy,v+vy}, {1,-1,.5f,0,0,1,u+ux+uy,v+vx+vy}};
        Check(gpu.BeginScene(), "begin sampler test");
        Check(gpu.DrawPrimitiveUP(D3DPT_TRIANGLESTRIP,2,quad,sizeof(Vertex)), "draw calibration quad");
        Check(gpu.EndScene(), "end sampler test");
        Check(gpu.GetRenderTargetData(&target,&readback), "read sampler result");
        D3DLOCKED_RECT lock{};
        Check(readback.LockRect(&lock,nullptr,D3DLOCK_READONLY), "lock sampler result");
        const auto* row = reinterpret_cast<DWORD*>(static_cast<char*>(lock.pBits) + 8*lock.Pitch);
        const DWORD pixel = row[8];
        Check(readback.UnlockRect(), "unlock sampler result");
        return pixel;
    };
    for (const auto [lod,red] : {std::pair{1.125f,24}, std::pair{1.5f,36}, std::pair{1.875f,48}}) {
        const auto d = std::exp2(lod);
        const DWORD result = sample(d,0,0,d);
        std::printf("Sampler LOD %.3f result %08x expected red %d\n", lod, result, red);
        Require(std::abs(int((result>>16)&255)-red) <= 1, "vessel mip transition");
    }
    // Two xps15 chart cells with the same 2.5:1 aspect ratio and minor-axis
    // LOD 1.5. Rotating the gradients changes the red mip weight.
    const float d = std::exp2(1.5f);
    const float angle = float(std::acos(-1.)/8), c = std::cos(angle), s = std::sin(angle);
    const DWORD oblique = sample(2.5f*d*c, 2.5f*d*s, -d*s, d*c);
    const DWORD diagonal = sample(1.75f*d, .75f*d, .75f*d, 1.75f*d);
    Require(std::abs(int((oblique>>16)&255)-33) <= 1, "rotated vessel mip weight");
    Require(std::abs(int((diagonal>>16)&255)-41) <= 1, "diagonal vessel mip weight");
    // The xps15 impulse at the texel centre gives green 50 at 4:1.
    Require(std::abs(int((sample(4,0,0,1)>>8)&255)-50) <= 3, "vessel anisotropic footprint");
    // At minor-axis LOD 2.5 and a 2.6:1 aspect ratio, the Windows impulse
    // contributes 11 levels from mip 2 and 90 from mip 3 at base texel 2.
    const float scale = std::exp2(2.5f);
    const DWORD transition = sample(2.6f*scale,0,0,scale,2.f);
    Require(std::abs(int((transition>>8)&255)-101) <= 4, "per-mip vessel filter footprint");
    gpu.SetTexture(0,nullptr);
}

void CheckDepth(int requestedSamples, bool requireFourSamples)
{
    constexpr unsigned size = 32;
    std::unique_ptr<SDL_Window, decltype(&SDL_DestroyWindow)> window(
        SDL_CreateWindow("Orbital depth regression", size, size, SDL_WINDOW_HIDDEN | SDL_WINDOW_VULKAN),
        SDL_DestroyWindow);
    Require(bool(window), SDL_GetError());
    Com<IDirect3D9> api(CreateOrbitalD3D());
    Require(bool(api), "DXVK Native Direct3DCreate9");
    D3DPRESENT_PARAMETERS params{};
    params.Windowed = TRUE;
    params.SwapEffect = D3DSWAPEFFECT_DISCARD;
    params.BackBufferFormat = D3DFMT_X8R8G8B8;
    params.BackBufferWidth = params.BackBufferHeight = size;
    params.hDeviceWindow = dxvk::wsi::toHwnd(window.get());
    params.EnableAutoDepthStencil = TRUE;
    params.AutoDepthStencilFormat = orbitalDepthFormat;
    IDirect3DDevice9* raw = nullptr;
    Check(CreateOrbitalDevice(*api, params, requestedSamples, D3DCREATE_HARDWARE_VERTEXPROCESSING, &raw),
          "create DXVK device");
    Com<IDirect3DDevice9> gpu(raw);
    IDirect3DSurface9* surface = nullptr;
    Check(gpu->GetRenderTarget(0, &surface), "get color target");
    Com<IDirect3DSurface9> back(surface);
    D3DSURFACE_DESC desc{};
    Check(back->GetDesc(&desc), "inspect actual scene target");
    if (requireFourSamples)
        Require(desc.MultiSampleType == D3DMULTISAMPLE_4_SAMPLES, "hardware run requires a 4x scene target");
    std::printf("Requested %d scene samples, selected %d\n", requestedSamples, std::max(1,int(desc.MultiSampleType)));
    Com<IDirect3DSurface9> resolved;
    if (desc.MultiSampleType != D3DMULTISAMPLE_NONE) {
        Check(gpu->CreateRenderTarget(size, size, desc.Format, D3DMULTISAMPLE_NONE, 0, FALSE, &surface, nullptr),
              "create resolve target");
        resolved.reset(surface);
    }
    Check(gpu->CreateOffscreenPlainSurface(size,size,params.BackBufferFormat,D3DPOOL_SYSTEMMEM,
          &surface,nullptr), "create readback surface");
    Com<IDirect3DSurface9> readback(surface);
    Check(gpu->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE), "set screen vertex format");
    Check(gpu->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE), "set two-sided fixture");
    Check(gpu->SetRenderState(D3DRS_LIGHTING, FALSE), "disable lighting");
    Check(gpu->SetRenderState(D3DRS_ZENABLE, TRUE), "enable depth testing");
    Check(gpu->SetRenderState(D3DRS_ZWRITEENABLE, TRUE), "enable depth writes");
    Check(gpu->SetRenderState(D3DRS_ZFUNC, D3DCMP_GREATEREQUAL), "set reverse depth test");
    Check(gpu->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1), "select vertex color");
    Check(gpu->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE), "set vertex color input");

    for (const auto& distances : {std::pair{393000.,400000.}, std::pair{10000000.,11000000.}, std::pair{200000000.,201000000.}}) {
        for (bool nearFirst : {false,true}) {
            constexpr D3DCOLOR nearColor = D3DCOLOR_XRGB(0,255,0), farColor = D3DCOLOR_XRGB(255,0,0);
            Check(gpu->Clear(0,nullptr,D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER,0,0,0), "clear reverse depth");
            Check(gpu->BeginScene(), "begin depth fixture");
            DrawTriangle(*gpu, nearFirst ? distances.first : distances.second, nearFirst ? nearColor : farColor);
            DrawTriangle(*gpu, nearFirst ? distances.second : distances.first, nearFirst ? farColor : nearColor);
            Check(gpu->EndScene(), "end depth fixture");
            if (resolved)
                Check(gpu->StretchRect(back.get(), nullptr, resolved.get(), nullptr, D3DTEXF_NONE), "resolve scene");
            Check(gpu->GetRenderTargetData(resolved ? resolved.get() : back.get(), readback.get()),
                  "read orbital depth result");
            D3DLOCKED_RECT lock{};
            Check(readback->LockRect(&lock,nullptr,D3DLOCK_READONLY), "lock orbital depth result");
            const auto* row = static_cast<const unsigned char*>(lock.pBits) + 8*lock.Pitch;
            const auto sample = reinterpret_cast<const DWORD*>(row)[8];
            unsigned partial = 0;
            if (resolved) {
                for (unsigned y = 0; y < size; ++y) {
                    const auto* pixels = static_cast<const unsigned char*>(lock.pBits) + y*lock.Pitch;
                    for (unsigned x = 0; x < size; ++x) {
                        const auto green = pixels[4*x+1];
                        if (green > 0 && green < 255) ++partial;
                    }
                }
            }
            Check(readback->UnlockRect(), "unlock orbital depth result");
            Require(!resolved || partial > 0, "multisampled edge lost partial coverage at resolve");
            Require((sample & 0xffffff) == (nearColor & 0xffffff), "far triangle hid nearer orbital triangle");
        }
    }
    if (requestedSamples == 0) {
        CheckShadowReceiver(*gpu,*back,*readback);
        CheckCloudPasses(*gpu);
        CheckVesselDiffuse(*gpu,*back,*readback);
    }
}
} // namespace

int main(int argc, char** argv)
{
    try {
        CheckEclipse();
        Require(SDL_setenv_unsafe("DXVK_WSI_DRIVER", "SDL3", 1) == 0, "select DXVK SDL3 WSI");
        Require(SDL_Init(SDL_INIT_VIDEO), SDL_GetError());
        CheckDepth(0, false);
        CheckDepth(4, argc == 2 && std::string_view(argv[1]) == "--require-4x");
        SDL_Quit();
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%s\n", e.what());
        SDL_Quit();
        return 1;
    }
}
