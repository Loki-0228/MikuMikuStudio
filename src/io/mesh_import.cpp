#include "mikumikustudio/mesh_import.hpp"
#include "mikumikustudio/d3dx_dyn.hpp"
#include "mikumikustudio/d3dx_mesh.hpp"
#include "mikumikustudio/frame_limits.hpp"
#include "mikumikustudio/text_encoding.hpp"
#include "../plugins/scene_resource_budget.hpp"

#include "mms_alembic_capi.h"
#include "ufbx.h"
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <cwchar>
#include <fstream>
#include <memory>
#include <numeric>
#include <set>
#include <stdexcept>
#include <type_traits>

#include "mikumikustudio/d3d9_resource_pool.hpp"

namespace mikumikustudio::mesh_import {
namespace {

struct Vec3 {
    float x = 0, y = 0, z = 0;
    Vec3 operator-(const Vec3& o) const noexcept { return {x - o.x, y - o.y, z - o.z}; }
    Vec3 cross(const Vec3& o) const noexcept {
        return {y * o.z - z * o.y, z * o.x - x * o.z, x * o.y - y * o.x};
    }
    float length2() const noexcept { return x * x + y * y + z * z; }
    void normalize() noexcept {
        const float inv = 1.0f / std::sqrt(length2());
        x *= inv; y *= inv; z *= inv;
    }
};
struct Vec2 { float x = 0, y = 0; };

struct Mesh {
    std::vector<Vec3> positions, normals;
    std::vector<Vec2> uvs;
    std::vector<std::int32_t> indices;

    void Add(const Vec3& position, const Vec3& normal, const Vec2& uv) {
        if (positions.size() >= INT32_MAX ||
            !std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z))
            throw std::runtime_error("Invalid imported vertex");
        indices.push_back(static_cast<std::int32_t>(positions.size()));
        positions.push_back(position);
        normals.push_back(normal);
        uvs.push_back(uv);
    }

    void NormalizeNormals() {
        for (std::size_t i = 0; i < positions.size(); i += 3) {
            const auto face = (positions[i + 1] - positions[i]).cross(positions[i + 2] - positions[i]);
            for (std::size_t j = i; j < i + 3; ++j) {
                auto& n = normals[j];
                if (!(n.length2() > 0) || !std::isfinite(n.length2())) n = face;
                if (n.length2() > 0 && std::isfinite(n.length2())) n.normalize();
                else n = Vec3{0, 1, 0};
            }
        }
    }
};

std::string MeshName(int slot, std::size_t material) {
    if (material >= 65536) throw std::runtime_error("Too many imported mesh objects");
    return "accessory_" + std::to_string(slot) + "_material_" + std::to_string(material) +
           "_shader_0_pass_0";
}

void CheckDuration(double seconds) {
    if (!std::isfinite(seconds) || seconds < 0 || seconds * 30 > frame_limits::maximum)
        throw std::runtime_error("Mesh animation exceeds the timeline range");
}

size_t TriangulateUfbxPolygon(uint32_t* outCorners, size_t outCap,
                              const double* polyXyz, size_t count) {
    std::vector<ufbx_vec3> polygon;
    polygon.reserve(count);
    for (size_t i = 0; i < count; ++i)
        polygon.push_back({polyXyz[i * 3 + 0], polyXyz[i * 3 + 1], polyXyz[i * 3 + 2]});
    std::vector<std::uint32_t> polygonIndices(count);
    std::iota(polygonIndices.begin(), polygonIndices.end(), 0u);
    ufbx_mesh outline{};
    outline.num_indices = polygon.size();
    outline.vertex_position.values = {polygon.data(), polygon.size()};
    outline.vertex_position.indices = {polygonIndices.data(), polygonIndices.size()};
    return ufbx_triangulate_face(outCorners, outCap, &outline,
        {0, static_cast<std::uint32_t>(count)});
}

std::runtime_error FbxError(const ufbx_error& error) {
    char message[1024]{};
    ufbx_format_error(message, sizeof message, &error);
    return std::runtime_error(message);
}

Mesh SampleFbx(const ufbx_node& node) {
    Mesh result;
    if (!node.visible || !node.mesh) return result;
    for (auto parent = node.parent; parent; parent = parent->parent)
        if (!parent->visible) return result;
    const auto& mesh = *node.mesh;
    const auto normals = ufbx_matrix_for_normals(&node.geometry_to_world);
    const bool mirrored = mesh.skinned_is_local && ufbx_matrix_determinant(&node.geometry_to_world) < 0;
    std::vector<std::uint32_t> corners(mesh.max_face_triangles * 3);
    for (const auto face : mesh.faces) {
        if (face.num_indices < 3) continue;
        const auto triangles = ufbx_triangulate_face(corners.data(), corners.size(), &mesh, face);
        for (std::uint32_t triangle = 0; triangle < triangles; ++triangle) {
            for (unsigned i : {0u, mirrored ? 2u : 1u, mirrored ? 1u : 2u}) {
                const auto corner = corners[triangle * 3 + i];
                auto p = ufbx_get_vertex_vec3(&mesh.skinned_position, corner);
                auto n = mesh.skinned_normal.exists ? ufbx_get_vertex_vec3(&mesh.skinned_normal, corner) : ufbx_vec3{};
                if (mesh.skinned_is_local) {
                    p = ufbx_transform_position(&node.geometry_to_world, p);
                    n = ufbx_transform_direction(&normals, n);
                }
                const auto uv = mesh.vertex_uv.exists ? ufbx_get_vertex_vec2(&mesh.vertex_uv, corner) : ufbx_vec2{};
                result.Add({float(p.x), float(p.y), float(p.z)}, {float(n.x), float(n.y), float(n.z)},
                           {float(uv.x), float(uv.y)});
            }
        }
    }
    return result;
}

using Scene = std::unique_ptr<ufbx_scene, decltype(&ufbx_free_scene)>;
struct FbxSource final : mesh_bake_cache::LiveSource {
    Scene scene{nullptr, &ufbx_free_scene};
    std::vector<std::size_t> nodes;
    int accessorySlot = 0;
    double begin = 0;
    double duration = 0;
    double previousTime = -1.0;
    std::vector<deformed_mesh_capture::Mesh> previous;

    bool Sample(double seconds, std::vector<deformed_mesh_capture::Mesh>& meshes,
                std::string& message) override;
    void MeasureResources(plugins::resource_budget::Collector& out) const override {
        out.Array(this, 1);
        out.Add(scene.get(), 1, scene->metadata.result_memory_used);
        out.Vector(nodes);
        out.Vector(previous);
        for (const auto& mesh : previous) {
            out.String(mesh.name);
            out.Vector(mesh.sourceVertices);
            out.Vector(mesh.positions);
            out.Vector(mesh.normals);
            out.Vector(mesh.uvs);
            out.Vector(mesh.indices);
        }
    }
};

bool FbxSource::Sample(double seconds, std::vector<deformed_mesh_capture::Mesh>& meshes,
                      std::string& message) {
    try {
        const double time = std::isnan(seconds) ? 0.0 : std::clamp(seconds, 0.0, duration);
        if (time != previousTime) {
            ufbx_evaluate_opts evaluate{};
            evaluate.evaluate_skinning = true;
            ufbx_error error{};
            Scene frame(ufbx_evaluate_scene(scene.get(), scene->anim, begin + time, &evaluate, &error),
                        &ufbx_free_scene);
            if (!frame) throw FbxError(error);
            std::vector<deformed_mesh_capture::Mesh> next;
            next.reserve(nodes.size());
            for (std::size_t i = 0; i < nodes.size(); ++i) {
                auto sample = SampleFbx(*frame->nodes.data[nodes[i]]);
                sample.NormalizeNormals();
                auto& mesh = next.emplace_back();
                mesh.name = MeshName(accessorySlot, i);
                mesh.indices = std::move(sample.indices);
                for (const auto& p : sample.positions) mesh.positions.push_back({p.x, p.y, p.z});
                for (const auto& n : sample.normals) mesh.normals.push_back({n.x, n.y, n.z});
                for (const auto& uv : sample.uvs) mesh.uvs.push_back({uv.x, uv.y});
            }
            previous.swap(next);
            previousTime = time;
        }
        meshes = previous;
        message.clear();
        return true;
    } catch (const std::exception& e) {
        message = e.what();
        return false;
    }
}

std::shared_ptr<FbxSource> ReadFbx(std::ifstream& input) {
    ufbx_load_opts options{};
    options.file_format = UFBX_FILE_FORMAT_FBX;
    options.target_axes = ufbx_axes_right_handed_y_up;
    options.generate_missing_normals = true;
    options.evaluate_skinning = true;
    options.read_buffer_size = 64 * 1024;
    ufbx_stream stream{};
    stream.user = &input;
    stream.read_fn = [](void* user, void* data, size_t size) -> size_t {
        auto& file = *static_cast<std::ifstream*>(user);
        file.read(static_cast<char*>(data), size);
        return file.bad() ? SIZE_MAX : std::size_t(file.gcount());
    };
    ufbx_error error{};
    Scene source(ufbx_load_stream(&stream, &options, &error), &ufbx_free_scene);
    if (!source) throw FbxError(error);
    if (source->cache_deformers.count)
        throw std::runtime_error("FBX references an external vertex cache. Export it as Alembic to import the cached mesh.");
    auto result = std::make_shared<FbxSource>();
    result->begin = source->anim->time_begin;
    result->duration = source->anim->time_end - result->begin;
    if (!std::isfinite(result->begin)) throw std::runtime_error("Invalid FBX animation start time");
    CheckDuration(result->duration);
    for (std::size_t i = 0; i < source->nodes.count; ++i) {
        const auto* mesh = source->nodes.data[i]->mesh;
        if (mesh && mesh->num_triangles) result->nodes.push_back(i);
    }
    if (result->nodes.empty()) throw std::runtime_error("FBX scene contains no polygon meshes");
    if (result->nodes.size() > 65536) throw std::runtime_error("Too many imported FBX mesh objects");
    result->scene = std::move(source);
    return result;
}

std::filesystem::path ResolveObjPath(ufbx_blob name, const std::filesystem::path& directory,
                                     const std::filesystem::path& fallback = {}) {
    if (!name.size) return {};
    const std::string bytes(static_cast<const char*>(name.data), name.size);
    if (bytes.find('\0') != std::string::npos) return {};
    std::filesystem::path missing;
    for (const auto codePage : text_encoding::PathDecodingOrder()) {
        std::wstring decoded;
        if (!text_encoding::Decode(bytes.c_str(), codePage, decoded) || decoded.empty()) continue;
        const std::filesystem::path relative(decoded);
        if (!relative.is_absolute() && relative.has_root_path()) continue;
        const auto candidate = (directory / relative).lexically_normal().make_preferred();
        std::error_code ec;
        if (std::filesystem::is_regular_file(candidate, ec)) return candidate;
        if (!fallback.empty() && !relative.is_absolute()) {
            const auto alternate = (fallback / relative).lexically_normal().make_preferred();
            if (std::filesystem::is_regular_file(alternate, ec)) return alternate;
        }
        if (missing.empty()) missing = candidate;
    }
    return missing;
}

struct ObjFiles {
    std::filesystem::path directory;
    std::filesystem::path materialDirectory;
};

bool OpenObjMaterial(void* user, ufbx_stream* stream, const char*, size_t,
                     const ufbx_open_file_info* info) noexcept {
    if (info->type != UFBX_OPEN_FILE_OBJ_MTL) return false;
    try {
        auto& files = *static_cast<ObjFiles*>(user);
        const auto path = ResolveObjPath(info->original_filename, files.directory);
        if (path.empty()) return false;
        auto directory = path.parent_path();
        const auto utf8 = path.u8string();
        if (!ufbx_open_file_ctx(stream, info->context, utf8.data(), utf8.size(), nullptr, nullptr))
            return false;
        files.materialDirectory = std::move(directory);
        return true;
    } catch (...) {
        return false;
    }
}

D3DCOLORVALUE ObjColor(const ufbx_material_map& map, float fallback) {
    if (!map.has_value) return {fallback, fallback, fallback, 1.f};
    const auto color = map.value_vec3;
    const auto component = [](double value) {
        return std::isfinite(value) ? static_cast<float>(std::clamp(value, 0.0, 1.0)) : 0.f;
    };
    return {component(color.x), component(color.y), component(color.z), 1.f};
}

ObjMaterial ReadObjMaterial(const ufbx_material* source, const ObjFiles& files) {
    ObjMaterial result{};
    auto& material = result.material;
    material.Diffuse = {.8f, .8f, .8f, 1.f};
    if (!source) return result;
    const auto& maps = source->fbx;
    material.Diffuse = ObjColor(maps.diffuse_color, .8f);
    material.Specular = ObjColor(maps.specular_color, 0.f);
    material.Emissive = ObjColor(maps.emission_color, 0.f);
    if (maps.specular_exponent.has_value && std::isfinite(maps.specular_exponent.value_real))
        material.Power = static_cast<float>(std::clamp(maps.specular_exponent.value_real, 0.0, 1000.0));
    const auto& opacity = source->pbr.opacity;
    const double alpha = opacity.has_value ? opacity.value_real : 1.0 - ufbx_find_real(&source->props, "Tr", 0.0);
    if (std::isfinite(alpha)) material.Diffuse.a = static_cast<float>(std::clamp(alpha, 0.0, 1.0));
    if (const auto* texture = maps.diffuse_color.texture) {
        result.diffuseTexture = ResolveObjPath(texture->raw_relative_filename,
            files.materialDirectory.empty() ? files.directory : files.materialDirectory, files.directory);
    }
    return result;
}

struct ObjVertex {
    float position[3];
    float normal[3];
    float uv[2];
};
static_assert(sizeof(ObjVertex) == 8 * sizeof(float));

struct ObjSubset {
    DWORD id, firstFace, faceCount, firstVertex, vertexCount;
};

template<unsigned Lock, unsigned Unlock, class T>
HRESULT UploadObjBuffer(void* mesh, const std::vector<T>& values) {
    void* data = nullptr;
    const auto hr = d3dx::MeshMethod<HRESULT(WINAPI*)(void*, DWORD, void**), Lock>(mesh)(mesh, 0, &data);
    if (FAILED(hr)) return hr;
    std::memcpy(data, values.data(), values.size() * sizeof(T));
    return d3dx::MeshMethod<HRESULT(WINAPI*)(void*), Unlock>(mesh)(mesh);
}
}

bool IsFbx(const wchar_t* path) noexcept {
    const auto length = path ? std::wcslen(path) : 0;
    return length >= 4 && _wcsicmp(path + length - 4, L".fbx") == 0;
}

bool IsObj(const wchar_t* path) noexcept {
    const auto length = path ? std::wcslen(path) : 0;
    return length >= 4 && _wcsicmp(path + length - 4, L".obj") == 0;
}

HRESULT LoadObj(const std::filesystem::path& input, IDirect3DDevice9* device,
                void** mesh, std::vector<ObjMaterial>& materials) {
    ObjFiles files{input.parent_path(), {}};
    ufbx_load_opts options{};
    options.file_format = UFBX_FILE_FORMAT_OBJ;
    options.obj_merge_objects = true;
    options.obj_merge_groups = true;
    options.generate_missing_normals = true;
    options.index_error_handling = UFBX_INDEX_ERROR_HANDLING_NO_INDEX;
    options.load_external_files = true;
    options.ignore_missing_external_files = true;
    options.open_main_file_with_default = true;
    options.open_file_cb.fn = OpenObjMaterial;
    options.open_file_cb.user = &files;
    ufbx_error error{};
    const auto utf8 = input.u8string();
    Scene scene(ufbx_load_file_len(utf8.data(), utf8.size(), &options, &error), &ufbx_free_scene);
    if (!scene) throw FbxError(error);

    std::vector<ObjVertex> vertices;
    std::vector<DWORD> attributes;
    std::vector<ObjSubset> subsets;
    std::vector<ObjMaterial> importedMaterials;
    constexpr size_t maxCorners = UINT32_MAX / sizeof(ObjVertex);
    for (const auto* source : scene->meshes) {
        if (!source->num_triangles) continue;
        if (source->num_triangles > (maxCorners - vertices.size()) / 3) return D3DERR_INVALIDCALL;
        vertices.reserve(vertices.size() + source->num_triangles * 3);
        std::vector<uint32_t> corners(source->max_face_triangles * 3);
        for (size_t index = 0; index < source->material_parts.count; ++index) {
            const auto& part = source->material_parts[index];
            if (!part.num_triangles) continue;
            const auto firstFace = static_cast<DWORD>(attributes.size());
            const auto subset = static_cast<DWORD>(subsets.size());
            for (const auto faceIndex : part.face_indices) {
                const auto face = source->faces[faceIndex];
                if (face.num_indices < 3) continue;
                for (uint32_t i = 0; i < face.num_indices; ++i)
                    if (source->vertex_position.indices[face.index_begin + i] == UFBX_NO_INDEX)
                        return D3DERR_INVALIDCALL;
                const auto triangles = ufbx_triangulate_face(corners.data(), corners.size(), source, face);
                for (uint32_t triangle = 0; triangle < triangles; ++triangle) {
                    // Mirror Z and reverse the winding when converting OBJ to MMS coordinates.
                    const auto firstVertex = vertices.size();
                    for (unsigned i : {0u, 2u, 1u}) {
                        const auto corner = corners[triangle * 3 + i];
                        const auto p = ufbx_get_vertex_vec3(&source->vertex_position, corner);
                        const auto n = source->vertex_normal.exists
                            ? ufbx_get_vertex_vec3(&source->vertex_normal, corner) : ufbx_vec3{};
                        const auto uv = source->vertex_uv.exists
                            ? ufbx_get_vertex_vec2(&source->vertex_uv, corner) : ufbx_vec2{};
                        ObjVertex vertex{{float(p.x), float(p.y), -float(p.z)},
                                         {float(n.x), float(n.y), -float(n.z)},
                                         {float(uv.x), 1.f - float(uv.y)}};
                        if (!std::all_of(std::begin(vertex.position), std::end(vertex.position),
                                         [](float value) { return std::isfinite(value); }))
                            return D3DERR_INVALIDCALL;
                        for (auto& value : vertex.uv)
                            if (!std::isfinite(value)) value = 0.f;
                        vertices.push_back(vertex);
                    }
                    const auto& p0 = vertices[firstVertex].position;
                    const auto& p1 = vertices[firstVertex + 1].position;
                    const auto& p2 = vertices[firstVertex + 2].position;
                    const float e1x = p1[0] - p0[0], e1y = p1[1] - p0[1], e1z = p1[2] - p0[2];
                    const float e2x = p2[0] - p0[0], e2y = p2[1] - p0[1], e2z = p2[2] - p0[2];
                    const float fnx = e1y * e2z - e1z * e2y;
                    const float fny = e1z * e2x - e1x * e2z;
                    const float fnz = e1x * e2y - e1y * e2x;
                    for (size_t i = firstVertex; i < vertices.size(); ++i) {
                        auto& raw = vertices[i].normal;
                        float nx = raw[0], ny = raw[1], nz = raw[2];
                        float len2 = nx * nx + ny * ny + nz * nz;
                        if (!(len2 > 0.0f) || !std::isfinite(len2)) {
                            nx = fnx; ny = fny; nz = fnz;
                            len2 = nx * nx + ny * ny + nz * nz;
                        }
                        if (len2 > 0.0f && std::isfinite(len2)) {
                            const float inv = 1.0f / std::sqrt(len2);
                            raw[0] = nx * inv;
                            raw[1] = ny * inv;
                            raw[2] = nz * inv;
                        } else {
                            raw[0] = 0.0f;
                            raw[1] = 1.0f;
                            raw[2] = 0.0f;
                        }
                    }
                    attributes.push_back(subset);
                }
            }
            const auto faces = static_cast<DWORD>(attributes.size()) - firstFace;
            if (!faces) continue;
            subsets.push_back({subset, firstFace, faces, 0, 0});
            importedMaterials.push_back(ReadObjMaterial(
                index < source->materials.count ? source->materials[index] : nullptr, files));
        }
    }
    if (vertices.empty()) return D3DERR_INVALIDCALL;

    std::vector<uint32_t> indices(vertices.size());
    const ufbx_vertex_stream stream{vertices.data(), vertices.size(), sizeof(ObjVertex)};
    const auto vertexCount = ufbx_generate_indices(&stream, 1, indices.data(), indices.size(), nullptr, &error);
    if (!vertexCount) throw FbxError(error);
    vertices.resize(vertexCount);
    for (auto& subset : subsets) {
        const auto begin = indices.begin() + size_t(subset.firstFace) * 3;
        const auto range = std::minmax_element(begin, begin + size_t(subset.faceCount) * 3);
        subset.firstVertex = *range.first;
        subset.vertexCount = *range.second - subset.firstVertex + 1;
    }

    auto& api = d3dx::Get();
    if (!api.Load()) return E_FAIL;
    using Create = HRESULT(WINAPI*)(DWORD, DWORD, DWORD, DWORD, IDirect3DDevice9*, void**);
    const auto create = reinterpret_cast<Create>(GetProcAddress(api.module, "D3DXCreateMeshFVF"));
    if (!create) return E_FAIL;
    void* rawMesh = nullptr;
    constexpr DWORD managed32BitMesh = 0x221;
    constexpr DWORD fvf = D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_TEX1;
    auto hr = create(static_cast<DWORD>(attributes.size()), static_cast<DWORD>(vertexCount),
                     SceneMeshOptions(device, managed32BitMesh), fvf, device, &rawMesh);
    Microsoft::WRL::ComPtr<IUnknown> owner;
    owner.Attach(static_cast<IUnknown*>(rawMesh));
    if (FAILED(hr)) return hr;
    if (!rawMesh) return E_FAIL;
    hr = UploadObjBuffer<15, 16>(rawMesh, vertices);
    if (FAILED(hr)) return hr;
    hr = UploadObjBuffer<17, 18>(rawMesh, indices);
    if (FAILED(hr)) return hr;
    hr = UploadObjBuffer<24, 25>(rawMesh, attributes);
    if (FAILED(hr)) return hr;
    using SetTable = HRESULT(WINAPI*)(void*, const ObjSubset*, DWORD);
    hr = d3dx::MeshMethod<SetTable, 28>(rawMesh)(rawMesh, subsets.data(), static_cast<DWORD>(subsets.size()));
    if (FAILED(hr)) return hr;
    materials = std::move(importedMaterials);
    *mesh = owner.Detach();
    return S_OK;
}

bool OpenFbx(const std::filesystem::path& input, int accessorySlot, int& lastFrame,
             mesh_bake_cache::LiveSampler& sampler, std::string& error) {
    try {
        std::ifstream file(input, std::ios::binary);
        if (!file) throw std::runtime_error("Cannot open the original FBX file");
        auto source = ReadFbx(file);
        lastFrame = static_cast<int>(std::ceil(source->duration * 30 - 1e-9));
        source->accessorySlot = accessorySlot;
        sampler = std::move(source);
        error.clear();
        return true;
    } catch (const std::exception& e) {
        error = e.what();
        return false;
    }
}

bool IsSupported(const wchar_t* path) noexcept {
    if (!path) return false;
    const auto length = std::wcslen(path);
    if (length < 4) return false;
    const auto* extension = path + length - 4;
    return _wcsicmp(extension, L".abc") == 0 || _wcsicmp(extension, L".fbx") == 0;
}

bool Convert(const std::filesystem::path& input, const std::filesystem::path& output,
             int accessorySlot, int& lastFrame, std::string& error, std::uint32_t* materialCount) {
    if (_wcsicmp(input.extension().c_str(), L".abc") != 0) {
        error = "Expected an Alembic mesh";
        return false;
    }
    const auto* api = alembic_io::Load(&error);
    if (!api) return false;
    int endFrame = 0;
    std::uint32_t count = 0;
    char errBuf[512]{};
    if (!api->importConvertAbc(input.c_str(), output.c_str(), accessorySlot,
                               frame_limits::maximum, TriangulateUfbxPolygon,
                               &endFrame, &count, errBuf, sizeof(errBuf))) {
        error = errBuf[0] ? errBuf : "Alembic import failed";
        return false;
    }
    lastFrame = endFrame;
    if (materialCount) *materialCount = count;
    error.clear();
    return true;
}
}
