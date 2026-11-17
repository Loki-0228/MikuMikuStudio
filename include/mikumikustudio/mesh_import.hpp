#pragma once

#include <filesystem>
#include <string>
#include <vector>
#include "mikumikustudio/mesh_bake_cache.hpp"

namespace mikumikustudio::mesh_import {
// The renderer replaces this invisible triangle with the sampled mesh.
inline constexpr char kAccessoryAnchor[] = "xof 0303txt 0032\nMesh { 3; 0.0;0.0;0.0;,0.0;0.0;0.0;,0.0;0.0;0.0;;"
    "1;3;0,1,2;;MeshMaterialList {1;1;0;;Material {0.8;0.8;0.8;1.0;;"
    "0.0;0.0;0.0;0.0;;0.0;0.0;0.0;;}}}";

// Animated mesh formats installed through the mesh cache.
bool IsSupported(const wchar_t* path) noexcept;
bool IsFbx(const wchar_t* path) noexcept;
bool IsObj(const wchar_t* path) noexcept;

struct ObjMaterial {
    D3DMATERIAL9 material;
    std::filesystem::path diffuseTexture;
};

// OBJ creates a regular accessory mesh, with no dependency on the bake cache.
HRESULT LoadObj(const std::filesystem::path& input, IDirect3DDevice9* device,
                void** mesh, std::vector<ObjMaterial>& materials);

bool OpenFbx(const std::filesystem::path& input, int accessorySlot, int& lastFrame,
             mesh_bake_cache::LiveSampler& sampler, std::string& error);

// Convert to the project cache format without modifying the scene. The caller
// owns the staging path and installs the finished archive for accessorySlot.
bool Convert(const std::filesystem::path& input, const std::filesystem::path& output,
             int accessorySlot, int& lastFrame, std::string& error);
}
