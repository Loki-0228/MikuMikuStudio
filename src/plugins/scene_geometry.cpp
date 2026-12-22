#include "scene_geometry.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/bind_vertices.hpp"
#include "mikumikustudio/model_toon_path.hpp"
#include "mikumikustudio/shared_toon.hpp"
#include "mikumikustudio/accessory_layout.hpp"
#include "mikumikustudio/mesh_bake_cache.hpp"
#include "mikumikustudio/d3dx_mesh.hpp"
#include "mikumikustudio/text_encoding.hpp"
#include "mikumikustudio/texture_lookup.hpp"
#include <cmath>
#include <numeric>
#include <wrl/client.h>
#include "scene_digest.hpp"

namespace mikumikustudio::plugins {
namespace {
template<class T, size_t N> void Copy(T (&out)[N], const T (&in)[N]) { std::copy(in, in + N, out); }
struct Geometry {
    D3DRenderer* textureRenderer = nullptr;
    std::vector<MmsVertexV1> vertices;
    std::vector<MmsTriangleV1> triangles;
    std::vector<MmsWeightV1> weights;
    std::vector<MmsMaterialV1> materials;
    std::vector<MmsTextureV1> textures;
};
// Vertices are captured in source order. Walk the already published IDs
// once; a new or sparse identity table only needs lookups for missing keys.
class VertexIds {
    static constexpr uint64_t first = uint64_t(MMS_CHANNEL_MESH) << 32;
    SceneIdentity& ids;
    const void* token;
    using Iterator = decltype(SceneIdentity::Entry::elements)::const_iterator;
    Iterator current, end;
public:
    VertexIds(SceneIdentity& owner, const void* source) : ids(owner), token(source) {
        const auto& elements = ids.Get(token).elements;
        current = elements.lower_bound(first);
        end = elements.end();
    }
    MmsId Next(uint32_t index) {
        if (current != end && current->first == (first | index)) return (current++)->second;
        return ids.Element(token, MMS_CHANNEL_MESH, index);
    }
};
MmsId Texture(SceneIdentity& ids, SceneData& data, Geometry& result,
    const void* token, uint32_t slot, const wchar_t* path, bool fileBacked = true) {
    // The X importer identifies the screen sampler by type and leaves its path empty.
    if (!fileBacked && (!path || !*path)) path = L"screen.bmp";
    if (!path || !*path) return {};
    MmsTextureV1 value{}; value.h = Header<MmsTextureV1>();
    value.id = ids.Element(token, MMS_CHANNEL_TEXTURES, slot);
    if (!fileBacked) data.virtualTextures.insert(value.id);
    value.path = data.Keep(Utf8(path)); value.revision = 1;
    D3DSURFACE_DESC level{};
    if (fileBacked && DescribeTextureResource(result.textureRenderer, path, level, value.revision)) {
        value.width = level.Width;
        value.height = level.Height;
        value.format = static_cast<uint32_t>(level.Format);
    }
    result.textures.push_back(value); return value.id;
}
MmsMaterialV1 Material(SceneIdentity& ids, const void* token, uint32_t index) {
    MmsMaterialV1 value{}; value.h = Header<MmsMaterialV1>();
    value.id = value.sourceId = ids.Element(token, MMS_CHANNEL_MATERIALS, index);
    std::fill(value.textureMul, value.textureMul + 4, 1.f);
    std::fill(value.sphereMul, value.sphereMul + 4, 1.f);
    std::fill(value.toonMul, value.toonMul + 4, 1.f);
    return value;
}
MmsResult Model(SceneIdentity& ids, SceneData& data, Geometry& result, const void* token,
    bool needVertices, bool needWeights, bool needMaterials, const MmsBoneV1* bones) {
    const auto& model = *mdl::Mdl(static_cast<const unsigned char*>(token));
    const bool pmx = model.physicsMode == 2;
    if (model.pmxAdditionalUvCount > 4 && pmx) return MMS_E_FAILED;
    if (model.materialCount && !model.materials) return MMS_E_NOT_READY;
    const auto* materials = static_cast<const mdl::ModelMaterialRecord*>(model.materials);
    if (needVertices) {
        if (model.indexCount % 3 || (model.indexCount && !model.indices)) return MMS_E_FAILED;
        if (model.vertexCount && (pmx ? !model.pmxVertices : !model.rawVertices)) return MMS_E_NOT_READY;
        result.vertices.resize(model.vertexCount); result.triangles.resize(model.indexCount / 3);
        if (needWeights) result.weights.resize(model.vertexCount);
        VertexIds vertexIds(ids, token);
        for (uint32_t i = 0; i < model.vertexCount; ++i) {
            auto& vertex = result.vertices[i]; MmsWeightV1 unused{};
            auto& weight = needWeights ? result.weights[i] : unused;
            vertex.sourceVertex = vertexIds.Next(i);
            int32_t boneIndices[4]{-1,-1,-1,-1};
            if (pmx) {
                const auto& source = model.pmxVertices[i];
                Copy(vertex.position, source.position); Copy(vertex.normal, source.normal); Copy(vertex.uv, source.uv);
                vertex.edgeScale = source.edgeScale;
                vertex.flags = source.hasPmxEdgeData ? 0 : MMS_VERTEX_EDGE_DISABLED;
                for (uint32_t set = 0; set < model.pmxAdditionalUvCount; ++set)
                    for (unsigned axis = 0; axis < 4; ++axis)
                        vertex.additionalUv[set * 4 + axis] = source.additionalUvByComponent[axis][set];
                weight.type = uint32_t(source.weightType);
                if (weight.type > MMS_WEIGHT_QDEF) return MMS_E_UNSUPPORTED;
                if (weight.type == MMS_WEIGHT_BDEF1) { boneIndices[0] = source.bone[0]; weight.weights[0] = 1; }
                else if (weight.type == MMS_WEIGHT_BDEF2 || weight.type == MMS_WEIGHT_SDEF) {
                    std::copy(source.bone, source.bone + 2, boneIndices);
                    weight.weights[0] = source.weight[0]; weight.weights[1] = 1.f - source.weight[0];
                } else { Copy(boneIndices, source.bone); Copy(weight.weights, source.weight); }
                if (weight.type == MMS_WEIGHT_SDEF) {
                    Copy(weight.sdefCenter, source.sdef.center); Copy(weight.sdefR0, source.sdef.r0Offset); Copy(weight.sdefR1, source.sdef.r1Offset);
                }
            } else {
                const auto& source = model.rawVertices[i];
                Copy(vertex.position, source.position); Copy(vertex.normal, source.normal); Copy(vertex.uv, source.uv);
                vertex.edgeScale = source.edgeDisabled ? 0.f : 1.f;
                vertex.flags = source.edgeDisabled ? MMS_VERTEX_EDGE_DISABLED : 0;
                weight.type = MMS_WEIGHT_BDEF2; boneIndices[0] = source.bone[0]; boneIndices[1] = source.bone[1];
                weight.weights[0] = source.weightPercent * .01f; weight.weights[1] = 1.f - weight.weights[0];
            }
            for (unsigned n = 0; n < 4; ++n) {
                if (boneIndices[n] >= 0 && uint32_t(boneIndices[n]) < model.boneCount) {
                    if (needWeights) weight.bones[n] = bones ? bones[boneIndices[n]].id :
                        ids.Element(token, MMS_CHANNEL_BONES, uint32_t(boneIndices[n]));
                } else if (weight.weights[n] != 0) return MMS_E_FAILED;
            }
        }
        if (model.morph0Count && !model.morph0Table) return MMS_E_NOT_READY;
        if (!RestoreBindVertices(model, result.vertices.data())) return MMS_E_FAILED;
        for (uint32_t i = 0; i < model.indexCount; ++i) {
            const uint32_t index = pmx ? static_cast<const uint32_t*>(model.indices)[i] : static_cast<const uint16_t*>(model.indices)[size_t(i) * 2];
            if (index >= model.vertexCount) return MMS_E_FAILED;
            result.triangles[i / 3].vertex[i % 3] = index;
        }
        size_t first = 0;
        for (uint32_t i = 0; i < model.materialCount; ++i) {
            const auto count = materials[i].faceVertexCount;
            if (count < 0 || count % 3 || size_t(count / 3) > result.triangles.size() - first) return MMS_E_FAILED;
            const auto id = ids.Element(token, MMS_CHANNEL_MATERIALS, i);
            for (int32_t n = 0; n < count / 3; ++n) result.triangles[first++].material = id;
        }
        if (first != result.triangles.size()) return MMS_E_FAILED;
    }
    if (needMaterials) for (uint32_t i = 0; i < model.materialCount; ++i) {
        const auto& source = materials[i]; auto value = Material(ids, token, i);
        value.name = data.Keep(Utf8(text_encoding::MaterialName(model, i, false)));
        Copy(value.diffuse, source.diffuse); Copy(value.ambient, source.ambient); Copy(value.specular, source.specular);
        value.power = source.specularPower; Copy(value.edgeColor, source.edgeColor); value.edgeSize = source.edgeSize;
        // The legacy byte named doubleSided stores PMD's per-material edge flag.
        value.flags = pmx ? source.flags : (source.doubleSided ? MMS_SCENE_MATERIAL_EDGE : 0u);
        value.sphereMode = source.sphereMode;
        if (pmx && model.materialMorphPools.base) {
            const auto& base = model.materialMorphPools.base[i].channels;
            Copy(value.diffuse, base.diffuse); Copy(value.ambient, base.ambient); Copy(value.specular, base.specular);
            value.power = base.specularPower; Copy(value.edgeColor, base.edgeColor); value.edgeSize = base.edgeSize;
            Copy(value.textureMul, base.textureTint); Copy(value.sphereMul, base.sphereTint); Copy(value.toonMul, base.toonTint);
        }
        value.texture = Texture(ids, data, result, token, i * 3, source.texturePath);
        value.sphere = Texture(ids, data, result, token, i * 3 + 1, source.spherePath);
        const int toon = static_cast<std::int8_t>(source.toonReference);
        if (toon >= 0 && toon < 10 && !SharedToonSlot(model.pmdToonFileNames[toon])) {
            wchar_t path[512];
            if (ModelToonTablePath(model, toon, path))
                value.toon = Texture(ids, data, result, token, i * 3 + 2, path);
        } else if (pmx && toon < -1) {
            value.toon = Texture(ids, data, result, token, i * 3 + 2, source.toonPath);
        }
        result.materials.push_back(value);
    }
    return MMS_OK;
}
// Read only the original accessory mesh retained by the loader. External
// deformation uses a separate native_mesh render object. Every lock is scoped.
template<unsigned Unlock> struct MeshLock {
    void* mesh; bool locked = false;
    ~MeshLock() { if (locked) d3dx::MeshMethod<HRESULT(WINAPI*)(void*), Unlock>(mesh)(mesh); }
};
MmsResult Accessory(SceneIdentity& ids, SceneData& data, Geometry& result, const void* token,
    bool needVertices, bool needWeights, bool needMaterials) {
    const auto& source = *static_cast<const mdl::AccessoryRecord*>(token);
    if (needVertices) {
        if (!source.mesh) return MMS_E_NOT_READY;
        if (d3dx::MeshFvf(source.mesh) != (D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_TEX1)) return MMS_E_UNSUPPORTED;
        const auto vertices = d3dx::MeshMethod<DWORD(WINAPI*)(void*), 5>(source.mesh)(source.mesh);
        const auto faces = d3dx::MeshMethod<DWORD(WINAPI*)(void*), 4>(source.mesh)(source.mesh);
        result.vertices.resize(vertices); result.triangles.resize(faces);
        if (needWeights) { result.weights.resize(vertices); for (auto& weight : result.weights) weight.type = MMS_WEIGHT_NONE; }
        if (vertices) {
            VertexIds vertexIds(ids, token);
            MeshLock<16> lock{source.mesh}; const float* raw = nullptr;
            const auto hr = d3dx::MeshMethod<HRESULT(WINAPI*)(void*, DWORD, const float**), 15>(source.mesh)(source.mesh, D3DLOCK_READONLY, &raw);
            if (FAILED(hr)) return MMS_E_NOT_READY;
            lock.locked = true; if (!raw) return MMS_E_FAILED;
            for (uint32_t i = 0; i < vertices; ++i) {
                auto& vertex = result.vertices[i]; std::memcpy(vertex.position, raw + size_t(i) * 8, 32);
                vertex.sourceVertex = vertexIds.Next(i); vertex.flags = MMS_VERTEX_EDGE_DISABLED;
            }
        }
        if (faces) {
            MeshLock<18> lock{source.mesh}; const void* raw = nullptr;
            const auto hr = d3dx::MeshMethod<HRESULT(WINAPI*)(void*, DWORD, const void**), 17>(source.mesh)(source.mesh, D3DLOCK_READONLY, &raw);
            if (FAILED(hr)) return MMS_E_NOT_READY;
            lock.locked = true; if (!raw) return MMS_E_FAILED;
            const bool wide = (d3dx::MeshOptions(source.mesh) & 1u) != 0;
            for (size_t i = 0; i < size_t(faces) * 3; ++i) {
                const uint32_t index = wide ? static_cast<const uint32_t*>(raw)[i] : static_cast<const uint16_t*>(raw)[i];
                if (index >= vertices) return MMS_E_FAILED; result.triangles[i / 3].vertex[i % 3] = index;
            }
        }
        if (faces) {
            MeshLock<25> lock{source.mesh}; const DWORD* raw = nullptr;
            const auto hr = d3dx::MeshMethod<HRESULT(WINAPI*)(void*, DWORD, const DWORD**), 24>(source.mesh)(source.mesh, D3DLOCK_READONLY, &raw);
            if (FAILED(hr)) return MMS_E_NOT_READY;
            lock.locked = true; if (!raw) return MMS_E_FAILED;
            for (uint32_t i = 0; i < faces; ++i) {
                if (raw[i] >= source.materialCount) return MMS_E_FAILED;
                result.triangles[i].material = ids.Element(token, MMS_CHANNEL_MATERIALS, raw[i]);
            }
        }
    }
    if (needMaterials) {
        if (source.materialCount && !source.materials) return MMS_E_NOT_READY;
        const auto names = mesh_bake_cache::ImportedMaterialNames(token);
        for (uint32_t i = 0; i < source.materialCount; ++i) {
            const auto& material = static_cast<const D3DMATERIAL9*>(source.materials)[i]; auto value = Material(ids, token, i);
            value.name = data.Keep(names && i < names->size() && !(*names)[i].empty()
                ? Utf8((*names)[i]) : "subset" + std::to_string(i));
            std::memcpy(value.diffuse, &material.Diffuse, 16); std::memcpy(value.ambient, &material.Ambient, 12);
            std::memcpy(value.specular, &material.Specular, 12); value.power = material.Power;
            if (source.texturePaths) {
                const auto* paths = reinterpret_cast<const wchar_t*>(source.texturePaths[i]);
                const auto type = source.textureTypes ? source.textureTypes[i] : 0;
                if (type == 1 || type == 2) { value.sphere = Texture(ids, data, result, token, i * 3 + 1, paths); value.sphereMode = type; }
                else {
                    value.texture = Texture(ids, data, result, token, i * 3, paths, type != 3);
                    value.sphere = Texture(ids, data, result, token, i * 3 + 1, paths + 512);
                    value.sphereMode = type == 4 ? 1u : type == 5 ? 2u : 0u;
                }
            }
            result.materials.push_back(value);
        }
    }
    return MMS_OK;
}
}
MmsResult CopySceneTextureImage(D3DRenderer* renderer, const MmsTextureV1& snapshot,
                                const MmsRenderImageApiV1& images, MmsHandle* out) {
    if (!out) return MMS_E_ARGUMENT;
    if (!renderer) return MMS_E_NOT_READY;
    const auto path = Wide(String(snapshot.path));
    const auto* entry = FindTextureResource(renderer, path.c_str());
    if (texture_lookup_detail::index.generation != snapshot.revision) return MMS_E_STALE;
    if (!entry || !entry->comObject) return MMS_E_NOT_FOUND;

    Microsoft::WRL::ComPtr<IDirect3DTexture9> texture;
    if (FAILED(entry->comObject->QueryInterface(IID_PPV_ARGS(texture.GetAddressOf())))) return MMS_E_FAILED;
    D3DSURFACE_DESC level{};
    if (!texture || FAILED(texture->GetLevelDesc(0, &level))) return MMS_E_FAILED;
    if (level.Width != snapshot.width || level.Height != snapshot.height ||
        static_cast<uint32_t>(level.Format) != snapshot.format) return MMS_E_STALE;

    MmsRenderImageDescV1 desc{};
    desc.h = Header<MmsRenderImageDescV1>();
    desc.width = level.Width;
    desc.height = level.Height;
    desc.colorSpace = MMS_IMAGE_COLOR_UNKNOWN;
    switch (level.Format) {
    case D3DFMT_A8R8G8B8: case D3DFMT_X8R8G8B8: desc.format = MMS_IMAGE_BGRA8; break;
    case D3DFMT_A8B8G8R8: case D3DFMT_X8B8G8R8: desc.format = MMS_IMAGE_RGBA8; break;
    default: return MMS_E_UNSUPPORTED;
    }
    const bool opaque = level.Format == D3DFMT_X8R8G8B8 || level.Format == D3DFMT_X8B8G8R8;
    desc.alphaMode = opaque ? MMS_IMAGE_ALPHA_OPAQUE : MMS_IMAGE_ALPHA_UNKNOWN;
    MmsRenderImageCapsV1 caps{};
    if (const auto status = images.getCapabilities(images.context, &caps)) return status;
    const uint64_t rowBytes = uint64_t(level.Width) * 4;
    if (!rowBytes || !level.Height) return MMS_E_FAILED;
    if (level.Width > caps.maxWidth || level.Height > caps.maxHeight ||
        rowBytes > caps.maxImageBytes / level.Height || rowBytes > SIZE_MAX / level.Height) return MMS_E_MEMORY;

    // Only X8 requires a temporary copy: its unused byte need not contain 255.
    std::vector<unsigned char> normalized;
    if (opaque) normalized.resize(static_cast<size_t>(rowBytes * level.Height));
    D3DLOCKED_RECT locked{};
    if (FAILED(texture->LockRect(0, &locked, nullptr, D3DLOCK_READONLY))) return MMS_E_FAILED;
    MmsHandle image = 0;
    const auto copied = Boundary([&]() -> MmsResult {
        if (!locked.pBits || locked.Pitch <= 0 || uint64_t(locked.Pitch) < rowBytes) return MMS_E_FAILED;
        const uint64_t extent = uint64_t(level.Height - 1) * locked.Pitch + rowBytes;
        if (extent > SIZE_MAX || uintptr_t(locked.pBits) > UINTPTR_MAX - (extent - 1)) return MMS_E_FAILED;
        desc.rowStride = locked.Pitch;
        MmsBytes pixels{locked.pBits, extent};
        if (opaque) {
            for (uint32_t y = 0; y < level.Height; ++y) {
                auto* dest = normalized.data() + size_t(y * rowBytes);
                std::memcpy(dest, static_cast<const unsigned char*>(locked.pBits) + size_t(y) * locked.Pitch,
                            static_cast<size_t>(rowBytes));
                for (size_t alpha = 3; alpha < rowBytes; alpha += 4) dest[alpha] = 255;
            }
            pixels = {normalized.data(), normalized.size()};
            desc.rowStride = rowBytes;
        }
        return images.createCpu(images.context, &desc, pixels, &image);
    });
    const HRESULT unlocked = texture->UnlockRect(0);
    if (copied != MMS_OK) return copied;
    if (FAILED(unlocked)) {
        images.release(images.context, image);
        return MMS_E_FAILED;
    }
    *out = image;
    return MMS_OK;
}

MmsResult CaptureBindGeometry(SceneIdentity& ids, SceneData& data, SceneData::Channels& record,
    const void* token, uint32_t kind, uint64_t channels, GeometryDigests& digests, D3DRenderer* renderer) {
    const bool vertices = (channels & (MMS_CHANNEL_MESH | MMS_CHANNEL_BINDING)) != 0;
    const bool weights = (channels & MMS_CHANNEL_BINDING) != 0;
    const bool materials = (channels & (MMS_CHANNEL_MATERIALS | MMS_CHANNEL_TEXTURES)) != 0;
    if (!vertices && !materials) return MMS_OK;
    Geometry result;
    if (channels & MMS_CHANNEL_TEXTURES) result.textureRenderer = renderer;
    const MmsBoneV1* bones = nullptr;
    if (weights && kind == MMS_OBJECT_MODEL) {
        const auto it = record.values.find(MMS_CHANNEL_BONES);
        if (it != record.values.end() && it->second.stride == sizeof(MmsBoneV1) &&
            it->second.count == mdl::Mdl(static_cast<const unsigned char*>(token))->boneCount)
            bones = static_cast<const MmsBoneV1*>(it->second.data);
    }
    const auto status = kind == MMS_OBJECT_MODEL ? Model(ids, data, result, token, vertices, weights, materials, bones) :
        Accessory(ids, data, result, token, vertices, weights, materials);
    if (status != MMS_OK) return status;
    if (vertices) {
        Digest vertex; vertex.Add(result.vertices); digests[MMS_CHANNEL_MESH] = vertex.Finish();
        Digest topology;
        const uint64_t count = result.vertices.size();
        topology.Add(&count, sizeof(count)); topology.Add(result.triangles); digests[bindTopologyDigest] = topology.Finish();
    }
    if (weights) { Digest digest; digest.Add(result.weights); digests[MMS_CHANNEL_BINDING] = digest.Finish(); }
    if (materials) {
        Digest digest;
        const uint64_t count = result.materials.size(); digest.Add(&count, sizeof(count));
        for (const auto& material : result.materials) {
            digest.Add(&material.id, sizeof(material.id)); digest.Add(&material.name.bytes, sizeof(material.name.bytes));
            digest.Add(material.name.data, size_t(material.name.bytes));
            digest.Add(material.diffuse, sizeof(material) - offsetof(MmsMaterialV1, diffuse));
        }
        for (const auto& texture : result.textures) {
            digest.Add(&texture.id, sizeof(texture.id)); digest.Add(&texture.path.bytes, sizeof(texture.path.bytes));
            digest.Add(texture.path.data, size_t(texture.path.bytes));
        }
        digests[MMS_CHANNEL_MATERIALS] = digest.Finish();
    }
    if (channels & MMS_CHANNEL_TEXTURES) {
        Digest digest;
        for (const auto& texture : result.textures) {
            digest.Add(&texture.id, sizeof(texture.id));
            digest.Add(&texture.path.bytes, sizeof(texture.path.bytes));
            digest.Add(texture.path.data, size_t(texture.path.bytes));
            digest.Add(&texture.width, sizeof(texture.width));
            digest.Add(&texture.height, sizeof(texture.height));
            digest.Add(&texture.format, sizeof(texture.format));
            digest.Add(&texture.revision, sizeof(texture.revision));
        }
        digests[MMS_CHANNEL_TEXTURES] = digest.Finish();
    }
    MmsMeshV1 mesh{}; mesh.h = Header<MmsMeshV1>();
    if (!result.vertices.empty()) {
        Copy(mesh.boundsMin, result.vertices.front().position); Copy(mesh.boundsMax, mesh.boundsMin);
        for (const auto& vertex : result.vertices) for (unsigned axis = 0; axis < 3; ++axis) {
            if (!std::isfinite(vertex.position[axis])) return MMS_E_FAILED;
            mesh.boundsMin[axis] = std::min(mesh.boundsMin[axis], vertex.position[axis]);
            mesh.boundsMax[axis] = std::max(mesh.boundsMax[axis], vertex.position[axis]);
        }
    }
    if (vertices) { mesh.vertices = data.Keep(std::move(result.vertices)); mesh.triangles = data.Keep(std::move(result.triangles)); }
    if (channels & MMS_CHANNEL_MESH) record.values.emplace(MMS_CHANNEL_MESH, data.Keep(std::vector<MmsMeshV1>{mesh}));
    if (weights) {
        MmsBindingV1 binding{}; binding.h = Header<MmsBindingV1>(); binding.bindVertices = binding.morphVertices = mesh.vertices;
        binding.weights = data.Keep(std::move(result.weights));
        std::vector<uint32_t> mapping(size_t(mesh.vertices.count)); std::iota(mapping.begin(), mapping.end(), 0u);
        binding.vertexBindings = data.Keep(std::move(mapping));
        record.values.emplace(MMS_CHANNEL_BINDING, data.Keep(std::vector<MmsBindingV1>{binding}));
    }
    if (channels & MMS_CHANNEL_MATERIALS) record.values.emplace(MMS_CHANNEL_MATERIALS, data.Keep(std::move(result.materials)));
    if (channels & MMS_CHANNEL_TEXTURES) record.values.emplace(MMS_CHANNEL_TEXTURES, data.Keep(std::move(result.textures)));
    return MMS_OK;
}
}
