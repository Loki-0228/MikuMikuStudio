#define NOMINMAX
#define MMS_ALEMBIC_IO_EXPORTS
#include "mms_alembic_capi.h"

#include <Alembic/AbcCoreOgawa/All.h>
#include <Alembic/AbcGeom/All.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <io.h>
#include <limits>
#include <memory>
#include <new>
#include <set>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace {
namespace Abc = Alembic::Abc;
namespace Geom = Alembic::AbcGeom;

void CopyErr(char* err, size_t errCap, const char* msg) {
    if (!err || !errCap) return;
    if (!msg) msg = "Unknown Alembic error";
    const size_t n = std::strlen(msg);
    const size_t copy = n < errCap - 1 ? n : errCap - 1;
    std::memcpy(err, msg, copy);
    err[copy] = '\0';
}

struct WriterMesh {
    Geom::OPolyMesh shape;
    Geom::OVisibilityProperty visibility;
    Abc::OUInt32ArrayProperty sourceMap;
    bool hasVisibility = false;
    bool hasSourceMap = false;
};

}  // namespace

struct MmsAbcWriter {
    std::ofstream stream;
    Abc::OArchive archive;
    uint32_t sampling = 0;
    std::vector<WriterMesh> meshes;
};

struct MmsAbcReader {
    struct CachedChild {
        std::string name;
        std::string materialName;
        bool hasMaterialName = false;
        bool includesLegacyGeometry = false;
        bool vertexPatch = false;
        std::vector<double> times;
    };
    using FilePtr = std::unique_ptr<std::FILE, decltype(&std::fclose)>;
    struct StreamHolder {
        explicit StreamHolder(FilePtr f) : file(std::move(f)), buffer(file.get()), stream(&buffer) {}
        FilePtr file;
        std::filebuf buffer;
        std::istream stream;
    };
    explicit MmsAbcReader(FilePtr f)
        : input(std::move(f)),
          archive(Alembic::AbcCoreOgawa::ReadArchive(std::vector<std::istream*>{&this->input.stream}),
                  "mesh_bake_cache") {}
    StreamHolder input;
    Abc::IArchive archive;
    std::vector<CachedChild> children;
};

namespace {

MmsAbcWriter* WriterOpenImpl(const MmsAbcWriterConfig* cfg, char* err, size_t errCap) {
    if (!cfg || !cfg->path) {
        CopyErr(err, errCap, "Invalid writer config");
        return nullptr;
    }
    try {
        auto w = std::make_unique<MmsAbcWriter>();
        w->stream.open(cfg->path, std::ios::binary | std::ios::trunc);
        if (!w->stream) {
            CopyErr(err, errCap, "Cannot open Alembic output file");
            return nullptr;
        }
        Alembic::AbcCoreAbstract::MetaData metadata;
        if (cfg->application && cfg->application[0]) metadata.set("application", cfg->application);
        w->archive = Abc::OArchive(Alembic::AbcCoreOgawa::WriteArchive()(&w->stream, metadata));
        w->sampling = w->archive.addTimeSampling(Abc::TimeSampling(cfg->timeStep, cfg->startTime));
        auto root = w->archive.getTop();
        if (cfg->coordinateSystem && cfg->coordinateSystem[0])
            Abc::OStringProperty(root.getProperties(), "coordinateSystem").set(cfg->coordinateSystem);
        if (cfg->sourceFrameRate > 0)
            Abc::OInt32Property(root.getProperties(), "sourceFrameRate").set(cfg->sourceFrameRate);
        if (cfg->sampleFrameRate > 0)
            Abc::OInt32Property(root.getProperties(), "sampleFrameRate").set(cfg->sampleFrameRate);
        if (cfg->hasBakeRange) {
            Abc::OInt32Property(root.getProperties(), "mdsBakeFirstFrame").set(cfg->bakeFirstFrame);
            Abc::OInt32Property(root.getProperties(), "mdsBakeLastFrame").set(cfg->bakeLastFrame);
        }
        if (cfg->importedLocal)
            Abc::OBoolProperty(root.getProperties(), "mdsImportedLocal").set(true);
        return w.release();
    } catch (const std::exception& e) {
        CopyErr(err, errCap, e.what());
        return nullptr;
    }
}

uint32_t WriterAddMeshImpl(MmsAbcWriter* w, const MmsAbcWriterMeshDesc* desc, char* err, size_t errCap) {
    if (!w || !desc || !desc->name) {
        CopyErr(err, errCap, "Invalid writer mesh descriptor");
        return UINT32_MAX;
    }
    try {
        WriterMesh item;
        item.shape = Geom::OPolyMesh(w->archive.getTop(), desc->name, w->sampling);
        auto props = item.shape.getSchema().getUserProperties();
        if (desc->hasVisibility) {
            item.visibility = Geom::CreateVisibilityProperty(item.shape, w->sampling);
            item.hasVisibility = true;
        }
        if (desc->hasObjectMeta) {
            Abc::OUInt64Property(props, "mmsObjectIdLow").set(desc->objectIdLo);
            Abc::OUInt64Property(props, "mmsObjectIdHigh").set(desc->objectIdHi);
            Abc::OUInt64Property(props, "mmsObjectGeneration").set(desc->objectGeneration);
        }
        if (desc->vertexPatch) {
            Abc::OBoolProperty(props, "mdsVertexPatch").set(true);
        }
        if (desc->hasSourceMap) {
            item.sourceMap = Abc::OUInt32ArrayProperty(props, "mdsSourceVertices", w->sampling);
            item.hasSourceMap = true;
        }
        const uint32_t id = static_cast<uint32_t>(w->meshes.size());
        w->meshes.push_back(std::move(item));
        return id;
    } catch (const std::exception& e) {
        CopyErr(err, errCap, e.what());
        return UINT32_MAX;
    }
}

int WriterAddFaceSetImpl(MmsAbcWriter* w, uint32_t meshId, const char* name,
                         const int32_t* faces, size_t faceCount, char* err, size_t errCap) {
    if (!w || meshId >= w->meshes.size() || !name || !faces || !faceCount) {
        CopyErr(err, errCap, "Invalid face set arguments");
        return 0;
    }
    try {
        auto& set = w->meshes[meshId].shape.getSchema().createFaceSet(name);
        set.getSchema().set(Geom::OFaceSetSchema::Sample(Abc::Int32ArraySample(faces, faceCount)));
        return 1;
    } catch (const std::exception& e) {
        CopyErr(err, errCap, e.what());
        return 0;
    }
}

int WriterSetMeshBoolImpl(MmsAbcWriter* w, uint32_t meshId, const char* propName,
                          int value, char* err, size_t errCap) {
    if (!w || meshId >= w->meshes.size() || !propName) {
        CopyErr(err, errCap, "Invalid mesh bool property arguments");
        return 0;
    }
    try {
        Abc::OBoolProperty(w->meshes[meshId].shape.getSchema().getUserProperties(), propName).set(value != 0);
        return 1;
    } catch (const std::exception& e) {
        CopyErr(err, errCap, e.what());
        return 0;
    }
}

int WriterWriteSampleImpl(MmsAbcWriter* w, uint32_t meshId,
                          const float* pos3, size_t vtxCount,
                          const float* norm3, size_t normCount,
                          const float* uv2, size_t uvCount,
                          const int32_t* indices, size_t idxCount,
                          int32_t hasVisibility, int32_t visible,
                          const uint32_t* sourceVerts, size_t sourceCount,
                          char* err, size_t errCap) {
    if (!w || meshId >= w->meshes.size()) {
        CopyErr(err, errCap, "Invalid mesh id");
        return 0;
    }
    try {
        auto& item = w->meshes[meshId];
        std::vector<Abc::V3f> positions, normals;
        std::vector<Abc::V2f> uvs;
        std::vector<int32_t> counts;
        if (vtxCount && pos3) {
            positions.resize(vtxCount);
            for (size_t i = 0; i < vtxCount; ++i)
                positions[i] = Abc::V3f(pos3[i * 3 + 0], pos3[i * 3 + 1], pos3[i * 3 + 2]);
            if (uv2 && uvCount) {
                uvs.resize(uvCount);
                for (size_t i = 0; i < uvCount; ++i)
                    uvs[i] = Abc::V2f(uv2[i * 2 + 0], uv2[i * 2 + 1]);
            }
            counts.assign(idxCount / 3, 3);
            normals.assign(vtxCount, Abc::V3f(0));
            if (norm3 && normCount == vtxCount) {
                for (size_t i = 0; i < vtxCount; ++i)
                    normals[i] = Abc::V3f(norm3[i * 3 + 0], norm3[i * 3 + 1], norm3[i * 3 + 2]);
            } else if (indices && idxCount) {
                for (size_t i = 0; i + 2 < idxCount; i += 3) {
                    const auto a = indices[i], b = indices[i + 1], c = indices[i + 2];
                    const auto n = (positions[b] - positions[a]).cross(positions[c] - positions[a]);
                    normals[a] += n;
                    normals[b] += n;
                    normals[c] += n;
                }
                for (auto& n : normals)
                    if (n.length2() > 0) n.normalize();
            }
        }
        const Abc::V3f empty3(0);
        const Abc::V2f empty2(0);
        const int32_t emptyIndex = 0;
        Geom::OPolyMeshSchema::Sample sample{
            Abc::P3fArraySample(positions.empty() ? &empty3 : positions.data(), positions.size()),
            Abc::Int32ArraySample((!indices || !idxCount) ? &emptyIndex : indices, idxCount),
            Abc::Int32ArraySample(counts.empty() ? &emptyIndex : counts.data(), counts.size())};
        sample.setUVs(Geom::OV2fGeomParam::Sample(
            Abc::V2fArraySample(uvs.empty() ? &empty2 : uvs.data(), uvs.size()), Geom::kVertexScope));
        sample.setNormals(Geom::ON3fGeomParam::Sample(
            Abc::N3fArraySample(normals.empty() ? &empty3 : normals.data(), normals.size()), Geom::kVertexScope));
        item.shape.getSchema().set(sample);
        if (item.hasVisibility && hasVisibility) {
            item.visibility.set(visible ? Geom::kVisibilityVisible : Geom::kVisibilityHidden);
        }
        if (item.hasSourceMap) {
            const uint32_t empty = UINT32_MAX;
            item.sourceMap.set(Abc::UInt32ArraySample(
                (sourceVerts && sourceCount) ? sourceVerts : &empty, sourceCount));
        }
        return 1;
    } catch (const std::exception& e) {
        CopyErr(err, errCap, e.what());
        return 0;
    }
}

uint64_t WriterTellImpl(MmsAbcWriter* w) {
    if (!w) return 0;
    const auto pos = w->stream.tellp();
    return pos > 0 ? static_cast<uint64_t>(pos) : 0u;
}

int WriterCloseImpl(MmsAbcWriter* w, char* err, size_t errCap) {
    if (!w) return 1;
    int ok = 1;
    try {
        w->meshes.clear();
        w->archive = Abc::OArchive();
        w->stream.flush();
        w->stream.close();
        if (!w->stream) {
            CopyErr(err, errCap, "Failed to flush Alembic output stream");
            ok = 0;
        }
    } catch (const std::exception& e) {
        CopyErr(err, errCap, e.what());
        ok = 0;
    }
    delete w;
    return ok;
}

MmsAbcReader* ReaderOpenHandleImpl(HANDLE dupHandle, MmsAbcArchiveInfo* outInfo, char* err, size_t errCap) {
    if (dupHandle == INVALID_HANDLE_VALUE || !dupHandle) {
        CopyErr(err, errCap, "Invalid archive file handle");
        return nullptr;
    }
    const int fd = _open_osfhandle(reinterpret_cast<intptr_t>(dupHandle), _O_RDONLY | _O_BINARY);
    if (fd < 0) {
        CloseHandle(dupHandle);
        CopyErr(err, errCap, "Cannot wrap archive handle");
        return nullptr;
    }
    std::FILE* raw = _fdopen(fd, "rb");
    if (!raw) {
        _close(fd);
        CopyErr(err, errCap, "Cannot open archive stream");
        return nullptr;
    }
    MmsAbcReader::FilePtr file(raw, &std::fclose);
    try {
        auto r = std::make_unique<MmsAbcReader>(std::move(file));
        if (outInfo) {
            *outInfo = {};
            const auto properties = r->archive.getTop().getProperties();
            if (properties.getPropertyHeader("mdsImportedLocal"))
                outInfo->importedLocal = Abc::IBoolProperty(properties, "mdsImportedLocal").getValue() ? 1 : 0;
            if (properties.getPropertyHeader("mdsBakeFirstFrame") ||
                properties.getPropertyHeader("mdsBakeLastFrame")) {
                outInfo->rangeLimited = 1;
                outInfo->bakeFirstFrame = Abc::IInt32Property(properties, "mdsBakeFirstFrame").getValue();
                outInfo->bakeLastFrame = Abc::IInt32Property(properties, "mdsBakeLastFrame").getValue();
            }
        }
        const auto root = r->archive.getTop();
        const size_t n = root.getNumChildren();
        r->children.reserve(n);
        for (size_t i = 0; i < n; ++i) {
            MmsAbcReader::CachedChild c;
            c.name = root.getChildHeader(i).getName();
            if (Geom::IPolyMesh::matches(root.getChildHeader(i))) {
                Geom::IPolyMesh mesh(root, c.name);
                auto& schema = mesh.getSchema();
                const auto sampleCount = schema.getNumSamples();
                const auto properties = schema.getUserProperties();
                if (properties.valid()) {
                    const auto* hdr = properties.getPropertyHeader("mdsMaterialName");
                    if (hdr && Abc::IStringProperty::matches(*hdr)) {
                        c.materialName = Abc::IStringProperty(properties, "mdsMaterialName").getValue();
                        c.hasMaterialName = true;
                    }
                    if (properties.getPropertyHeader("mdsLegacyGeometry"))
                        c.includesLegacyGeometry = Abc::IBoolProperty(properties, "mdsLegacyGeometry").getValue();
                    if (properties.getPropertyHeader("mdsVertexPatch"))
                        c.vertexPatch = Abc::IBoolProperty(properties, "mdsVertexPatch").getValue();
                }
                c.times.reserve(static_cast<size_t>(sampleCount));
                const auto sampling = schema.getTimeSampling();
                for (size_t s = 0; s < static_cast<size_t>(sampleCount); ++s)
                    c.times.push_back(sampling->getSampleTime(s));
            }
            r->children.push_back(std::move(c));
        }
        return r.release();
    } catch (const std::exception& e) {
        CopyErr(err, errCap, e.what());
        return nullptr;
    }
}

size_t ReaderChildCountImpl(const MmsAbcReader* r) {
    return r ? r->children.size() : 0;
}

int ReaderGetChildImpl(const MmsAbcReader* r, size_t index, MmsAbcChildInfo* outInfo, char* err, size_t errCap) {
    if (!r || !outInfo || index >= r->children.size()) {
        CopyErr(err, errCap, "Invalid archive child index");
        return 0;
    }
    const auto& c = r->children[index];
    outInfo->name = c.name.c_str();
    outInfo->materialName = c.hasMaterialName ? c.materialName.c_str() : nullptr;
    outInfo->hasMaterialName = c.hasMaterialName ? 1 : 0;
    outInfo->includesLegacyGeometry = c.includesLegacyGeometry ? 1 : 0;
    outInfo->vertexPatch = c.vertexPatch ? 1 : 0;
    outInfo->times = c.times.empty() ? nullptr : c.times.data();
    outInfo->sampleCount = c.times.size();
    return 1;
}

int ReaderReadSampleImpl(const MmsAbcReader* r, const char* childName, size_t sampleIndex,
                         uint64_t* budget, int* outBadAlloc,
                         MmsAbcReadSampleCb cb, void* user, char* err, size_t errCap) {
    if (outBadAlloc) *outBadAlloc = 0;
    if (!r || !childName || !cb) {
        CopyErr(err, errCap, "Invalid read sample arguments");
        return 0;
    }
    try {
        const auto root = r->archive.getTop();
        Geom::IPolyMesh mesh(root, childName);
        auto& schema = mesh.getSchema();
        const auto selector = Abc::ISampleSelector(Abc::index_t(sampleIndex));
        if (budget) {
            const auto charge = [&](const auto& property, uint64_t stride) {
                Alembic::Util::Dimensions size;
                property.getDimensions(size, selector);
                if (size.numPoints() > *budget / stride) throw std::bad_alloc();
                *budget -= size.numPoints() * stride;
            };
            charge(schema.getPositionsProperty(), 128);
            charge(schema.getFaceIndicesProperty(), 32);
        }
        const auto sample = schema.getValue(selector);
        const auto positions = sample.getPositions();
        const size_t vertexCount = positions ? positions->size() : 0;

        const auto properties = schema.getUserProperties();
        Abc::UInt32ArraySamplePtr sourceIds;
        int32_t hasSource = 0;
        if (vertexCount && properties.valid() && properties.getPropertyHeader("mdsSourceVertices")) {
            sourceIds = Abc::IUInt32ArrayProperty(properties, "mdsSourceVertices").getValue(selector);
            hasSource = 1;
        }
        const uint32_t* srcPtr = sourceIds ? sourceIds->get() : nullptr;
        const size_t srcCount = sourceIds ? sourceIds->size() : 0;

        Abc::V2fArraySamplePtr uvs;
        Abc::N3fArraySamplePtr normals;
        Abc::Int32ArraySamplePtr indices;
        Abc::Int32ArraySamplePtr counts;
        if (vertexCount) {
            uvs = schema.getUVsParam().getExpandedValue(selector).getVals();
            if (schema.getNormalsParam().valid()) {
                normals = schema.getNormalsParam().getExpandedValue(selector).getVals();
            }
            indices = sample.getFaceIndices();
            counts = sample.getFaceCounts();
        }
        cb(user,
           positions ? &(*positions)[0].x : nullptr, vertexCount,
           uvs ? &(*uvs)[0][0] : nullptr, uvs ? uvs->size() : 0,
           normals ? &(*normals)[0].x : nullptr, normals ? normals->size() : 0,
           indices ? indices->get() : nullptr, indices ? indices->size() : 0,
           counts ? counts->get() : nullptr, counts ? counts->size() : 0,
           srcPtr, srcCount, hasSource);
        return 1;
    } catch (const std::bad_alloc&) {
        if (outBadAlloc) *outBadAlloc = 1;
        CopyErr(err, errCap, "Mesh cache sample exceeded memory budget");
        return 0;
    } catch (const std::exception& e) {
        CopyErr(err, errCap, e.what());
        return 0;
    }
}

void ReaderCloseImpl(MmsAbcReader* r) {
    delete r;
}

// ---- Alembic mesh import (moved verbatim from mesh_import.cpp) ----

struct ImportMesh {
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

std::string ImportMeshName(int slot, std::size_t material) {
    if (material >= 65536) throw std::runtime_error("Too many imported mesh objects");
    return "accessory_" + std::to_string(slot) + "_material_" + std::to_string(material) +
           "_shader_0_pass_0";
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
    std::vector<Geom::IFaceSet> faceSets;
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
        AbcObject entry{object, parents, visibility, {}, {}};
        if (poly) {
            Geom::IPolyMesh mesh(object, Abc::kWrapExisting);
            AddMeshTimes(mesh, entry.times);
        } else {
            Geom::ISubD mesh(object, Abc::kWrapExisting);
            AddMeshTimes(mesh, entry.times);
        }
        for (auto& parent : parents) AddTimes(parent.getSchema(), entry.times);
        for (auto& property : visibility) AddTimes(property, entry.times);
        for (std::size_t i = 0; i < object.getNumChildren(); ++i) {
            const auto& header = object.getChildHeader(i);
            if (!Geom::IFaceSet::matches(header)) continue;
            if (entry.faceSets.size() >= 65536) throw std::runtime_error("Too many Alembic face sets");
            auto& set = entry.faceSets.emplace_back(object, header.getName());
            if (set.getSchema().getNumSamples() > 1 && !set.getSchema().isConstant())
                AddTimes(set.getSchema(), entry.times);
        }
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
void SampleAbc(MeshType& mesh, const AbcObject& entry, double time,
               MmsAbcTriangulateFn triangulate, std::vector<ImportMesh>& parts) {
    const Abc::ISampleSelector sampleAt(time, Abc::ISampleSelector::kFloorIndex);
    for (auto it = entry.visibility.rbegin(); it != entry.visibility.rend(); ++it) {
        const auto value = it->getValue(sampleAt);
        if (value == Geom::kVisibilityHidden) return;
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
    if (!positions || positions->size() == 0) return;
    if (!indices || !counts) throw std::runtime_error("Alembic mesh has no face topology");

    const auto unassigned = entry.faceSets.size();
    std::vector<std::size_t> materials;
    if (!entry.faceSets.empty()) materials.assign(counts->size(), unassigned);
    for (std::size_t slot = 0; slot < entry.faceSets.size(); ++slot) {
        const auto& faces = entry.faceSets[slot].getSchema();
        if (!faces.getNumSamples()) continue;
        const auto members = faces.getValue(sampleAt).getFaces();
        if (!members) continue;
        for (std::size_t i = 0; i < members->size(); ++i) {
            const auto face = (*members)[i];
            if (face < 0 || static_cast<std::size_t>(face) >= materials.size())
                throw std::runtime_error("Alembic face set refers outside the mesh topology");
            if (materials[face] == unassigned) materials[face] = slot;
        }
    }

    const auto uvParam = schema.getUVsParam();
    const auto uvs = uvParam.valid() ? uvParam.getExpandedValue(sampleAt).getVals() : nullptr;
    Geom::IN3fGeomParam normalParam;
    if constexpr (std::is_same_v<MeshType, Geom::IPolyMesh>) normalParam = schema.getNormalsParam();
    const auto normals = normalParam.valid() ? normalParam.getExpandedValue(sampleAt).getVals() : nullptr;
    std::vector<double> polyXyz;
    std::vector<uint32_t> corners;
    std::size_t cursor = 0;
    for (std::size_t face = 0; face < counts->size(); ++face) {
        const auto count = (*counts)[face];
        if (count < 3 || std::size_t(count) > indices->size() - cursor)
            throw std::runtime_error("Invalid Alembic face");
        auto& result = parts[materials.empty() ? 0 : materials[face]];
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
        } else if (triangulate) {
            polyXyz.clear();
            polyXyz.reserve(std::size_t(count) * 3);
            for (std::int32_t i = 0; i < count; ++i) {
                const auto vertex = (*indices)[cursor + i];
                if (vertex < 0 || std::size_t(vertex) >= positions->size())
                    throw std::runtime_error("Invalid Alembic vertex index");
                const auto& p = (*positions)[vertex];
                polyXyz.push_back(p.x);
                polyXyz.push_back(p.y);
                polyXyz.push_back(p.z);
            }
            corners.resize(std::size_t(count - 2) * 3);
            const auto triangles = triangulate(corners.data(), corners.size(), polyXyz.data(), std::size_t(count));
            for (std::size_t i = 0; i < triangles * 3; i += 3) {
                add(cursor + corners[i]);
                add(cursor + corners[i + (mirrored ? 2 : 1)]);
                add(cursor + corners[i + (mirrored ? 1 : 2)]);
            }
        } else {
            for (std::int32_t i = 1; i + 1 < count; ++i) {
                add(cursor);
                add(cursor + (mirrored ? i + 1 : i));
                add(cursor + (mirrored ? i : i + 1));
            }
        }
        cursor += count;
    }
    if (cursor != indices->size()) throw std::runtime_error("Alembic mesh has excess face indices");
}

template<class MeshType>
bool WriteAbcMesh(const AbcObject& entry, Abc::OArchive& output, std::uint32_t sampling,
                  int accessorySlot, MmsAbcTriangulateFn triangulate, std::uint32_t& materialCount) {
    MeshType mesh(entry.object, Abc::kWrapExisting);
    std::vector<Geom::OPolyMesh> targets;
    const auto addTarget = [&](const std::string& name) {
        auto& target = targets.emplace_back(output.getTop(), ImportMeshName(accessorySlot, materialCount++), sampling);
        Abc::OStringProperty(target.getSchema().getUserProperties(), "mdsMaterialName").set(name);
    };
    for (const auto& set : entry.faceSets) addTarget(set.getName());
    if (targets.empty()) addTarget(entry.object.getName());
    bool hasGeometry = false;
    std::size_t previousSamples = 0;
    for (const double time : entry.times) {
        std::vector<ImportMesh> parts(entry.faceSets.size() + 1);
        SampleAbc(mesh, entry, time, triangulate, parts);
        if (targets.size() < parts.size() && !parts.back().indices.empty()) {
            addTarget(entry.object.getName());
            ImportMesh empty;
            for (std::size_t i = 0; i < previousSamples; ++i) empty.Write(targets.back());
        }
        for (std::size_t i = 0; i < targets.size(); ++i) {
            hasGeometry |= !parts[i].positions.empty();
            parts[i].Write(targets[i]);
        }
        ++previousSamples;
    }
    return hasGeometry;
}

int ImportConvertAbcImpl(const wchar_t* inputPath, const wchar_t* outputPath,
                         int accessorySlot, int maxTimelineFrame,
                         MmsAbcTriangulateFn triangulate,
                         int* outLastFrame, uint32_t* outMaterialCount,
                         char* err, size_t errCap) {
    if (!inputPath || !outputPath) {
        CopyErr(err, errCap, "Invalid import paths");
        return 0;
    }
    try {
        std::ifstream source(inputPath, std::ios::binary);
        if (!source) throw std::runtime_error("Cannot open mesh file");
        std::ofstream destination(outputPath, std::ios::binary | std::ios::trunc);
        if (!destination) throw std::runtime_error("Cannot create mesh import cache");
        int endFrame = 0;
        std::uint32_t count = 0;
        {
            Abc::OArchive output(Alembic::AbcCoreOgawa::WriteArchive()(&destination, Abc::MetaData{}));
            Abc::OBoolProperty(output.getTop().getProperties(), "mdsImportedLocal").set(true);
            std::vector<std::istream*> streams{&source};
            Abc::IArchive src(Alembic::AbcCoreOgawa::ReadArchive(streams), "Imported mesh");
            std::vector<AbcObject> meshes;
            FindAbcMeshes(src.getTop(), {}, {}, meshes, 0);
            if (meshes.empty()) throw std::runtime_error("Alembic archive contains no polygon meshes");
            double start = *meshes.front().times.begin();
            double end = *meshes.front().times.rbegin();
            for (const auto& mesh : meshes) {
                start = std::min(start, *mesh.times.begin());
                end = std::max(end, *mesh.times.rbegin());
            }
            const double seconds = end - start;
            if (!std::isfinite(seconds) || seconds < 0 || seconds * 30 > maxTimelineFrame)
                throw std::runtime_error("Mesh animation exceeds the timeline range");
            bool hasGeometry = false;
            for (const auto& mesh : meshes) {
                std::vector<double> times;
                times.reserve(mesh.times.size());
                for (const double time : mesh.times) times.push_back(time - start);
                const auto sampling = output.addTimeSampling(
                    Abc::TimeSampling(Abc::TimeSamplingType(Abc::TimeSamplingType::kAcyclic), times));
                if (Geom::IPolyMesh::matches(mesh.object.getHeader()))
                    hasGeometry |= WriteAbcMesh<Geom::IPolyMesh>(mesh, output, sampling, accessorySlot, triangulate, count);
                else
                    hasGeometry |= WriteAbcMesh<Geom::ISubD>(mesh, output, sampling, accessorySlot, triangulate, count);
            }
            if (!hasGeometry) throw std::runtime_error("Alembic archive has no visible triangles");
            endFrame = static_cast<int>(std::ceil((end - start) * 30 - 1e-9));
        }
        destination.close();
        if (!destination) throw std::runtime_error("Cannot write mesh import cache");
        if (outLastFrame) *outLastFrame = endFrame;
        if (outMaterialCount) *outMaterialCount = count;
        return 1;
    } catch (const std::exception& e) {
        CopyErr(err, errCap, e.what());
        return 0;
    }
}

const MmsAlembicIoTable kTable = {
    sizeof(MmsAlembicIoTable),
    WriterOpenImpl,
    WriterAddMeshImpl,
    WriterAddFaceSetImpl,
    WriterSetMeshBoolImpl,
    WriterWriteSampleImpl,
    WriterTellImpl,
    WriterCloseImpl,
    ReaderOpenHandleImpl,
    ReaderChildCountImpl,
    ReaderGetChildImpl,
    ReaderReadSampleImpl,
    ReaderCloseImpl,
    ImportConvertAbcImpl,
};

}  // namespace

extern "C" const MmsAlembicIoTable* __cdecl MmsGetAlembicIoTable(void) {
    return &kTable;
}
