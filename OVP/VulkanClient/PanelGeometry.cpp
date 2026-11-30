// Licensed under the MIT License
#include "OrbiterScene.h"

#include <algorithm>
#include <limits>

namespace orbiter::vulkan {

void OrbiterScene::Panel(SURFHANDLE* surfaces, MESHHANDLE mesh, const MATRIX3& tx,
    float alpha, bool additive, const std::function<SURFHANDLE(int)>& mfd)
{
    constexpr auto defaultTexture = std::numeric_limits<unsigned>::max();
    auto slot = defaultTexture;
    for (unsigned i = 0; mesh && i < oapiMeshGroupCount(mesh); ++i) {
        const auto* g = oapiMeshGroup(mesh, i);
        if (!g || (g->UsrFlag & 2) || !g->nIdx) continue;
        if (g->TexIdx != defaultTexture - 1) slot = g->TexIdx;
        SURFHANDLE handle = nullptr;
        if (slot != defaultTexture) {
            handle = slot >= TEXIDX_MFD0 ? mfd(int(slot - TEXIDX_MFD0)) :
                (surfaces ? surfaces[slot] : oapiGetTextureHandle(mesh, slot + 1));
            if (!Lookup(handle)) continue;
        }
        scene_.PanelGroup(Lookup(handle), *g, tx, alpha, additive);
    }
}

void Scene::PanelGroup(const TextureData* image, const MESHGROUP& group, const MATRIX3& tx,
    float alpha, bool additive)
{
    const auto first = Uint32(panelVertices_.size());
    for (unsigned i = 0; i < group.nIdx; ++i) {
        if (group.Idx[i] >= group.nVtx) {
            panelVertices_.resize(first);
            return;
        }
        const auto& v = group.Vtx[group.Idx[i]];
        panelVertices_.push_back({float(v.x*tx.m11 + v.y*tx.m12 + tx.m13),
            float(v.x*tx.m21 + v.y*tx.m22 + tx.m23), v.tu, v.tv});
    }
    panelBatches_.push_back({image ? image : &panelWhite_, first, group.nIdx, alpha, additive});
}

void Scene::PanelQuad(const TextureData* image, float width, float height, float alpha, bool additive)
{
    const auto first = Uint32(panelVertices_.size());
    panelVertices_.push_back({0.0f, 0.0f, 0.0f, 0.0f});
    panelVertices_.push_back({width, 0.0f, 1.0f, 0.0f});
    panelVertices_.push_back({0.0f, height, 0.0f, 1.0f});
    panelVertices_.push_back({width, 0.0f, 1.0f, 0.0f});
    panelVertices_.push_back({width, height, 1.0f, 1.0f});
    panelVertices_.push_back({0.0f, height, 0.0f, 1.0f});
    panelBatches_.push_back({image ? image : &panelWhite_, first, 6, alpha, additive});
}

} // namespace orbiter::vulkan
