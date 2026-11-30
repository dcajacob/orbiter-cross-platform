// Licensed under the MIT License
#include "CommunityShaders.h"
#include <d3d9.h>
#include <SDL3/SDL_timer.h>
#include <array>
#include <memory>
#include <stdexcept>

namespace {
void Verify(bool condition, const char* failure)
{
    if (!condition) throw std::runtime_error(failure);
}
struct Release {
    template<class T> void operator()(T* object) const { object->Release(); }
};
template<class T> using Com = std::unique_ptr<T,Release>;

Com<IDirect3DVertexShader9> VertexShader(IDirect3DDevice9& gpu, const DWORD* code)
{
    IDirect3DVertexShader9* shader = nullptr;
    Verify(SUCCEEDED(gpu.CreateVertexShader(code,&shader)), "create cloud test vertex shader");
    return Com<IDirect3DVertexShader9>(shader);
}

Com<IDirect3DPixelShader9> PixelShader(IDirect3DDevice9& gpu, const DWORD* code)
{
    IDirect3DPixelShader9* shader = nullptr;
    Verify(SUCCEEDED(gpu.CreatePixelShader(code,&shader)), "create cloud test pixel shader");
    return Com<IDirect3DPixelShader9>(shader);
}
} // namespace

void CheckCloudPasses(IDirect3DDevice9& gpu)
{
    auto meshVS = VertexShader(gpu,FAST_VS);
    auto shellVS = VertexShader(gpu,PlanetTechVS);
    auto glassPS = PixelShader(gpu,VesselCloudPS);
    auto shellPS = PixelShader(gpu,CloudFacePS);
    IDirect3DQuery9* raw = nullptr;
    Verify(SUCCEEDED(gpu.CreateQuery(D3DQUERYTYPE_OCCLUSION,&raw)), "create cloud sample query");
    Com<IDirect3DQuery9> query(raw);
    const auto constant = [&](int slot,const std::array<float,4>& data) {
        gpu.SetVertexShaderConstantF(slot,data.data(),1);
        gpu.SetPixelShaderConstantF(slot,data.data(),1);
    };
    const float world[16] = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    const float projection[16] = {1,0,0,0, 0,1,0,0, 0,0,0,0, 0,0,.5f,1};
    gpu.SetVertexShaderConstantF(0,world,4);
    gpu.SetVertexShaderConstantF(4,projection,4);
    gpu.SetRenderState(D3DRS_ZENABLE,FALSE);
    gpu.SetRenderState(D3DRS_CULLMODE,D3DCULL_NONE);
    gpu.SetFVF(D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_TEX1);
    constant(26,{0,0,1,.005f});
    constant(27,{1,1,0,0});
    gpu.SetVertexShader(meshVS.get());
    gpu.SetPixelShader(glassPS.get());

    // Orthographic XY projection keeps the triangle fixed as its three
    // camera-relative Z coordinates move across either cloud boundary.
    const auto samples = [&](float left, float right, float normal) {
        struct Vertex { float x,y,z,nx,ny,nz,u,v; };
        const Vertex triangle[] = {{-.8f,-.8f,left,0,0,normal,0,0},
            {.8f,-.8f,right,0,0,normal,0,0},{0,.8f,left,0,0,normal,0,0}};
        Verify(SUCCEEDED(gpu.BeginScene()), "begin cloud sample query");
        Verify(SUCCEEDED(query->Issue(D3DISSUE_BEGIN)), "begin counting cloud samples");
        Verify(SUCCEEDED(gpu.DrawPrimitiveUP(D3DPT_TRIANGLELIST,1,triangle,sizeof(Vertex))), "draw cloud test");
        Verify(SUCCEEDED(query->Issue(D3DISSUE_END)), "end counting cloud samples");
        Verify(SUCCEEDED(gpu.EndScene()), "end cloud sample query");
        DWORD result = 0;
        HRESULT status;
        const auto deadline = SDL_GetTicks() + 10000;
        while ((status=query->GetData(&result,sizeof(result),D3DGETDATA_FLUSH)) == S_FALSE &&
            SDL_GetTicks() < deadline) SDL_Delay(1);
        Verify(status == S_OK, "read cloud coverage");
        return result;
    };
    const auto counts = [&](float left,float right) {
        std::array<DWORD,3> result;
        for (int pass = 0; pass < 3; ++pass) {
            constant(30,{.01f,float(pass),0,0});
            result[pass] = samples(left,right,-1);
        }
        return result;
    };
    constant(29,{0,0,-2,3}); // eye at z=-200; radius 100
    auto near = counts(50,50);
    Verify(near[0] && !near[1] && !near[2], "foreground glass lost");
    const auto total = near[0];
    Verify(counts(150,150) == std::array<DWORD,3>{0,total,0}, "glass inside shell");
    Verify(counts(350,350) == std::array<DWORD,3>{0,0,total}, "glass beyond both cloud faces");
    const auto crossing = counts(50,350);
    Verify(crossing[0] && crossing[1] && crossing[2] && crossing[0]+crossing[1]+crossing[2] == total,
        "a crossing polygon must draw every sample in exactly one interval");
    constant(29,{0,0,-.5f,-.75f}); // camera inside, one positive root
    Verify(counts(100,100) == near, "glass between camera and cloud underside");
    Verify(counts(200,200) == std::array<DWORD,3>{0,0,total}, "glass past cloud underside");
    constant(29,{2,0,0,3}); // viewing past limb, no intersections
    Verify(counts(350,350) == near, "glass on ray missing Earth");

    gpu.SetVertexShader(shellVS.get());
    gpu.SetPixelShader(shellPS.get());
    for (float face : {-1.f,1.f}) {
        constant(30,{0,0,face,0});
        Verify(samples(100,100,-face) == total && samples(100,100,face) == 0,
            "selected incorrect cloud shell face");
    }
}
