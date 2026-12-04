#include "mikumikustudio/frame_limits.hpp"
#define NOMINMAX
#include "mikumikustudio/alembic_export.hpp"
#include "mesh_bake_bone_selection.hpp"
#include "../media/staged_output_publication.hpp"
#include "../render/mesh_bake_capture.hpp"
#include "../plugins/evaluation_store.hpp"
#include "mikumikustudio/local_data_path.hpp"
#include "mikumikustudio/frame_presentation.hpp"
#include "mikumikustudio/scene_sampling.hpp"
#include "mikumikustudio/mesh_bake_cache.hpp"
#include "mikumikustudio/native_mesh.hpp"
#include "mikumikustudio/physics_bake.hpp"
#include "mikumikustudio/channel_bake.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/runtime_log.hpp"
#include "mikumikustudio/model.hpp"
#include <memory>
#include <algorithm>
#include <atomic>
#include <Alembic/AbcGeom/All.h>
#include <Alembic/AbcCoreOgawa/All.h>
#include <fstream>
#include <map>
#include <numeric>
#include <set>
#include <cmath>
#include <stdexcept>

namespace mikumikustudio::alembic_export {
namespace {
namespace Abc=Alembic::Abc;
namespace Geom=Alembic::AbcGeom;
using Mesh=deformed_mesh_capture::Mesh;
bool exporting=false;
using recording_output_path::FileIdentity;
using staged_output::detail::OutputHandle;

bool SameFile(const FileIdentity& a, const FileIdentity& b) noexcept {
    return a.volume == b.volume && a.index == b.index;
}

struct StagingFile {
    std::filesystem::path path;
    FileIdentity identity{};
    bool owned = false;

    void Create(const std::filesystem::path& target) {
        static std::atomic<unsigned> next{0};
        const auto prefix=target.filename().wstring()+L".partial-"+
            std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64())+L"-";
        for(int attempt=0;attempt<32;++attempt){
            path=target.parent_path()/(prefix+std::to_wstring(next.fetch_add(1,std::memory_order_relaxed)));
            const OutputHandle file{CreateFileW(path.c_str(),GENERIC_WRITE|DELETE|FILE_READ_ATTRIBUTES,
                0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr)};
            if(file.value==INVALID_HANDLE_VALUE){
                const DWORD failure=GetLastError();
                if(failure==ERROR_FILE_EXISTS||failure==ERROR_ALREADY_EXISTS)continue;
                throw std::runtime_error("Cannot create the temporary ABC file (Win32 "+std::to_string(failure)+")");
            }
            const DWORD inspected=recording_output_path::ReadIdentity(file.value,identity);
            if(inspected!=ERROR_SUCCESS){
                FILE_DISPOSITION_INFO remove{TRUE};
                SetFileInformationByHandle(file.value,FileDispositionInfo,&remove,sizeof(remove));
                throw std::runtime_error("Cannot identify the temporary ABC file (Win32 "+std::to_string(inspected)+")");
            }
            owned=true;
            return;
        }
        throw std::runtime_error("Cannot reserve a unique temporary ABC file");
    }

    ~StagingFile(){
        if(!owned)return;
        const OutputHandle file{CreateFileW(path.c_str(),DELETE|FILE_READ_ATTRIBUTES,FILE_SHARE_READ,
            nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr)};
        FileIdentity current{};
        if(file.value!=INVALID_HANDLE_VALUE&&recording_output_path::ReadIdentity(file.value,current)==ERROR_SUCCESS&&
           SameFile(identity,current)){
            FILE_DISPOSITION_INFO remove{TRUE};
            SetFileInformationByHandle(file.value,FileDispositionInfo,&remove,sizeof(remove));
        }
    }
};

void ReportDestinationChanged(Result& result) {
    result.destinationChanged=true;
    result.error="The destination ABC file changed after selection. Choose the output path and confirm again.";
}

void WriteSample(Geom::OPolyMesh& target,const Mesh* mesh,Abc::OUInt32ArrayProperty* sourceMap=nullptr) {
    std::vector<Abc::V3f> positions,normals;
    std::vector<Abc::V2f> uvs;
    std::vector<int32_t> indices,counts;
    if(mesh) {
        for(const auto& p:mesh->positions)positions.emplace_back(p[0],p[1],p[2]);
        for(const auto& uv:mesh->uvs)uvs.emplace_back(uv[0],uv[1]);
        indices=mesh->indices;counts.assign(indices.size()/3,3);normals.assign(positions.size(),Abc::V3f(0));
        for(size_t i=0;i<indices.size();i+=3) {
            const auto a=indices[i],b=indices[i+1],c=indices[i+2];
            const auto n=(positions[b]-positions[a]).cross(positions[c]-positions[a]);
            normals[a]+=n;normals[b]+=n;normals[c]+=n;
        }
        for(auto& n:normals)if(n.length2()>0)n.normalize();
        if(mesh->normals.size()==positions.size())for(size_t i=0;i<normals.size();++i)normals[i]=Abc::V3f(mesh->normals[i][0],mesh->normals[i][1],mesh->normals[i][2]);
    }
    // Alembic treats a null array as "reuse the previous sample". Use valid
    // pointers with zero length when a material disappears at this time.
    const Abc::V3f empty3(0);const Abc::V2f empty2(0);const int32_t emptyIndex=0;
    Geom::OPolyMeshSchema::Sample sample{
        Abc::P3fArraySample(positions.empty()?&empty3:positions.data(),positions.size()),
        Abc::Int32ArraySample(indices.empty()?&emptyIndex:indices.data(),indices.size()),
        Abc::Int32ArraySample(counts.empty()?&emptyIndex:counts.data(),counts.size())};
    sample.setUVs(Geom::OV2fGeomParam::Sample(Abc::V2fArraySample(uvs.empty()?&empty2:uvs.data(),uvs.size()),Geom::kVertexScope));
    sample.setNormals(Geom::ON3fGeomParam::Sample(Abc::N3fArraySample(normals.empty()?&empty3:normals.data(),normals.size()),Geom::kVertexScope));
    target.getSchema().set(sample);
    if(sourceMap){
        const uint32_t empty=UINT32_MAX;
        const auto count=mesh?mesh->sourceVertices.size():0;
        sourceMap->set(Abc::UInt32ArraySample(count?mesh->sourceVertices.data():&empty,count));
    }
}

class FrozenAlembicWriter final : public plugins::MeshExportWriter {
    struct Part {
        uint32_t model;
        Geom::OPolyMesh shape;
        Geom::OVisibilityProperty visibility;
        Abc::OUInt32ArrayProperty sourceMap;
        Mesh mesh;
    };
    recording_output_path::Selection destination_;
    StagingFile staging_;
    OutputHandle cacheArchive_{INVALID_HANDLE_VALUE};
    bool projectCache_ = false;
    std::ofstream stream_;
    Abc::OArchive archive_;
    std::vector<Part> parts_;
    std::map<std::pair<uint32_t, uint32_t>, Geom::OPolyMesh> accessoryParts_;
    uint32_t sampling_ = 0, sampleCount_ = 0;
    uint64_t accessoryWorkspace_ = 0;
public:
    MmsResult Open(const plugins::EvaluationSceneSourceData& source, const std::filesystem::path& path,
        const std::vector<uint32_t>& models, const MmsAlembicExportV1& request,
        const recording_output_path::Selection* approved, bool projectCache = false) {
        projectCache_ = projectCache;
        struct Geometry { uint32_t model; MmsEvaluationMeshInfoV1 info; };
        std::vector<Geometry> geometry;
        auto remaining = request.maxWorkspaceBytes;
        const auto charge = [&](uint64_t count, uint64_t stride) {
            if (count > remaining / stride) return false;
            remaining -= count * stride;
            return true;
        };
        if (!charge(1, 64 * 1024) || !charge(models.size(), sizeof(Geometry) + sizeof(Part))) return MMS_E_MEMORY;
        geometry.reserve(models.size());
        for (const auto model : models) {
            MmsEvaluationMeshInfoV1 info{};
            if (auto status = source.meshInfo(model, info)) return status;
            if (!info.indexCount) continue;
            if (!info.vertexCount || info.vertexCount > INT32_MAX || info.indexCount % 3) return MMS_E_FAILED;
            // One posed sample, conversion scratch, topology and Ogawa sample metadata.
            if (!charge(info.vertexCount, projectCache ? 100 : 96) || !charge(info.indexCount, 16) ||
                !charge(info.materialCount, 512) || !charge(request.sampleCount, 384)) return MMS_E_MEMORY;
            geometry.push_back({model, info});
        }
        if (geometry.empty()) return MMS_E_NOT_FOUND;
        if (auto result = OpenOutput(path, request, approved, projectCache, false)) return result;
        auto root = archive_.getTop();
        parts_.reserve(geometry.size());
        for (const auto& item : geometry) {
            auto& part = parts_.emplace_back();
            const auto& info = item.info;
            part.model = item.model;
            const auto slot = projectCache ? (*source.models)[item.model].slot : item.model;
            auto name = "model_" + std::to_string(slot);
            if (projectCache) name += "_material_0_shader_0_pass_0";
            part.shape = Geom::OPolyMesh(root, name, sampling_);
            part.visibility = Geom::CreateVisibilityProperty(part.shape, sampling_);
            auto props = part.shape.getSchema().getUserProperties();
            Abc::OUInt64Property(props, "mmsObjectIdLow").set(info.object.id.lo);
            Abc::OUInt64Property(props, "mmsObjectIdHigh").set(info.object.id.hi);
            Abc::OUInt64Property(props, "mmsObjectGeneration").set(info.object.generation);
            auto& mesh = part.mesh;
            mesh.positions.resize(info.vertexCount);
            mesh.normals.resize(info.vertexCount);
            mesh.uvs.resize(info.vertexCount);
            if (projectCache) {
                Abc::OBoolProperty(props, "mdsVertexPatch").set(true);
                part.sourceMap = Abc::OUInt32ArrayProperty(props, "mdsSourceVertices", sampling_);
                mesh.sourceVertices.resize(info.vertexCount);
                std::iota(mesh.sourceVertices.begin(), mesh.sourceVertices.end(), uint32_t(0));
            }
            mesh.indices.resize(info.indexCount);
            for (uint32_t i = 0; i < info.indexCount; ++i) {
                uint32_t index = 0;
                if (auto status = source.meshIndex(item.model, i, index)) return status;
                if (index >= info.vertexCount) return MMS_E_FAILED;
                mesh.indices[i] = static_cast<int32_t>(index);
            }
            for (uint32_t i = 0; i < info.indexCount; i += 3) std::swap(mesh.indices[i+1], mesh.indices[i+2]);
            for (uint32_t m = 0; m < info.materialCount; ++m) {
                MmsEvaluationMeshMaterialV1 material{};
                if (auto status = source.meshMaterial(item.model, m, material)) return status;
                if (material.firstIndex > info.indexCount || material.indexCount > info.indexCount - material.firstIndex ||
                    material.firstIndex % 3 || material.indexCount % 3) return MMS_E_FAILED;
                if (!material.indexCount) continue;
                std::vector<int32_t> faces(material.indexCount / 3);
                std::iota(faces.begin(), faces.end(), int32_t(material.firstIndex / 3));
                auto& set = part.shape.getSchema().createFaceSet("material_" + std::to_string(m));
                set.getSchema().set(Geom::OFaceSetSchema::Sample(Abc::Int32ArraySample(faces)));
            }
        }
        return stream_ ? MMS_OK : MMS_E_FAILED;
    }

    MmsResult OpenAccessory(const MmsAlembicExportV1& request, uint32_t count) {
        constexpr uint64_t base = 64 * 1024;
        if (!count || request.maxWorkspaceBytes < base) return MMS_E_MEMORY;
        accessoryWorkspace_ = request.maxWorkspaceBytes - base;
        sampleCount_ = request.sampleCount;
        return OpenOutput({}, request, nullptr, true, true);
    }

    MmsResult AppendAccessory(uint32_t slot, uint32_t sample, const plugins::AccessoryMeshFrameData& frame) override {
        const auto needed = uint64_t(frame.vertices.size()) * 4 + uint64_t(frame.indices.size()) * 112;
        const auto partBytes = uint64_t(sampleCount_) * 384 + 512;
        if (needed > accessoryWorkspace_ || frame.materials.size() >= 65536 ||
            frame.vertices.size() > INT32_MAX) return MMS_E_MEMORY;
        const uint32_t materials = (std::max)(1u, static_cast<uint32_t>(frame.materials.size()));
        for (uint32_t material = 0; material < materials; ++material) {
            const auto key = std::make_pair(slot, material);
            auto part = accessoryParts_.find(key);
            if (part == accessoryParts_.end()) {
                if (partBytes > accessoryWorkspace_ - needed) return MMS_E_MEMORY;
                accessoryWorkspace_ -= partBytes;
                const auto name = "accessory_" + std::to_string(slot) + "_material_" + std::to_string(material) + "_shader_0_pass_0";
                part = accessoryParts_.try_emplace(key, archive_.getTop(), name, sampling_).first;
                for (uint32_t f = 0; f < sample; ++f) WriteSample(part->second, nullptr);
            }
            if (material >= frame.materials.size() || !frame.materials[material].indexCount) {
                WriteSample(part->second, nullptr);
                continue;
            }
            const auto& segment = frame.materials[material];
            Mesh mesh;
            std::vector<int32_t> remap(frame.vertices.size(), -1);
            for (uint32_t i = 0; i < segment.indexCount; i += 3) for (const int corner : {0, 2, 1}) {
                const auto source = frame.indices[segment.firstIndex + i + corner];
                auto& index = remap[source];
                if (index < 0) {
                    index = static_cast<int32_t>(mesh.positions.size());
                    const auto& v = frame.vertices[source];
                    mesh.positions.push_back({v.position[0], v.position[1], -v.position[2]});
                    mesh.normals.push_back({v.normal[0], v.normal[1], -v.normal[2]});
                    mesh.uvs.push_back({v.uv[0], 1 - v.uv[1]});
                }
                mesh.indices.push_back(index);
            }
            WriteSample(part->second, &mesh);
        }
        const auto range = accessoryParts_.lower_bound({slot, materials});
        for (auto i = range; i != accessoryParts_.end() && i->first.first == slot; ++i)
            WriteSample(i->second, nullptr);
        if (stream_.tellp() > std::streamoff(MMS_MESH_PROJECT_CACHE_MAX_BYTES)) return MMS_E_MEMORY;
        return stream_ ? MMS_OK : MMS_E_FAILED;
    }

private:
    MmsResult OpenOutput(const std::filesystem::path& path, const MmsAlembicExportV1& request,
        const recording_output_path::Selection* approved, bool projectCache, bool local) {
        projectCache_ = projectCache;
        if (projectCache) {
            const auto folder = local_data::CacheFile(L"mesh_bake_work");
            std::error_code error;
            std::filesystem::create_directories(folder, error);
            if (error) return MMS_E_FAILED;
            staging_.Create(folder / L"project-candidate.abc");
        } else {
            if (recording_output_path::ReadSelection(path.c_str(), destination_) != ERROR_SUCCESS) return MMS_E_FAILED;
            if (approved && !recording_output_path::SameSelection(*approved, destination_)) return MMS_E_CONFLICT;
            if (destination_.existing && !(request.flags & MMS_MESH_EXPORT_REPLACE)) return MMS_E_CONFLICT;
            staging_.Create(destination_.path);
        }
        stream_.open(staging_.path, std::ios::binary | std::ios::trunc);
        if (!stream_) return MMS_E_FAILED;
        Alembic::AbcCoreAbstract::MetaData metadata;
        metadata.set("application", "MikuMikuStudio");
        archive_ = Abc::OArchive(Alembic::AbcCoreOgawa::WriteArchive()(&stream_, metadata));
        sampling_ = archive_.addTimeSampling(Abc::TimeSampling(1.0 / request.samplesPerSecond,
            request.firstFrame / 30.0));
        auto root = archive_.getTop();
        Abc::OStringProperty(root.getProperties(), "coordinateSystem").set("right-handed Y-up; Z reflected from MMD; MMD units");
        Abc::OInt32Property(root.getProperties(), "sourceFrameRate").set(30);
        Abc::OInt32Property(root.getProperties(), "sampleFrameRate").set(request.samplesPerSecond);
        if (projectCache) {
            Abc::OInt32Property(root.getProperties(), "mdsBakeFirstFrame").set(request.firstFrame);
            const auto lastFrame = request.firstFrame + (request.sampleCount - 1) / (request.samplesPerSecond / 30);
            Abc::OInt32Property(root.getProperties(), "mdsBakeLastFrame").set(static_cast<int32_t>(lastFrame));
        }
        if (local) Abc::OBoolProperty(root.getProperties(), "mdsImportedLocal").set(true);
        return stream_ ? MMS_OK : MMS_E_FAILED;
    }

public:
    MmsResult Append(const plugins::EvaluationSceneFrameData& frame) override {
        for (auto& part : parts_) {
            auto& mesh = part.mesh;
            if (part.model >= frame.meshVertexCounts.size() || part.model >= frame.visibility.size() ||
                mesh.positions.size() != frame.meshVertexCounts[part.model]) return MMS_E_STALE;
            for (uint32_t i = 0; i < mesh.positions.size(); ++i) {
                MmsEvaluationMeshVertexV1 vertex{};
                if (auto status = frame.meshVertex(part.model, i, vertex)) return status;
                for (const auto value : vertex.position) if (!std::isfinite(value)) return MMS_E_FAILED;
                for (const auto value : vertex.normal) if (!std::isfinite(value)) return MMS_E_FAILED;
                for (const auto value : vertex.uv) if (!std::isfinite(value)) return MMS_E_FAILED;
                mesh.positions[i] = {vertex.position[0], vertex.position[1], -vertex.position[2]};
                mesh.normals[i] = {vertex.normal[0], vertex.normal[1], -vertex.normal[2]};
                mesh.uvs[i] = {vertex.uv[0], 1.f - vertex.uv[1]};
            }
            WriteSample(part.shape, &mesh, projectCache_ ? &part.sourceMap : nullptr);
            part.visibility.set(frame.visibility[part.model] ? Geom::kVisibilityVisible : Geom::kVisibilityHidden);
        }
        if (projectCache_ && stream_.tellp() > std::streamoff(MMS_MESH_PROJECT_CACHE_MAX_BYTES)) return MMS_E_MEMORY;
        return stream_ ? MMS_OK : MMS_E_FAILED;
    }

    MmsResult Publish(uint32_t& meshes) override {
        const auto count = static_cast<uint32_t>(parts_.size() + accessoryParts_.size());
        parts_.clear();
        accessoryParts_.clear();
        archive_.reset();
        stream_.flush();
        stream_.close();
        if (!stream_) return MMS_E_FAILED;
        if (projectCache_) {
            cacheArchive_.value = CreateFileW(staging_.path.c_str(), GENERIC_READ, FILE_SHARE_READ,
                nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
            FileIdentity identity{};
            if (cacheArchive_.value == INVALID_HANDLE_VALUE ||
                recording_output_path::ReadIdentity(cacheArchive_.value, identity) != ERROR_SUCCESS ||
                !SameFile(identity, staging_.identity)) return MMS_E_CONFLICT;
            if (identity.size > MMS_MESH_PROJECT_CACHE_MAX_BYTES) return MMS_E_MEMORY;
            meshes = count;
            return MMS_OK;
        }
        {
            const OutputHandle current{CreateFileW(staging_.path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ,
                nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr)};
            FileIdentity identity{};
            if (current.value == INVALID_HANDLE_VALUE ||
                recording_output_path::ReadIdentity(current.value, identity) != ERROR_SUCCESS ||
                !SameFile(identity, staging_.identity)) return MMS_E_CONFLICT;
        }
        std::wstring retained;
        const auto published = staged_output::Publish(staging_.path.native(), destination_.path, destination_.existing,
            destination_.existing ? staging_.path.native() + L".bak" : std::wstring{}, retained);
        if (!retained.empty()) runtime_log::WritePath("ABC previous output retained at", retained.c_str());
        if (FAILED(published)) {
            if (published == HRESULT_FROM_WIN32(ERROR_FILE_EXISTS) || published == HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS) ||
                (destination_.existing && published == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND))) return MMS_E_CONFLICT;
            return published == E_OUTOFMEMORY ? MMS_E_MEMORY : MMS_E_FAILED;
        }
        staging_.owned = false;
        meshes = count;
        return MMS_OK;
    }
    const std::filesystem::path* ProjectCacheArchive() const noexcept override {
        return cacheArchive_.value == INVALID_HANDLE_VALUE ? nullptr : &staging_.path;
    }
};
}
bool IsExporting() { return exporting; }
bool CanExport(const MMDApp* app) {
    if(!app||exporting||app->PlaybackActive()||app->state.recordingWindow)return false;
    for(int i=0;i<kModelSlotCount;++i)if(app->ModelSlot(i))return true;
    for(int i=0;i<255;++i)if(app->AccessorySlot(i))return true;
    return false;
}
Result Export(MMDApp& app,const std::filesystem::path& path,const Options& options,const Progress& progress) {
    return Export(app,path,options,progress,nullptr);
}
Result Export(MMDApp& app,const std::filesystem::path& path,const Options& options,const Progress& progress,
              const recording_output_path::Selection* approved) {
    Result result;
    if(!CanExport(&app)||!app.Renderer()||!app.Renderer()->device) {result.error="No scene is available, or playback/export is active";return result;}
    if((options.writeAbc&&path.empty())||(!options.writeAbc&&!options.bakeIntoProject)||options.firstFrame<0||options.lastFrame<options.firstFrame||options.lastFrame>frame_limits::maximum||
       options.framesPerSecond<1||options.framesPerSecond>120||(options.selectedOnly&&!app.SelectedModel())) {
        result.error="Invalid path, frame range, frame rate, or model selection";return result;
    }
    std::set<std::pair<bool,int>> chosen;
    for(const auto& choice:options.selection){
        if(choice.slot<0||choice.slot>=(choice.accessory?255:kModelSlotCount)||!chosen.emplace(choice.accessory,choice.slot).second||
           (choice.accessory?!app.AccessorySlot(choice.slot):!app.ModelSlot(choice.slot))){result.error="An output object is invalid, duplicated, or has been removed";return result;}
    }
    if(options.explicitSelection&&options.selection.empty()){result.error="No output object is selected";return result;}
    if(!options.bakeIntoProject)for(const auto& choice:options.selection)if(!choice.vertices.empty()||choice.selectedBoneVertices){result.error="Vertex-range filters require native project baking; enable Bake into project";return result;}
    // ---- MMV layer cutoff bake --------------------------------------------
    // The meshes recorded are the OUTPUT of layer x (the chain [maximum..x]
    // composed once by the runtime) and the baked objects' FX on [x..maximum]
    // are removed for good after a successful commit.  Every inexpressible
    // combination is refused here or in the sampling loop, before anything is
    // written; the same-layer order is the runtime's, and nothing is composed
    // or solved a second time on this side.
    const bool layerBake=options.mmvLayerCutoff>=0;
    const std::uint32_t cutoffLayer=layerBake?std::uint32_t(options.mmvLayerCutoff):mesh_bake_cache::kNoCutoffLayer;
    std::vector<const void*> layerObjects;
    native_mesh::LayerSampling layerSampling;
    if(layerBake){
        if(!options.bakeIntoProject){result.error="A layer bake records into the project; enable Bake into project";return result;}
        if(native_mesh::LayerBakeState()!=native_mesh::LayerBakeSupport::Available){
            result.error="MMV layer baking is no longer supported in MMS; use native mesh baking or ABC export";return result;}
        std::vector<std::uint32_t> layers;std::string layerError;
        if(!native_mesh::BakeLayerList(layers,layerError)){result.error=layerError;return result;}
        if(std::find(layers.begin(),layers.end(),cutoffLayer)==layers.end()){
            result.error="The selected MMV layer does not exist in this project";return result;}
        for(const auto& choice:options.selection)
            if(!choice.materials.empty()||!choice.vertices.empty()||choice.selectedBoneVertices){
                result.error="A layer bake replaces the whole object: material, vertex or bone-vertex filters would lose the unfiltered parts of the removed FX";return result;}
        // The full-range rule covers everything the removed FX may read: the
        // scene parameters (camera, light, gravity, accessories) through the
        // channel scene scope as well as every model's key range.  A shorter
        // range would silently drop the results outside it.
        unsigned sceneLast=unsigned(std::max(0,channel_bake::LastFrame(app,channel_bake::Scope::Scene)));
        for(int i=0;i<kModelSlotCount;++i)if(auto* p=app.ModelSlot(i))sceneLast=std::max(sceneLast,mdl::Mdl(p)->maxFrame);
        if(options.firstFrame!=0||options.lastFrame<int(sceneLast)){
            result.error="A layer bake must cover frame 0 to the last frame of the scene: results outside the range would be lost with the removed FX";return result;}
        for(const auto& choice:options.selection){
            const void* object=choice.accessory?static_cast<const void*>(app.AccessorySlot(choice.slot))
                                              :static_cast<const void*>(app.ModelSlot(choice.slot));
            if(object)layerObjects.push_back(object);}
        if(!options.explicitSelection)for(int i=0;i<kModelSlotCount;++i)if(auto* p=app.ModelSlot(i))
            layerObjects.push_back(static_cast<const void*>(p));
        if(!options.explicitSelection)for(int i=0;i<255;++i)if(auto* p=app.AccessorySlot(i))
            layerObjects.push_back(static_cast<const void*>(p));
        std::sort(layerObjects.begin(),layerObjects.end());
        layerObjects.erase(std::unique(layerObjects.begin(),layerObjects.end()),layerObjects.end());
    }
    struct Busy {
        MMDApp& app;
        Busy(MMDApp& a):app(a){exporting=true;}
        ~Busy(){exporting=false;app.state.messageSeen=1;if(app.MainWindow())InvalidateRect(app.MainWindow(),nullptr,FALSE);}
    } busy(app);
    try {
        mesh_bake::FrameCapture capture(app,options.bakeIntoProject,options.selectedOnly,layerBake);
        if(!capture.AllowsPartialObjects()&&options.bakeIntoProject)for(const auto& choice:options.selection)
            if(!choice.materials.empty()||!choice.vertices.empty()||choice.selectedBoneVertices)
                throw std::runtime_error("Select complete objects when baking effect geometry; partial caching would change the unbaked geometry");
        std::filesystem::path target;
        recording_output_path::Selection destination;
        if(options.writeAbc){
            const DWORD inspected=recording_output_path::ReadSelection(path.c_str(),destination);
            if(inspected!=ERROR_SUCCESS)
                throw std::runtime_error("Cannot inspect the destination ABC file (Win32 "+std::to_string(inspected)+")");
            if(approved&&!recording_output_path::SameSelection(*approved,destination)){
                ReportDestinationChanged(result);
                return result;
            }
            target=destination.path;
        } else {
            const auto workRoot=local_data::CacheFile(L"mesh_bake_work");
            if(workRoot.empty())throw std::runtime_error("The internal mesh bake work directory is unavailable: the application executable directory cannot be located");
            std::error_code directoryError;
            std::filesystem::create_directories(workRoot,directoryError);
            if(directoryError)throw std::runtime_error("Cannot create the internal mesh bake work directory: "+directoryError.message());
            target=workRoot/L"MMS-mesh-bake.abc";
        }
        StagingFile staging;
        staging.Create(target);
        const auto& temporary=staging.path;
        std::set<const void*> bakedObjects;
        std::ofstream stream(temporary,std::ios::binary|std::ios::trunc);
        stream.exceptions(std::ios::badbit|std::ios::failbit);
        {
            Alembic::AbcCoreAbstract::MetaData metadata;metadata.set("application","MikuMikuStudio");
            Abc::OArchive archive(Alembic::AbcCoreOgawa::WriteArchive()(&stream,metadata));
            const auto sampling=archive.addTimeSampling(Abc::TimeSampling(1.0/options.framesPerSecond,options.firstFrame/30.0));
            auto root=archive.getTop();
            Abc::OStringProperty(root.getProperties(),"coordinateSystem").set("right-handed Y-up; Z reflected from MMD; MMD units");
            Abc::OInt32Property(root.getProperties(),"sourceFrameRate").set(30);
            Abc::OInt32Property(root.getProperties(),"sampleFrameRate").set(options.framesPerSecond);
            std::map<std::string,Geom::OPolyMesh> objects;
            std::map<std::string,Abc::OUInt32ArrayProperty> sourceMaps;
            std::set<std::string> legacyOwners;
            if(options.bakeIntoProject){
                Abc::OInt32Property(root.getProperties(),"mdsBakeFirstFrame").set(options.firstFrame);
                Abc::OInt32Property(root.getProperties(),"mdsBakeLastFrame").set(options.lastFrame);
            }
            std::string samplingError;
            capture.BeginSampling();
            // The sampling session truncates the layer chain to [maximum..x]
            // and isolates the solver history for the whole run; it also makes
            // the bake capture read the cutoff layer's OUTPUT, never a second
            // host-side composition.
            if(layerBake){
                std::string layerError;
                if(!layerSampling.Begin(cutoffLayer,layerError))throw std::runtime_error(layerError);
            }
            struct PhysicsGuard{~PhysicsGuard(){bake::SetLayerPhysicsSuppressed(false);}} physicsGuard;
            // Native physics remains active during native mesh sampling.
            bake::SetLayerPhysicsSuppressed(false);
            BakePreview preview(&app);
            const bool complete=scene_sampling::Visit(app,options.firstFrame,options.lastFrame,options.framesPerSecond,
                [&](double seconds,bool output) {
                    const int frame=int(std::floor(seconds*30+1e-6));
                    if(progress&&!progress(frame,options.lastFrame)){result.cancelled=true;return false;}
                    FrameSceneOutputScope frameOutput(&app);
                    if(!frameOutput.Ready())throw std::runtime_error("A valid device viewport is unavailable for geometry sampling");
                    capture.BeginFrame();
                    RenderFrameScene(&app);
                    if(layerBake&&output){
                        // Per-frame expressibility: everything the mesh cache
                        // cannot record must be unchanged, and a positive
                        // cutoff additionally needs the structure, bindings,
                        // poses and morphs to match the source.  Any
                        // difference is refused here - before a single write -
                        // instead of being lost with the removed FX.
                        native_mesh::LayerOutput layerOutput,layerSource;
                        std::string queryError;
                        if(!layerSampling.Query(layerOutput,queryError,&layerSource))throw std::runtime_error(queryError);
                        for(const void* object:layerObjects){
                            const auto id=std::uint64_t(reinterpret_cast<std::uintptr_t>(object));
                            const native_mesh::LayerObject* baked=nullptr;const native_mesh::LayerObject* sourceStage=nullptr;
                            for(const auto& candidate:layerOutput.objects)if(candidate.objectId==id)baked=&candidate;
                            for(const auto& candidate:layerSource.objects)if(candidate.objectId==id)sourceStage=&candidate;
                            if(!baked||!sourceStage){
                                std::string detail="The sampled layer output does not contain an object that was baked (object id "+std::to_string(id)+", output "+std::to_string(layerOutput.objects.size())+" objects:";
                                for(const auto& candidate:layerOutput.objects)detail+=" "+std::to_string(candidate.objectId);
                                detail+="; source "+std::to_string(layerSource.objects.size())+" objects:";
                                for(const auto& candidate:layerSource.objects)detail+=" "+std::to_string(candidate.objectId);
                                throw std::runtime_error(detail+")");
                            }
                            std::wstring detail;
                            if(bake::CheckLayerMeshCacheExpressible(*baked,*sourceStage,detail)!=bake::LayerError::None)
                                throw std::runtime_error("Layer bake refused before commit: the layer changed a field the mesh cache cannot store (material, additional UV, edge, flags or visibility)");
                            if(cutoffLayer>0&&!bake::CompareLayerStages(*baked,*sourceStage).Empty())
                                throw std::runtime_error("Layer bake refused before commit: a bake to a positive layer requires the structure, bindings, poses and morphs to match the source, and this layer changed them");
                        }
                    }
                    auto sample=capture.ReadFrame();
                    if(!output)return true;
                    legacyOwners.merge(sample.legacyGeometry);
                    std::set<std::string> written;
                    for(auto& mesh:sample.meshes) {
                        const bool model=mesh.name.rfind("model_",0)==0;
                        const auto slot=std::stoi(mesh.name.substr(model?6:10));
                        const void* object=model?static_cast<const void*>(app.ModelSlot(slot)):static_cast<const void*>(app.AccessorySlot(slot));
                        if(!object)continue;
                        if(options.selectedOnly&&object!=app.SelectedModel())continue;
                        const Selection* choice=nullptr;
                        if(options.explicitSelection){
                            for(const auto& candidate:options.selection)if(candidate.accessory!=model&&candidate.slot==slot){choice=&candidate;break;}
                            if(!choice)continue;
                        }
                        if(options.bakeIntoProject&&mesh_bake_cache::ActiveAt(object,seconds)) {
                            mesh_bake_cache::EntryInfo info;
                            if(mesh_bake_cache::InfoAt(object,seconds,info)&&info.includesLegacyGeometry)
                                legacyOwners.insert(mesh_bake::ObjectName(mesh.name));
                        }
                        if(choice){
                            const auto material=uint32_t(std::stoul(mesh.name.substr(mesh.name.find("_material_")+10)));
                            if(!choice->materials.Allows(material))continue;
                            if(options.bakeIntoProject&&(!choice->materials.empty()||!choice->vertices.empty()||choice->selectedBoneVertices)){
                                if(legacyOwners.count(mesh_bake::ObjectName(mesh.name)))
                                    throw std::runtime_error("Select complete objects when baking effect geometry; partial caching would change the unbaked geometry");
                                mesh.vertexPatch=true;
                                if(mesh.sourceVertices.size()!=mesh.positions.size())throw std::runtime_error("This mesh has no source-vertex mapping for a partial bake");
                                bool any=false;
                                for(auto& vertex:mesh.sourceVertices){
                                    if(vertex==UINT32_MAX)throw std::runtime_error("Generated vertices cannot be partially baked without a source index; select the complete object");
                                    bool selected=choice->vertices.Allows(vertex);
                                    if(choice->selectedBoneVertices){
                                        if(!model)throw std::runtime_error("Accessories do not have bone-weight selections");
                                        const auto& m=*mdl::Mdl(app.ModelSlot(slot));if(vertex>=m.vertexCount)throw std::runtime_error("Source vertex index exceeds model geometry");
                                        bool weighted=false;
                                        if(m.boneSelection){
                                            const BoneSelectionView bones{m.boneSelection,m.boneCount};
                                            weighted=m.physicsMode==2
                                                ?HasSelectedBoneInfluence(m.pmxVertices[vertex],bones)
                                                :HasSelectedBoneInfluence(m.rawVertices[vertex],bones);
                                        }
                                        selected&=weighted;
                                    }
                                    if(!selected)vertex=UINT32_MAX;else any=true;
                                }
                                if(!any)continue;
                            }
                        }
                        bakedObjects.insert(object);
                        auto found=objects.find(mesh.name);
                        if(found==objects.end()) {
                            Geom::OPolyMesh shape(root,mesh.name,sampling);
                            if(mesh.vertexPatch)
                                Abc::OBoolProperty(shape.getSchema().getUserProperties(),"mdsVertexPatch").set(true);
                            // Complete native bakes also need the original rows:
                            // capture reorders and duplicates vertices by material.
                            // Generated vertices keep their no-source marker.
                            if(options.bakeIntoProject){
                                if(mesh.sourceVertices.size()!=mesh.positions.size())
                                    throw std::runtime_error("This mesh has no source-vertex mapping for a project bake");
                                sourceMaps.emplace(mesh.name,Abc::OUInt32ArrayProperty(shape.getSchema().getUserProperties(),"mdsSourceVertices",sampling));
                            }
                            for(unsigned i=0;i<result.samples;++i)WriteSample(shape,nullptr,sourceMaps.count(mesh.name)?&sourceMaps.at(mesh.name):nullptr);
                            found=objects.emplace(mesh.name,std::move(shape)).first;
                        }
                        WriteSample(found->second,&mesh,sourceMaps.count(mesh.name)?&sourceMaps.at(mesh.name):nullptr);written.insert(mesh.name);
                    }
                    for(auto& object:objects)if(!written.count(object.first))WriteSample(object.second,nullptr,sourceMaps.count(object.first)?&sourceMaps.at(object.first):nullptr);
                    ++result.samples;
                    if(options.preview&&preview.Due(frame==options.lastFrame))preview.Present();
                    return true;
                },samplingError);
            capture.EndSampling();
            if(!complete&&!result.cancelled)throw std::runtime_error(samplingError.empty()?"Geometry sampling did not complete":samplingError);
            if(options.bakeIntoProject)for(auto& [name,mesh]:objects)
                if(legacyOwners.count(mesh_bake::ObjectName(name)))Abc::OBoolProperty(mesh.getSchema().getUserProperties(),"mdsLegacyGeometry").set(true);
            result.meshes=unsigned(objects.size());
            if(!result.cancelled&&!result.meshes)throw std::runtime_error("No visible mesh draws were captured; the current rendering path cannot be exported");
        }
        stream.flush();stream.close();
        if(result.cancelled)return result;
        FileIdentity sampled{};
        {
            const OutputHandle file{CreateFileW(temporary.c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ,
                nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr)};
            if(file.value==INVALID_HANDLE_VALUE||recording_output_path::ReadIdentity(file.value,sampled)!=ERROR_SUCCESS||
               !SameFile(staging.identity,sampled))
                throw std::runtime_error("The temporary ABC file changed while exporting; retry the export");
        }
        if(options.writeAbc){
            const HRESULT published=staged_output::Publish(temporary.native(),destination.path,destination.existing,
                destination.existing?temporary.native()+L".bak":std::wstring{},result.retainedPrevious);
            if(!result.retainedPrevious.empty())
                runtime_log::WritePath("ABC previous output retained at",result.retainedPrevious.c_str());
            if(FAILED(published)){
                if(published==HRESULT_FROM_WIN32(ERROR_FILE_EXISTS)||published==HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS)||
                   (destination.existing&&published==HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND))){
                    ReportDestinationChanged(result);
                    return result;
                }
                throw std::runtime_error("Cannot publish the destination ABC file; check its permissions and whether it is open, then retry");
            }
            staging.owned=false;
            result.abcWritten=true;
        }
        if(options.bakeIntoProject){
            // Check that the cache copies only the archive we sampled, and hold
            // it against writes/deletes while Install reads it by path.
            const auto& archivePath=options.writeAbc?target:temporary;
            const OutputHandle archive{CreateFileW(archivePath.c_str(),GENERIC_READ,FILE_SHARE_READ,
                nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr)};
            FileIdentity current{};
            if(archive.value==INVALID_HANDLE_VALUE||recording_output_path::ReadIdentity(archive.value,current)!=ERROR_SUCCESS||
               current!=sampled)
                throw std::runtime_error("Cannot read the sampled ABC for mesh baking; the archive changed or is in use");
            // Validate and allocate the cache before changing effects. A failed
            // project bake leaves a successfully exported ABC available.
            // A selected controller can supply a dependency without drawing any
            // geometry. It still receives enable keys when its output is baked.
            if(options.explicitSelection)for(const auto& choice:options.selection){
                const void* object=choice.accessory?static_cast<const void*>(app.AccessorySlot(choice.slot)):static_cast<const void*>(app.ModelSlot(choice.slot));
                if(object&&(!options.selectedOnly||object==app.SelectedModel()))bakedObjects.insert(object);
            }
            const std::vector<const void*> objects(bakedObjects.begin(),bakedObjects.end());
            if(layerBake){
                // Conservative cross-object rule: with the FX of [x..maximum]
                // removed, an object outside this bake may read the baked one's
                // intermediate state through its own upper-layer FX, which no
                // cache in this build can represent.  Refused before any write.
                const auto covered=[&](const void* object){return std::find(objects.begin(),objects.end(),object)!=objects.end();};
                for(int i=0;i<kModelSlotCount;++i)if(auto* p=app.ModelSlot(i))if(!covered(static_cast<const void*>(p))){
                    result.error="A layer bake must cover every scene object: an unbaked object's upper-layer FX may read this object's intermediate state";return result;}
                for(int i=0;i<255;++i)if(auto* p=app.AccessorySlot(i))if(!covered(static_cast<const void*>(p))){
                    result.error="A layer bake must cover every scene object: an unbaked object's upper-layer FX may read this object's intermediate state";return result;}
            }
            std::string message;
            std::vector<std::uint64_t> objectIds;for(const void* object:objects)objectIds.push_back(std::uint64_t(reinterpret_cast<std::uintptr_t>(object)));
            if(!mesh_bake_cache::Install(app,archivePath,message,
                [&](std::string& error){
                    if(!layerBake)return capture.Commit(objects,options.firstFrame,options.lastFrame,error);
                    // One transaction, in this order: open, stage the removal
                    // of the baked objects' FX on [x..maximum], commit.  The
                    // commit is the single irreversible step and everything
                    // that can fail runs before it; a failure anywhere cancels
                    // the transaction and aborts the install, so both the
                    // cache and the FX assignments stay exactly as they were.
                    native_mesh::LayerBakeTransaction transaction;
                    std::string step;
                    if(!transaction.Begin(step)||!transaction.StageRemoval(objectIds,cutoffLayer,step)||!transaction.Commit(step)){
                        error=step.empty()?std::string("The MMV layer removal could not be committed"):step;
                        return false;
                    }
                    return true;
                },cutoffLayer))
                throw std::runtime_error(message);
            result.baked=true;app.SceneModified()=1;
        }
        result.success=true;
    } catch(const std::exception& e) {result.error=e.what();}
      catch(...) {result.error="Unexpected geometry export failure";}
    // The next normal repaint rebuilds the original GPU buffers and MMV pose.
    app.state.messageSeen=1;if(app.MainWindow())InvalidateRect(app.MainWindow(),nullptr,FALSE);
    return result;
}
}

namespace mikumikustudio::plugins {
MmsResult CreateAlembicWriter(const EvaluationSceneSourceData& source, const std::filesystem::path& destination,
    const std::vector<uint32_t>& models, const MmsAlembicExportV1& request,
    const recording_output_path::Selection* approved, std::unique_ptr<MeshExportWriter>& out) {
    auto writer = std::make_unique<alembic_export::FrozenAlembicWriter>();
    if (auto status = writer->Open(source, destination, models, request, approved)) return status;
    out = std::move(writer);
    return MMS_OK;
}
MmsResult CreateProjectMeshCacheWriter(const EvaluationSceneSourceData& source, const std::filesystem::path&,
    const std::vector<uint32_t>& models, const MmsAlembicExportV1& request,
    const recording_output_path::Selection*, std::unique_ptr<MeshExportWriter>& out) {
    auto writer = std::make_unique<alembic_export::FrozenAlembicWriter>();
    if (auto status = writer->Open(source, {}, models, request, nullptr, true)) return status;
    out = std::move(writer);
    return MMS_OK;
}
MmsResult CreateAccessoryProjectCacheWriter(const MmsAlembicExportV1& request, uint32_t count,
    std::unique_ptr<MeshExportWriter>& out) {
    auto writer = std::make_unique<alembic_export::FrozenAlembicWriter>();
    if (auto status = writer->OpenAccessory(request, count)) return status;
    out = std::move(writer);
    return MMS_OK;
}
}
