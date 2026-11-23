#pragma once

#include "mikumikustudio/deformed_mesh_capture.hpp"
#include "mikumikustudio/d3dx_dyn.hpp"
#include <cmath>
#include <map>
#include <stdexcept>

namespace mikumikustudio::mesh_data { struct Mesh; }
namespace mikumikustudio { class MMDApp; namespace mdl { struct AccessoryRecord; } }
namespace mikumikustudio::native_mesh {

// Sample into an accessory's source mesh in its local coordinate system.
void ReplayAccessoryMesh(const void* accessory, double seconds, const float* world, mesh_data::Mesh& mesh);
mesh_data::Mesh ReadAccessorySourceMesh(MMDApp&, const mdl::AccessoryRecord&, std::uint64_t copyBudget);
std::uint32_t BakedMaterialIndex(const std::string& name);
void ApplyBakedMeshSamples(const std::vector<deformed_mesh_capture::Mesh>&, bool local,
    const float* world, mesh_data::Mesh& mesh);

// Native posed buffers and MMV's evaluated meshes share these vertex and
// triangle fields. Serialize both in the same archive coordinate system.
template<class MeshView>
void CaptureBakeGeometry(const std::string& object, const MeshView& mesh, const float* world,
                         std::vector<deformed_mesh_capture::Mesh>& output) {
    if (!mesh.triangleCount) return;
    if (!mesh.vertices || !mesh.triangles) throw std::runtime_error("Missing mesh bake geometry");
    auto& dx = d3dx::Get();
    const auto* transform = reinterpret_cast<const d3dx::D3DXMATRIXF*>(world);
    d3dx::D3DXMATRIXF inverse{};
    if (!dx.inverse(&inverse, nullptr, transform)) throw std::runtime_error("Cannot bake a singular object transform");
    const auto* inv = reinterpret_cast<const float*>(&inverse);
    struct Part {
        deformed_mesh_capture::Mesh mesh;
        std::map<uint32_t, int32_t> remap;
    };
    std::map<uint32_t, Part> parts;
    for (uint32_t i = 0; i < mesh.triangleCount; ++i) {
        const auto& triangle = mesh.triangles[i];
        if (triangle.material >= mesh.materialCount) throw std::runtime_error("Invalid mesh bake material index");
        auto& part = parts[triangle.material];
        for (const auto index : {triangle.vertex[0], triangle.vertex[2], triangle.vertex[1]}) {
            if (index >= mesh.vertexCount) throw std::runtime_error("Invalid mesh bake vertex index");
            const auto row = part.remap.emplace(index, static_cast<int32_t>(part.remap.size()));
            if (row.second) {
                const auto& vertex = mesh.vertices[index];
                float p[4]{};
                dx.vec3Transform(p, vertex.position, transform);
                if (!std::isfinite(p[0]) || !std::isfinite(p[1]) || !std::isfinite(p[2]) ||
                    !std::isfinite(p[3]) || std::abs(p[3]) < 1e-8f)
                    throw std::runtime_error("Invalid mesh bake position");
                part.mesh.positions.push_back({p[0]/p[3], p[1]/p[3], -p[2]/p[3]});
                part.mesh.uvs.push_back({vertex.uv[0], 1.f-vertex.uv[1]});
                part.mesh.sourceVertices.push_back(vertex.sourceVertex);
                std::array<float, 3> normal{};
                for (int r = 0; r < 3; ++r) for (int c = 0; c < 3; ++c)
                    normal[r] += inv[r*4+c] * vertex.normal[c];
                const auto length = std::hypot(normal[0], normal[1], normal[2]);
                if (length > 1e-8f) for (auto& n : normal) n /= length;
                normal[2] = -normal[2];
                part.mesh.normals.push_back(normal);
            }
            part.mesh.indices.push_back(row.first->second);
        }
    }
    for (auto& [material, part] : parts) {
        part.mesh.name = object + "_material_" + std::to_string(material) + "_shader_0_pass_0";
        output.push_back(std::move(part.mesh));
    }
}

}
