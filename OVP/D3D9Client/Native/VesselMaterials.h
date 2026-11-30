// Native subset of OVP MaterialMgr.cpp, LGPL v3.
#pragma once
#include "VulkanScene.h"
#include "Production/ResourceResolver.h"
#include <algorithm>
#include <fstream>
#include <optional>
#include <sstream>

namespace orbiter::vulkan {

struct VesselMaterials {
    using Color = std::array<float,4>;
    struct Override {
        std::optional<Color> diffuse, ambient, emissive, specular, reflect, fresnel, smoothness;
    };
    struct MeshConfig {
        std::map<unsigned, Override> materials;
        bool customShader = false;
    };
    std::map<std::string, MeshConfig> meshes;

    static VesselMaterials Load(const production::ResourceResolver* configs, std::string vesselClass)
    {
        VesselMaterials result;
        if (!configs) return result;
        std::replace(vesselClass.begin(), vesselClass.end(), '/', '_');
        std::replace(vesselClass.begin(), vesselClass.end(), '\\', '_');
        const auto file = "GC/" + vesselClass + ".cfg";
        if (!configs->Contains(file)) return result;
        std::ifstream stream(configs->Resolve(file));
        return Read(stream);
    }

    static VesselMaterials Read(std::istream& stream)
    {
        VesselMaterials result;
        MeshConfig* mesh = nullptr;
        Override* material = nullptr;
        std::string line, key;
        while (std::getline(stream, line)) {
            std::istringstream fields(line);
            if (!(fields >> key)) continue;
            if (key == "MESH") {
                std::string name;
                mesh = nullptr;
                material = nullptr;
                if (fields >> name && name != "???") {
                    std::replace(name.begin(), name.end(), '\\', '/');
                    mesh = &result.meshes[name];
                }
            } else if (key == "SHADER" && mesh) {
                std::string name;
                if (fields >> name) mesh->customShader = name == "Metalness";
            } else if (key == "MATERIAL" && mesh) {
                int index = -1;
                material = (fields >> index && index >= 0) ? &mesh->materials[unsigned(index)] : nullptr;
            } else if (material) {
                Color color{};
                if (key == "SMOOTHNESS" || key == "ROUGHNESS") {
                    if (fields >> color[0]) {
                        if (!(fields >> color[1])) color[1] = 1;
                        material->smoothness = color;
                    }
                    continue;
                }
                if (!(fields >> color[0] >> color[1] >> color[2])) continue;
                if (key == "AMBIENT") material->ambient = color;
                if (key == "EMISSIVE") material->emissive = color;
                if (key == "REFLECT") material->reflect = color;
                if (key == "FRESNEL") {
                    // File order is power, lobe exponent, intensity.
                    const float exponent = color[1] < 10 ? 1024.f : color[1];
                    material->fresnel = Color{color[0], color[2], exponent, 0};
                }
                if (fields >> color[3]) {
                    if (key == "DIFFUSE") material->diffuse = color;
                    if (key == "SPECULAR") material->specular = color;
                }
            }
        }
        return result;
    }

    void Apply(const char* filename, unsigned materialCount, std::vector<Group>& groups, std::size_t first) const
    {
        if (!filename) return;
        std::string name(filename);
        std::replace(name.begin(), name.end(), '\\', '/');
        const auto found = meshes.find(name);
        if (found == meshes.end()) return;
        const auto& mesh = found->second;
        bool advanced = false;
        for (auto i = first; i < groups.size(); ++i) {
            auto& group = groups[i];
            const auto it = mesh.materials.find(group.sourceMaterial);
            if (it == mesh.materials.end() || group.sourceMaterial >= materialCount) continue;
            const auto& override = it->second;
            if (override.ambient) group.material.ambient = *override.ambient;
            if (override.emissive) group.material.emission = *override.emissive;
            if (override.diffuse) {
                group.material.diffuse = *override.diffuse;
                group.pass = group.material.diffuse[3] < .999f ? DrawPass::Translucent : DrawPass::Opaque;
            }
            if (override.specular) group.material.specular = *override.specular;
            if (override.reflect) group.reflect = *override.reflect;
            if (override.fresnel) group.fresnel = *override.fresnel;
            if (override.smoothness) group.smoothness = *override.smoothness;
            // Legacy reflect + smoothness with no explicit specular selects the
            // donor's PBR conversion. Other stock materials retain specular power.
            group.convertReflectivity = override.reflect && override.smoothness && !override.specular;
            advanced |= override.reflect.has_value() || override.fresnel.has_value() || override.smoothness.has_value();
        }
        // The community client selects FAST or PBR once for the whole source mesh.
        if (advanced && !mesh.customShader)
            for (auto i = first; i < groups.size(); ++i) groups[i].pbr = true;
    }
};

} // namespace orbiter::vulkan
