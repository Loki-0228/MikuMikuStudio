#include "mikumikustudio/mesh_import.hpp"
#include "mikumikustudio/frame_limits.hpp"

#include <Alembic/AbcCoreOgawa/All.h>
#include <Alembic/AbcGeom/All.h>
#include "ufbx.h"

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <fstream>
#include <memory>
#include <numeric>
#include <set>
#include <stdexcept>
#include <type_traits>

namespace mikumikustudio::mesh_import {
namespace {
namespace Abc = Alembic::Abc;
namespace Geom = Alembic::AbcGeom;

struct Mesh {
    std::vector<Abc::V3f> positions, normals;
    std::vector<Abc::V2f> uvs;
    std::vector<std::int32_t> indices;

    void Add(const Abc::V3f& position, const Abc::V3f& normal, const Abc::V2f& uv) {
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
                else n = Abc::V3f(0, 1, 0);
            }
        }
    }

    void Write(Geom::OPolyMesh& target) {
        NormalizeNormals();
        const std::vector<std::int32_t> counts(indices.size() / 3, 3);
        const Abc::V3f empty3(0);
        const Abc::V2f empty2(0);
        const std::int32_t emptyIndex = 0;
        // Non-null zero-length arrays explicitly clear geometry at this sample.
        Geom::OPolyMeshSchema::Sample sample(
            Abc::P3fArraySample(positions.empty() ? &empty3 : positions.data(), positions.size()),
            Abc::Int32ArraySample(indices.empty() ? &emptyIndex : indices.data(), indices.size()),
            Abc::Int32ArraySample(counts.empty() ? &emptyIndex : counts.data(), counts.size()));
        sample.setUVs({Abc::V2fArraySample(uvs.empty() ? &empty2 : uvs.data(), uvs.size()),
                       Geom::kVertexScope});
        sample.setNormals({Abc::N3fArraySample(normals.empty() ? &empty3 : normals.data(), normals.size()),
                           Geom::kVertexScope});
        target.getSchema().set(sample);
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

template<class Property>
void AddTimes(const Property& property, std::set<double>& times) {
    if (!property.valid()) return;
    const auto sampling = property.getTimeSampling();
    for (std::size_t i = 0; i < property.getNumSamples(); ++i) {
        const double time = sampling->getSampleTime(i);
        if (!std::isfinite(time)) throw std::runtime_error("Invalid Alembic sample time");
        times.insert(time);
    }
}

struct AbcObject {
    Abc::IObject object;
    std::vector<Geom::IXform> parents;
    std::vector<Geom::IVisibilityProperty> visibility;
    std::set<double> times;
};

template<class MeshType>
void AddMeshTimes(MeshType& mesh, std::set<double>& times) {
    auto& schema = mesh.getSchema();
    AddTimes(schema, times);
    AddTimes(schema.getUVsParam(), times);
    if constexpr (std::is_same_v<MeshType, Geom::IPolyMesh>)
        AddTimes(schema.getNormalsParam(), times);
}

void FindAbcMeshes(const Abc::IObject& object, std::vector<Geom::IXform> parents,
                   std::vector<Geom::IVisibilityProperty> visibility,
                   std::vector<AbcObject>& meshes, unsigned depth) {
    if (depth > 256) throw std::runtime_error("Alembic hierarchy is too deep");
    if (Geom::IXform::matches(object.getHeader()))
        parents.emplace_back(object, Abc::kWrapExisting);
    auto current = object;
    auto visible = Geom::GetVisibilityProperty(current);
    if (visible.valid()) visibility.push_back(visible);
    const bool poly = Geom::IPolyMesh::matches(object.getHeader());
    if (poly || Geom::ISubD::matches(object.getHeader())) {
        AbcObject entry{object, parents, visibility, {}};
        if (poly) {
            Geom::IPolyMesh mesh(object, Abc::kWrapExisting);
            AddMeshTimes(mesh, entry.times);
        } else {
            Geom::ISubD mesh(object, Abc::kWrapExisting);
            AddMeshTimes(mesh, entry.times);
        }
        for (auto& parent : parents) AddTimes(parent.getSchema(), entry.times);
        for (auto& property : visibility) AddTimes(property, entry.times);
        if (!entry.times.empty()) meshes.push_back(std::move(entry));
    }
    for (std::size_t i = 0; i < object.getNumChildren(); ++i)
        FindAbcMeshes(object.getChild(i), parents, visibility, meshes, depth + 1);
}

std::size_t AbcAttributeIndex(Geom::GeometryScope scope, std::size_t face,
                              std::size_t corner, std::size_t vertex) {
    switch (scope) {
    case Geom::kConstantScope: return 0;
    case Geom::kUniformScope: return face;
    case Geom::kFacevaryingScope: return corner;
    default: return vertex;
    }
}

template<class MeshType>
Mesh SampleAbc(MeshType& mesh, const AbcObject& entry, double time) {
    const Abc::ISampleSelector sampleAt(time, Abc::ISampleSelector::kFloorIndex);
    for (auto it = entry.visibility.rbegin(); it != entry.visibility.rend(); ++it) {
        const auto value = it->getValue(sampleAt);
        if (value == Geom::kVisibilityHidden) return {};
        if (value == Geom::kVisibilityVisible) break;
    }
    Abc::M44d transform;
    for (auto parent : entry.parents) {
        const auto sample = parent.getSchema().getValue(sampleAt);
        transform = sample.getInheritsXforms() ? sample.getMatrix() * transform : sample.getMatrix();
    }
    const auto normalTransform = transform.inverse().transposed();
    const bool mirrored = transform.determinant() < 0;
    auto& schema = mesh.getSchema();
    const auto sample = schema.getValue(sampleAt);
    const auto positions = sample.getPositions();
    const auto indices = sample.getFaceIndices();
    const auto counts = sample.getFaceCounts();
    if (!positions || positions->size() == 0) return {};
    if (!indices || !counts) throw std::runtime_error("Alembic mesh has no face topology");

    const auto uvParam = schema.getUVsParam();
    const auto uvs = uvParam.valid() ? uvParam.getExpandedValue(sampleAt).getVals() : nullptr;
    Geom::IN3fGeomParam normalParam;
    if constexpr (std::is_same_v<MeshType, Geom::IPolyMesh>) normalParam = schema.getNormalsParam();
    const auto normals = normalParam.valid() ? normalParam.getExpandedValue(sampleAt).getVals() : nullptr;
    Mesh result;
    std::vector<ufbx_vec3> polygon;
    std::vector<std::uint32_t> polygonIndices, corners;
    std::size_t cursor = 0;
    for (std::size_t face = 0; face < counts->size(); ++face) {
        const auto count = (*counts)[face];
        if (count < 3 || std::size_t(count) > indices->size() - cursor)
            throw std::runtime_error("Invalid Alembic face");
        const auto add = [&](std::size_t corner) {
            const auto vertex = (*indices)[corner];
            if (vertex < 0 || std::size_t(vertex) >= positions->size())
                throw std::runtime_error("Invalid Alembic vertex index");
            const auto& p = (*positions)[vertex];
            Abc::V3d position, normal(0);
            transform.multVecMatrix(Abc::V3d(p.x, p.y, p.z), position);
            Abc::V2f uv(0);
            if (uvs) {
                const auto i = AbcAttributeIndex(uvParam.getScope(), face, corner, vertex);
                if (i < uvs->size()) uv = (*uvs)[i];
            }
            if (normals) {
                const auto i = AbcAttributeIndex(normalParam.getScope(), face, corner, vertex);
                if (i < normals->size()) {
                    const auto& n = (*normals)[i];
                    normalTransform.multDirMatrix(Abc::V3d(n.x, n.y, n.z), normal);
                }
            }
            result.Add(Abc::V3f(position), Abc::V3f(normal), uv);
        };
        if (count == 3) {
            add(cursor);
            add(cursor + (mirrored ? 2 : 1));
            add(cursor + (mirrored ? 1 : 2));
        } else {
            polygon.clear();
            for (std::int32_t i = 0; i < count; ++i) {
                const auto vertex = (*indices)[cursor + i];
                if (vertex < 0 || std::size_t(vertex) >= positions->size())
                    throw std::runtime_error("Invalid Alembic vertex index");
                const auto& p = (*positions)[vertex];
                polygon.push_back({p.x, p.y, p.z});
            }
            polygonIndices.resize(count);
            std::iota(polygonIndices.begin(), polygonIndices.end(), 0u);
            corners.resize(std::size_t(count - 2) * 3);
            ufbx_mesh outline{};
            outline.num_indices = polygon.size();
            outline.vertex_position.values = {polygon.data(), polygon.size()};
            outline.vertex_position.indices = {polygonIndices.data(), polygonIndices.size()};
            const auto triangles = ufbx_triangulate_face(corners.data(), corners.size(), &outline,
                {0, static_cast<std::uint32_t>(count)});
            for (std::size_t i = 0; i < std::size_t(triangles) * 3; i += 3) {
                add(cursor + corners[i]);
                add(cursor + corners[i + (mirrored ? 2 : 1)]);
                add(cursor + corners[i + (mirrored ? 1 : 2)]);
            }
        }
        cursor += count;
    }
    if (cursor != indices->size()) throw std::runtime_error("Alembic mesh has excess face indices");
    return result;
}

template<class MeshType>
bool WriteAbcMesh(const AbcObject& entry, Geom::OPolyMesh& output) {
    MeshType mesh(entry.object, Abc::kWrapExisting);
    bool hasGeometry = false;
    for (const double time : entry.times) {
        auto sample = SampleAbc(mesh, entry, time);
        hasGeometry |= !sample.positions.empty();
        sample.Write(output);
    }
    return hasGeometry;
}

int ImportAbc(std::ifstream& input, Abc::OArchive& output, int slot) {
    std::vector<std::istream*> streams{&input};
    Abc::IArchive source(Alembic::AbcCoreOgawa::ReadArchive(streams), "Imported mesh");
    std::vector<AbcObject> meshes;
    FindAbcMeshes(source.getTop(), {}, {}, meshes, 0);
    if (meshes.empty()) throw std::runtime_error("Alembic archive contains no polygon meshes");
    double start = *meshes.front().times.begin();
    double end = *meshes.front().times.rbegin();
    for (const auto& mesh : meshes) {
        start = std::min(start, *mesh.times.begin());
        end = std::max(end, *mesh.times.rbegin());
    }
    CheckDuration(end - start);
    bool hasGeometry = false;
    for (std::size_t i = 0; i < meshes.size(); ++i) {
        const auto& mesh = meshes[i];
        std::vector<double> times;
        times.reserve(mesh.times.size());
        for (const double time : mesh.times) times.push_back(time - start);
        const auto sampling = output.addTimeSampling(
            Abc::TimeSampling(Abc::TimeSamplingType(Abc::TimeSamplingType::kAcyclic), times));
        Geom::OPolyMesh target(output.getTop(), MeshName(slot, i), sampling);
        if (Geom::IPolyMesh::matches(mesh.object.getHeader()))
            hasGeometry |= WriteAbcMesh<Geom::IPolyMesh>(mesh, target);
        else
            hasGeometry |= WriteAbcMesh<Geom::ISubD>(mesh, target);
    }
    if (!hasGeometry) throw std::runtime_error("Alembic archive has no visible triangles");
    return static_cast<int>(std::ceil((end - start) * 30 - 1e-9));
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
struct FbxSource {
    Scene scene{nullptr, &ufbx_free_scene};
    std::vector<std::size_t> nodes;
    double begin = 0;
    double duration = 0;
    double previousTime = -1.0;
    std::vector<deformed_mesh_capture::Mesh> previous;
};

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
}

bool IsFbx(const wchar_t* path) noexcept {
    const auto length = path ? std::wcslen(path) : 0;
    return length >= 4 && _wcsicmp(path + length - 4, L".fbx") == 0;
}

bool OpenFbx(const std::filesystem::path& input, int accessorySlot, int& lastFrame,
             mesh_bake_cache::LiveSampler& sampler, std::string& error) {
    try {
        std::ifstream file(input, std::ios::binary);
        if (!file) throw std::runtime_error("Cannot open the original FBX file");
        auto source = ReadFbx(file);
        lastFrame = static_cast<int>(std::ceil(source->duration * 30 - 1e-9));
        sampler = [source = std::move(source), accessorySlot]
                  (double seconds, std::vector<deformed_mesh_capture::Mesh>& meshes,
                   std::string& message) mutable {
            try {
                const double time = std::isnan(seconds) ? 0.0 : std::clamp(seconds, 0.0, source->duration);
                if (time != source->previousTime) {
                    ufbx_evaluate_opts evaluate{};
                    evaluate.evaluate_skinning = true;
                    ufbx_error error{};
                    Scene frame(ufbx_evaluate_scene(source->scene.get(), source->scene->anim,
                        source->begin + time, &evaluate, &error), &ufbx_free_scene);
                    if (!frame) throw FbxError(error);
                    std::vector<deformed_mesh_capture::Mesh> next;
                    next.reserve(source->nodes.size());
                    for (std::size_t i = 0; i < source->nodes.size(); ++i) {
                        auto sample = SampleFbx(*frame->nodes.data[source->nodes[i]]);
                        sample.NormalizeNormals();
                        auto& mesh = next.emplace_back();
                        mesh.name = MeshName(accessorySlot, i);
                        mesh.indices = std::move(sample.indices);
                        for (const auto& p : sample.positions) mesh.positions.push_back({p.x, p.y, p.z});
                        for (const auto& n : sample.normals) mesh.normals.push_back({n.x, n.y, n.z});
                        for (const auto& uv : sample.uvs) mesh.uvs.push_back({uv.x, uv.y});
                    }
                    source->previous.swap(next);
                    source->previousTime = time;
                }
                meshes = source->previous;
                message.clear();
                return true;
            } catch (const std::exception& e) {
                message = e.what();
                return false;
            }
        };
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
             int accessorySlot, int& lastFrame, std::string& error) {
    try {
        if (_wcsicmp(input.extension().c_str(), L".abc") != 0)
            throw std::runtime_error("Expected an Alembic mesh");
        std::ifstream source(input, std::ios::binary);
        if (!source) throw std::runtime_error("Cannot open mesh file");
        std::ofstream destination(output, std::ios::binary | std::ios::trunc);
        if (!destination) throw std::runtime_error("Cannot create mesh import cache");
        int endFrame;
        {
            Abc::OArchive archive(Alembic::AbcCoreOgawa::WriteArchive()(&destination, Abc::MetaData{}));
            Abc::OBoolProperty(archive.getTop().getProperties(), "mdsImportedLocal").set(true);
            endFrame = ImportAbc(source, archive, accessorySlot);
        }
        destination.close();
        if (!destination) throw std::runtime_error("Cannot write mesh import cache");
        lastFrame = endFrame;
        error.clear();
        return true;
    } catch (const std::exception& e) {
        error = e.what();
        return false;
    }
}
}
