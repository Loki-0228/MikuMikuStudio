#pragma once

// C++17 ownership over mms.scene.evaluate 1.0 tables and handles.
// Capture belongs on the host UI thread; the host decides which thread that
// is. Evaluate, reads, retain and release may run on workers. Concurrent const
// reads are allowed, but moving/releasing a wrapper must not race its use.
// Give workers independent Retain() owners when their cleanup is independent.
// Service contexts must outlive every wrapper, including its destructor.
// During stop, join workers and explicitly Release() owners, retaining them
// for retry on failure. Destruction performs one best-effort release only.
#include <mms/evaluation.h>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <new>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <vector>

namespace mms::sdk {
namespace evaluation_detail {
template<class T> constexpr MmsHeader Header() noexcept {
    return {static_cast<std::uint32_t>(sizeof(T)),1,0};
}
inline void NormalizeApiHeader(MmsEvaluationApiV1& api) noexcept {
    api.h={static_cast<std::uint32_t>(sizeof(MmsEvaluationApiV1)),1,0};
}
template<class F> MmsResult Call(F&& function) noexcept {
    try { return function(); }
    catch(const std::bad_alloc&) { return MMS_E_MEMORY; }
    catch(const std::length_error&) { return MMS_E_MEMORY; }
    catch(...) { return MMS_E_FAILED; }
}
inline bool Id(MmsId id) noexcept { return id.lo || id.hi; }
inline bool Object(MmsObjectRef object) noexcept { return Id(object.id) && object.generation; }
inline bool CameraParent(uint32_t kind, MmsObjectRef model, MmsId bone) noexcept {
    if (kind == MMS_CAMERA_MOTION_PARENT_BONE) return Object(model) && Id(bone);
    return (kind == MMS_CAMERA_MOTION_PARENT_NONE || kind == MMS_CAMERA_MOTION_PARENT_UNRESOLVED) &&
        !Id(model.id) && !model.generation && !Id(bone);
}
template<class T> bool ValueHeader(const T& value) noexcept {
    return value.h.size>=sizeof(T) && value.h.major==1 && value.h.minor==0;
}
inline bool ValidCameraSample(const MmsCameraMotionSampleV1& value) noexcept {
    if (value.orthographic > 1 || !std::isfinite(value.distance) || !std::isfinite(value.fovDegrees) ||
        !CameraParent(value.parentKind, value.parentModel, value.parentBone)) return false;
    for (unsigned axis = 0; axis < 3; ++axis)
        if (!std::isfinite(value.position[axis]) || !std::isfinite(value.rotationRadians[axis])) return false;
    return true;
}
template<class T,class F,class Validate> MmsResult Read(T& out,F&& function,Validate&& valid) noexcept {
    return Call([&]() -> MmsResult {
        T candidate{}; candidate.h=Header<T>();
        const auto result=function(candidate);
        if(result!=MMS_OK) return result;
        if(!ValueHeader(candidate)) return MMS_E_VERSION;
        if(!valid(candidate)) return MMS_E_FAILED;
        out=candidate; return MMS_OK;
    });
}
inline MmsResult QueryUnified(const MmsHostV1& host, MmsEvaluationApiV1& out) {
    if(host.h.size<sizeof(host) || host.h.major!=1) return MMS_E_VERSION;
    if(!host.queryService) return MMS_E_ARGUMENT;
    MmsEvaluationApiV1 table{};
    const auto result=host.queryService(host.context,{"mms.scene.evaluate",18},1,0,static_cast<std::uint32_t>(sizeof(table)),&table);
    if(result!=MMS_OK) return result;
    if(table.h.size<sizeof(table) || table.h.major!=1) return MMS_E_VERSION;
    NormalizeApiHeader(table);
    out=table;
    return MMS_OK;
}
inline bool Complete(const MmsEvaluationApiV1& api) noexcept {
    return api.getCapabilities && api.createSource && api.describeSource && api.boneAt && api.sampleBone && api.retain && api.release &&
        api.createSourceChannels && api.describeSourceChannels && api.morphAt && api.sampleMorph &&
        api.describeSourceDisplay && api.ikAt && api.selectorAt && api.sampleVisibility && api.sampleIk && api.sampleParent && api.sampleParentState &&
        api.getSceneCapabilities && api.createSceneSource && api.describeSceneSource && api.sceneModelAt && api.sceneBoneAt &&
        api.evaluateFrame && api.describeFrame && api.frameModelAt && api.readBonePose;
}
inline bool Capabilities(const MmsEvaluationSceneCapsV1& caps) noexcept {
    if(caps.reserved || (caps.flags & ~MMS_EVALUATION_SCENE_SKELETON)) return false;
    if(!caps.flags) return true;
    return caps.maxSourceBytes && caps.maxFrameBytes && caps.maxWorkspaceBytes &&
        caps.maxSourceBytes<=caps.maxClientBytes && caps.maxFrameBytes<=caps.maxClientBytes && caps.maxClientBytes<=caps.maxTotalBytes &&
        caps.maxWorkspaceBytes<=caps.maxClientWorkspaceBytes && caps.maxClientWorkspaceBytes<=caps.maxTotalWorkspaceBytes;
}
inline bool SourceInfo(const MmsEvaluationSceneInfoV1& info) noexcept {
    return info.captureId && info.retainedBytes && info.flags==MMS_EVALUATION_SCENE_SKELETON;
}
inline bool FrameInfo(const MmsEvaluationFrameInfoV1& info,bool signedTime=false) noexcept {
    return info.captureId && info.frameId && info.retainedBytes && info.flags==MMS_EVALUATION_SCENE_SKELETON &&
        (signedTime || info.time.numerator>=0) && info.time.denominator;
}
inline bool Model(const MmsEvaluationSceneModelV1& model,bool frame) noexcept {
    return Object(model.object) && !model.reserved &&
        (frame ? model.flags==MMS_EVALUATION_SCENE_VISIBILITY_VALID && model.visibility<=255 : !model.flags && !model.visibility);
}
inline bool Pose(const MmsEvaluationScenePoseV1& pose) noexcept {
    if(!Id(pose.bone) || pose.reserved) return false;
    for(unsigned i=0;i<16;++i)
        if(!std::isfinite(pose.rigid[i]) || !std::isfinite(pose.scaled[i]) ||
           !std::isfinite(pose.attachmentBefore[i]) || !std::isfinite(pose.attachmentAfter[i])) return false;
    for(float position:pose.jointPosition) if(!std::isfinite(position)) return false;
    return true;
}
struct Lease {
    using EvaluateFrame = decltype(MmsEvaluationApiV1::evaluateFrame);
    MmsEvaluationApiV1 api{};
    MmsHandle handle=0;
    EvaluateFrame signedEvaluate=nullptr;
    Lease() noexcept=default;
    Lease(const Lease&)=delete;
    Lease& operator=(const Lease&)=delete;
    Lease(Lease&& other) noexcept : api(std::exchange(other.api,{})),handle(std::exchange(other.handle,0)),
        signedEvaluate(std::exchange(other.signedEvaluate,nullptr)) {}
    Lease& operator=(Lease&&)=delete;
    ~Lease() noexcept { (void)Release(); }
    MmsResult Release() noexcept {
        if(!handle) return MMS_OK;
        const auto result=Call([&] { return api.release(api.context,handle); });
        if(result!=MMS_OK) return result;
        Detach(); return MMS_OK;
    }
    MmsHandle Detach() noexcept { api={}; signedEvaluate=nullptr; return std::exchange(handle,0); }
    void Adopt(const MmsEvaluationApiV1& table,MmsHandle value,EvaluateFrame evaluate=nullptr) noexcept {
        api=table; handle=value; signedEvaluate=evaluate;
    }
    MmsResult Evaluate(const MmsEvaluationFrameQueryV1& query,MmsHandle& out) const noexcept {
        return Call([&] { return (signedEvaluate ? signedEvaluate : api.evaluateFrame)(api.context,&query,&out); });
    }
    MmsResult Retain(Lease& out) const noexcept {
        if(!handle) return MMS_E_NOT_READY;
        if(out.handle) return MMS_E_BUSY;
        MmsHandle candidate=0;
        const auto result=Call([&] { return api.retain(api.context,handle,&candidate); });
        if(result!=MMS_OK) return result;
        if(!candidate || candidate==handle) return MMS_E_FAILED;
        out.Adopt(api,candidate,signedEvaluate); return MMS_OK;
    }
};
} // namespace evaluation_detail

class EvaluationServices;
class EvaluationSceneSource;

struct EvaluationFrameOptions {
    std::uint64_t maxRetainedBytes=0;
    std::uint64_t maxWorkspaceBytes=0;
};

class EvaluationSceneFrame {
    evaluation_detail::Lease lease_;
    friend class EvaluationSceneSource;
    friend class EvaluationSampleJob;
public:
    EvaluationSceneFrame() noexcept=default;
    EvaluationSceneFrame(const EvaluationSceneFrame&)=delete;
    EvaluationSceneFrame& operator=(const EvaluationSceneFrame&)=delete;
    EvaluationSceneFrame(EvaluationSceneFrame&&) noexcept=default;
    EvaluationSceneFrame& operator=(EvaluationSceneFrame&&)=delete;
    ~EvaluationSceneFrame() noexcept=default;
    explicit operator bool() const noexcept { return lease_.handle!=0; }
    MmsHandle get() const noexcept { return lease_.handle; }
    const MmsEvaluationApiV1& api() const noexcept { return lease_.api; }
    MmsResult Info(MmsEvaluationFrameInfoV1& out) const noexcept {
        if(!*this) return MMS_E_NOT_READY;
        return evaluation_detail::Read(out,[&](auto& value) { return lease_.api.describeFrame(lease_.api.context,lease_.handle,&value); },
            [&](const auto& value) { return evaluation_detail::FrameInfo(value,lease_.signedEvaluate != nullptr); });
    }
    MmsResult ModelAt(std::uint32_t index,MmsEvaluationSceneModelV1& out) const noexcept {
        if(!*this) return MMS_E_NOT_READY;
        return evaluation_detail::Read(out,[&](auto& value) { return lease_.api.frameModelAt(lease_.api.context,lease_.handle,index,&value); },
            [](const auto& value) { return evaluation_detail::Model(value,true); });
    }
    MmsResult ReadBonePose(std::uint32_t model,std::uint32_t bone,MmsEvaluationScenePoseV1& out) const noexcept {
        if(!*this) return MMS_E_NOT_READY;
        return evaluation_detail::Read(out,[&](auto& value) { return lease_.api.readBonePose(lease_.api.context,lease_.handle,model,bone,&value); },evaluation_detail::Pose);
    }
    MmsResult ReadBonePoses(std::uint32_t model,std::uint32_t first,std::uint32_t count,std::vector<MmsEvaluationScenePoseV1>& out) const noexcept {
        if(!*this) return MMS_E_NOT_READY;
        if(!lease_.api.readBonePoses) return MMS_E_UNSUPPORTED;
        return evaluation_detail::Call([&]() -> MmsResult {
            std::vector<MmsEvaluationScenePoseV1> buffer(count);
            const auto result=lease_.api.readBonePoses(lease_.api.context,lease_.handle,model,first,count,buffer.data());
            if(result!=MMS_OK) return result;
            for(const auto& item:buffer) if(!evaluation_detail::ValueHeader(item) || !evaluation_detail::Pose(item)) return MMS_E_FAILED;
            out=std::move(buffer);
            return MMS_OK;
        });
    }
    MmsResult QueryData(std::uint32_t objectIndex,MmsString dataId,void* outStruct,std::uint32_t outSize) const noexcept {
        if(!*this) return MMS_E_NOT_READY;
        if(!lease_.api.queryData) return MMS_E_UNSUPPORTED;
        return lease_.api.queryData(lease_.api.context,lease_.handle,objectIndex,dataId,outStruct,outSize);
    }
    MmsResult Retain(EvaluationSceneFrame& out) const noexcept { return lease_.Retain(out.lease_); }
    MmsResult Release() noexcept { return lease_.Release(); }
    MmsHandle detach() noexcept { return lease_.Detach(); }
};

struct EvaluationSampleOptions {
    std::uint64_t maximumBytes=0;
    std::uint64_t maxWorkspaceBytes=0;
    std::uint32_t physicsPolicy=MMS_SAMPLE_NO_PHYSICS;
};

struct EvaluationSampleResult {
    std::uint64_t sampleId=0;
    MmsTime time{};
    MmsResult status=MMS_E_NOT_READY;
    std::uint32_t physicsPolicy=0;
    EvaluationSceneFrame frame;
};

class EvaluationSampleJob {
    friend class EvaluationSceneSource;
    MmsEvaluationApiV1 api_{};
    MmsHandle handle_=0,source_=0;
    evaluation_detail::Lease::EvaluateFrame signedEvaluate_=nullptr;
    std::uint64_t requestId_=0,captureId_=0,revision_=0;
    std::uint32_t count_=0,policy_=0;
public:
    EvaluationSampleJob() noexcept=default;
    EvaluationSampleJob(const EvaluationSampleJob&)=delete;
    EvaluationSampleJob& operator=(const EvaluationSampleJob&)=delete;
    EvaluationSampleJob(EvaluationSampleJob&& other) noexcept
        : api_(std::exchange(other.api_,{})),handle_(std::exchange(other.handle_,0)),source_(other.source_),
          signedEvaluate_(other.signedEvaluate_),requestId_(other.requestId_),captureId_(other.captureId_),
          revision_(other.revision_),count_(other.count_),policy_(other.policy_) {}
    EvaluationSampleJob& operator=(EvaluationSampleJob&&)=delete;
    ~EvaluationSampleJob() noexcept { (void)Release(); }
    explicit operator bool() const noexcept { return handle_!=0; }
    MmsHandle get() const noexcept { return handle_; }
    MmsResult Query(MmsSampleJobInfoV1& out) const noexcept {
        if(!*this) return MMS_E_NOT_READY;
        return evaluation_detail::Read(out,[&](auto& value) { return api_.querySamples(api_.context,handle_,&value); },
            [&](const auto& value) {
                return value.requestId==requestId_ && value.captureId==captureId_ && value.hostRevision==revision_ &&
                    value.count==count_ && value.succeeded<=value.completed && value.completed<=value.count &&
                    value.state>=MMS_SAMPLE_QUEUED && value.state<=MMS_SAMPLE_CANCELLED &&
                    (value.state!=MMS_SAMPLE_COMPLETE || value.completed==value.count);
            });
    }
    // MMS_OK means a row was read. Its status describes the individual evaluation.
    MmsResult Read(std::uint32_t index,EvaluationSampleResult& out) const noexcept {
        if(!*this) return MMS_E_NOT_READY;
        if(out.frame) return MMS_E_BUSY;
        if(index>=count_) return MMS_E_ARGUMENT;
        MmsSampleResultV1 row{};
        row.h=evaluation_detail::Header<MmsSampleResultV1>();
        const auto result=evaluation_detail::Call([&] { return api_.readSample(api_.context,handle_,index,&row); });
        if(result!=MMS_OK) return result;
        if(row.frame==handle_ || row.frame==source_) return MMS_E_FAILED;
        const bool header=evaluation_detail::ValueHeader(row);
        if(!header || !row.sampleId || !row.time.denominator || row.physicsPolicy!=policy_ ||
            (row.status==MMS_OK)!=(row.frame!=0) || (row.frame && !signedEvaluate_ && row.time.numerator<0)) {
            // A successful read transfers a regular frame lease even if the returned metadata is malformed.
            if(row.frame) (void)evaluation_detail::Call([&] { return api_.release(api_.context,row.frame); });
            return header ? MMS_E_FAILED : MMS_E_VERSION;
        }
        out.sampleId=row.sampleId;
        out.time=row.time;
        out.status=row.status;
        out.physicsPolicy=row.physicsPolicy;
        if(row.frame) out.frame.lease_.Adopt(api_,row.frame,signedEvaluate_);
        return MMS_OK;
    }
    MmsResult Cancel() const noexcept {
        if(!*this) return MMS_E_NOT_READY;
        return evaluation_detail::Call([&] { return api_.cancelSamples(api_.context,handle_); });
    }
    MmsResult Release() noexcept {
        if(!*this) return MMS_OK;
        const auto result=evaluation_detail::Call([&] { return api_.releaseSamples(api_.context,handle_); });
        if(result==MMS_OK) { handle_=0; api_={}; }
        return result;
    }
};

class EvaluationSceneSource {
    evaluation_detail::Lease lease_;
    friend class EvaluationServices;
    friend class EvaluationSignedSceneServices;
public:
    EvaluationSceneSource() noexcept=default;
    EvaluationSceneSource(const EvaluationSceneSource&)=delete;
    EvaluationSceneSource& operator=(const EvaluationSceneSource&)=delete;
    EvaluationSceneSource(EvaluationSceneSource&&) noexcept=default;
    EvaluationSceneSource& operator=(EvaluationSceneSource&&)=delete;
    ~EvaluationSceneSource() noexcept=default;
    explicit operator bool() const noexcept { return lease_.handle!=0; }
    MmsHandle get() const noexcept { return lease_.handle; }
    const MmsEvaluationApiV1& api() const noexcept { return lease_.api; }
    MmsResult Info(MmsEvaluationSceneInfoV1& out) const noexcept {
        if(!*this) return MMS_E_NOT_READY;
        return evaluation_detail::Read(out,[&](auto& value) { return lease_.api.describeSceneSource(lease_.api.context,lease_.handle,&value); },evaluation_detail::SourceInfo);
    }
    MmsResult ModelAt(std::uint32_t index,MmsEvaluationSceneModelV1& out) const noexcept {
        if(!*this) return MMS_E_NOT_READY;
        return evaluation_detail::Read(out,[&](auto& value) { return lease_.api.sceneModelAt(lease_.api.context,lease_.handle,index,&value); },
            [](const auto& value) { return evaluation_detail::Model(value,false); });
    }
    MmsResult BoneAt(std::uint32_t model,std::uint32_t index,MmsEvaluationSceneBoneV1& out) const noexcept {
        if(!*this) return MMS_E_NOT_READY;
        return evaluation_detail::Read(out,[&](auto& value) { return lease_.api.sceneBoneAt(lease_.api.context,lease_.handle,model,index,&value); },
            [index](const auto& value) { return evaluation_detail::Id(value.bone) && value.index==index && !value.reserved; });
    }
    MmsResult Evaluate(MmsTime time,EvaluationSceneFrame& out,EvaluationFrameOptions options={}) const noexcept {
        if(!*this) return MMS_E_NOT_READY;
        if(out) return MMS_E_BUSY;
        const MmsEvaluationFrameQueryV1 query{evaluation_detail::Header<MmsEvaluationFrameQueryV1>(),lease_.handle,time,
            options.maxRetainedBytes,options.maxWorkspaceBytes,0,0};
        MmsHandle candidate=0;
        const auto result=lease_.Evaluate(query,candidate);
        if(result!=MMS_OK) return result;
        if(!candidate || candidate==lease_.handle) return MMS_E_FAILED;
        out.lease_.Adopt(lease_.api,candidate,lease_.signedEvaluate); return MMS_OK;
    }
    MmsResult SampleCapabilities(MmsSampleCapsV1& out) const noexcept {
        if(!*this) return MMS_E_NOT_READY;
        const auto& api=lease_.api;
        if(!api.sampleCapabilities || !api.requestSamples || !api.querySamples || !api.readSample ||
            !api.cancelSamples || !api.releaseSamples) return MMS_E_UNSUPPORTED;
        return evaluation_detail::Read(out,[&](auto& value) { return api.sampleCapabilities(api.context,&value); },
            [](const auto& value) {
                return value.maximumBytes && value.maxWorkspaceBytes && value.maxSamples && value.maxJobsPerClient &&
                    value.channels && value.stage && value.physicsPolicies && !value.flags;
            });
    }
    MmsResult RequestSamples(const MmsSampleTimeV1* times,std::uint32_t count,std::uint64_t requestId,
                             EvaluationSampleJob& out,EvaluationSampleOptions options={}) const noexcept {
        if(!*this) return MMS_E_NOT_READY;
        if(out) return MMS_E_BUSY;
        if(!times || !count || !requestId) return MMS_E_ARGUMENT;
        MmsSampleCapsV1 caps{};
        auto result=SampleCapabilities(caps);
        if(result!=MMS_OK) return result;
        const auto policy=options.physicsPolicy;
        if(!(caps.channels&MMS_EVALUATION_SCENE_SKELETON) || caps.stage!=MMS_SAMPLE_STAGE_ANIMATION ||
            !(caps.physicsPolicies&policy) || (policy&(policy-1))) return MMS_E_UNSUPPORTED;
        if(count>caps.maxSamples) return MMS_E_MEMORY;
        if(options.maximumBytes>caps.maximumBytes || options.maxWorkspaceBytes>caps.maxWorkspaceBytes) return MMS_E_ARGUMENT;
        MmsEvaluationSceneInfoV1 info{};
        result=Info(info);
        if(result!=MMS_OK) return result;
        const MmsSampleRequestV1 query{evaluation_detail::Header<MmsSampleRequestV1>(),lease_.handle,info.hostRevision,
            requestId,{times,count,sizeof(MmsSampleTimeV1),1},options.maximumBytes,options.maxWorkspaceBytes,
            MMS_EVALUATION_SCENE_SKELETON,MMS_SAMPLE_STAGE_ANIMATION,policy,0};
        MmsHandle candidate=0;
        result=evaluation_detail::Call([&] { return lease_.api.requestSamples(lease_.api.context,&query,&candidate); });
        if(result!=MMS_OK) return result;
        if(!candidate || candidate==lease_.handle) return MMS_E_FAILED;
        out.api_=lease_.api;
        out.handle_=candidate;
        out.source_=lease_.handle;
        out.signedEvaluate_=lease_.signedEvaluate;
        out.requestId_=requestId;
        out.captureId_=info.captureId;
        out.revision_=info.hostRevision;
        out.count_=count;
        out.policy_=policy;
        return MMS_OK;
    }
    MmsResult Retain(EvaluationSceneSource& out) const noexcept { return lease_.Retain(out.lease_); }
    MmsResult Release() noexcept { return lease_.Release(); }
    MmsHandle detach() noexcept { return lease_.Detach(); }
};

class EvaluationServices {
    MmsEvaluationApiV1 api_{};
    bool ready_=false;
public:
    EvaluationServices() noexcept=default;
    static MmsResult Query(const MmsHostV1& host,EvaluationServices& out) noexcept {
        return evaluation_detail::Call([&]() -> MmsResult {
            MmsEvaluationApiV1 table{};
            const auto result=evaluation_detail::QueryUnified(host,table);
            if(result!=MMS_OK) return result;
            if(!evaluation_detail::Complete(table)) return MMS_E_UNSUPPORTED;
            EvaluationServices candidate;candidate.api_=table;candidate.ready_=true;out=candidate;return MMS_OK;
        });
    }
    bool ready() const noexcept { return ready_; }
    const MmsEvaluationApiV1& api() const noexcept { return api_; }
    MmsResult Capabilities(MmsEvaluationSceneCapsV1& out) const noexcept {
        if(!ready_) return MMS_E_NOT_READY;
        return evaluation_detail::Read(out,[&](auto& value) { return api_.getSceneCapabilities(api_.context,&value); },evaluation_detail::Capabilities);
    }
    MmsResult Capture(EvaluationSceneSource& out,std::uint64_t maxRetainedBytes=0) const noexcept {
        if(!ready_) return MMS_E_NOT_READY;
        if(out) return MMS_E_BUSY;
        const MmsEvaluationSceneQueryV1 query{evaluation_detail::Header<MmsEvaluationSceneQueryV1>(),maxRetainedBytes,0,0};
        MmsHandle candidate=0;
        const auto result=evaluation_detail::Call([&] { return api_.createSceneSource(api_.context,&query,&candidate); });
        if(result!=MMS_OK) return result;
        if(!candidate) return MMS_E_FAILED;
        out.lease_.Adopt(api_,candidate);return MMS_OK;
    }
};

namespace evaluation_detail {
inline bool CompleteMesh(const MmsEvaluationApiV1& api) noexcept {
    return Complete(api) && api.getMeshCapabilities && api.createMeshSceneSource && api.describeMesh &&
        api.readMeshIndices && api.readMeshMaterials && api.readMeshBindVertices && api.readMeshVertices;
}
inline bool MeshCaps(const MmsEvaluationMeshCapsV1& caps) noexcept {
    constexpr std::uint32_t known=MMS_EVALUATION_MESH_TOPOLOGY|MMS_EVALUATION_MESH_CPU_VERTICES;
    return !(caps.flags&~known) && caps.maxItemsPerRead && !caps.reserved[0] && !caps.reserved[1];
}
inline bool MeshInfo(const MmsEvaluationMeshInfoV1& info) noexcept {
    constexpr std::uint32_t known=MMS_EVALUATION_MESH_TOPOLOGY|MMS_EVALUATION_MESH_CPU_VERTICES;
    return Object(info.object) && !(info.flags&~known) && !info.reserved &&
        info.additionalUvCount<=4 && info.indexCount%3==0;
}
inline bool MeshMaterial(const MmsEvaluationMeshMaterialV1& value) noexcept {
    return !value.reserved[0] && !value.reserved[1] && value.firstIndex%3==0 &&
        value.indexCount%3==0 && value.indexCount<=UINT32_MAX-value.firstIndex;
}
inline bool MeshVertex(const MmsEvaluationMeshVertexV1& value) noexcept {
    if(value.reserved[0] || value.reserved[1]) return false;
    for(float n:value.position) if(!std::isfinite(n)) return false;
    for(float n:value.normal) if(!std::isfinite(n)) return false;
    for(float n:value.uv) if(!std::isfinite(n)) return false;
    for(float n:value.additionalUv) if(!std::isfinite(n)) return false;
    return true;
}
inline MmsResult MeshCapabilities(const MmsEvaluationApiV1& api,MmsEvaluationMeshCapsV1& out) noexcept {
    return Read(out,[&](auto& value){return api.getMeshCapabilities(api.context,&value);},MeshCaps);
}
template<class T,class ReadFunction,class Validate>
MmsResult MeshBatch(const MmsEvaluationApiV1& api,std::uint32_t count,
    std::vector<T>& out,ReadFunction&& read,Validate&& valid) noexcept {
    return Call([&]() -> MmsResult {
        MmsEvaluationMeshCapsV1 caps{};
        const auto capResult=MeshCapabilities(api,caps);
        if(capResult!=MMS_OK) return capResult;
        if(count>caps.maxItemsPerRead) return MMS_E_ARGUMENT;
        std::vector<T> candidate(count);
        const auto result=read(count ? candidate.data() : nullptr);
        if(result!=MMS_OK) return result;
        for(const auto& value:candidate) {
            if constexpr(!std::is_same_v<T,std::uint32_t>)
                if(!ValueHeader(value)) return MMS_E_VERSION;
            if(!valid(value)) return MMS_E_FAILED;
        }
        out.swap(candidate);return MMS_OK;
    });
}
} // namespace evaluation_detail

class EvaluationMeshSource;
class EvaluationMeshServices;
class EvaluationMeshFrame {
    evaluation_detail::Lease lease_;
    friend class EvaluationMeshSource;
public:
    EvaluationMeshFrame() noexcept=default;
    EvaluationMeshFrame(const EvaluationMeshFrame&)=delete;
    EvaluationMeshFrame& operator=(const EvaluationMeshFrame&)=delete;
    EvaluationMeshFrame(EvaluationMeshFrame&&) noexcept=default;
    EvaluationMeshFrame& operator=(EvaluationMeshFrame&&)=delete;
    explicit operator bool() const noexcept {return lease_.handle!=0;}
    MmsHandle get() const noexcept {return lease_.handle;}
    const MmsEvaluationApiV1& api() const noexcept {return lease_.api;}
    MmsResult Info(MmsEvaluationFrameInfoV1& out) const noexcept {
        if(!*this)return MMS_E_NOT_READY;
        return evaluation_detail::Read(out,[&](auto& value){return lease_.api.describeFrame(lease_.api.context,get(),&value);},
            [&](const auto& value) { return evaluation_detail::FrameInfo(value,lease_.signedEvaluate != nullptr); });
    }
    MmsResult ModelAt(std::uint32_t index,MmsEvaluationSceneModelV1& out) const noexcept {
        if(!*this)return MMS_E_NOT_READY;
        return evaluation_detail::Read(out,[&](auto& value){return lease_.api.frameModelAt(lease_.api.context,get(),index,&value);},
            [](const auto& value){return evaluation_detail::Model(value,true);});
    }
    MmsResult ReadBonePose(std::uint32_t model,std::uint32_t bone,MmsEvaluationScenePoseV1& out) const noexcept {
        if(!*this)return MMS_E_NOT_READY;
        return evaluation_detail::Read(out,[&](auto& value){return lease_.api.readBonePose(lease_.api.context,get(),model,bone,&value);},evaluation_detail::Pose);
    }
    MmsResult ReadBonePoses(std::uint32_t model,std::uint32_t first,std::uint32_t count,std::vector<MmsEvaluationScenePoseV1>& out) const noexcept {
        if(!*this)return MMS_E_NOT_READY;
        if(!lease_.api.readBonePoses)return MMS_E_UNSUPPORTED;
        return evaluation_detail::Call([&]()->MmsResult{
            std::vector<MmsEvaluationScenePoseV1> buffer(count);
            const auto result=lease_.api.readBonePoses(lease_.api.context,get(),model,first,count,buffer.data());
            if(result!=MMS_OK)return result;
            for(const auto& item:buffer) if(!evaluation_detail::ValueHeader(item) || !evaluation_detail::Pose(item)) return MMS_E_FAILED;
            out=std::move(buffer);
            return MMS_OK;
        });
    }
    MmsResult QueryData(std::uint32_t objectIndex,MmsString dataId,void* outStruct,std::uint32_t outSize) const noexcept {
        if(!*this)return MMS_E_NOT_READY;
        if(!lease_.api.queryData)return MMS_E_UNSUPPORTED;
        return lease_.api.queryData(lease_.api.context,get(),objectIndex,dataId,outStruct,outSize);
    }
    MmsResult ReadVertices(std::uint32_t model,std::uint32_t first,std::uint32_t count,
        std::vector<MmsEvaluationMeshVertexV1>& out) const noexcept {
        if(!*this)return MMS_E_NOT_READY;
        return evaluation_detail::MeshBatch(lease_.api,count,out,[&](auto* data){return lease_.api.readMeshVertices(lease_.api.context,get(),model,first,count,data);},evaluation_detail::MeshVertex);
    }
    MmsResult Retain(EvaluationMeshFrame& out) const noexcept { return lease_.Retain(out.lease_); }
    MmsResult Release() noexcept { return lease_.Release(); }
    MmsHandle detach() noexcept { return lease_.Detach(); }
};

class EvaluationMeshSource {
    evaluation_detail::Lease lease_;
    friend class EvaluationMeshServices;
    friend class EvaluationMaterialServices;
    friend class EvaluationReferenceServices;
    friend class EvaluationSignedSceneServices;
public:
    EvaluationMeshSource() noexcept=default;
    EvaluationMeshSource(const EvaluationMeshSource&)=delete;
    EvaluationMeshSource& operator=(const EvaluationMeshSource&)=delete;
    EvaluationMeshSource(EvaluationMeshSource&&) noexcept=default;
    EvaluationMeshSource& operator=(EvaluationMeshSource&&)=delete;
    explicit operator bool() const noexcept {return lease_.handle!=0;}
    MmsHandle get() const noexcept {return lease_.handle;}
    const MmsEvaluationApiV1& api() const noexcept {return lease_.api;}
    MmsResult Info(MmsEvaluationSceneInfoV1& out) const noexcept {
        if(!*this)return MMS_E_NOT_READY;
        return evaluation_detail::Read(out,[&](auto& value){return lease_.api.describeSceneSource(lease_.api.context,get(),&value);},evaluation_detail::SourceInfo);
    }
    MmsResult ModelAt(std::uint32_t index,MmsEvaluationSceneModelV1& out) const noexcept {
        if(!*this)return MMS_E_NOT_READY;
        return evaluation_detail::Read(out,[&](auto& value){return lease_.api.sceneModelAt(lease_.api.context,get(),index,&value);},
            [](const auto& value){return evaluation_detail::Model(value,false);});
    }
    MmsResult BoneAt(std::uint32_t model,std::uint32_t index,MmsEvaluationSceneBoneV1& out) const noexcept {
        if(!*this)return MMS_E_NOT_READY;
        return evaluation_detail::Read(out,[&](auto& value){return lease_.api.sceneBoneAt(lease_.api.context,get(),model,index,&value);},
            [index](const auto& value){return evaluation_detail::Id(value.bone)&&value.index==index&&!value.reserved;});
    }
    MmsResult MeshInfo(std::uint32_t model,MmsEvaluationMeshInfoV1& out) const noexcept {
        if(!*this)return MMS_E_NOT_READY;
        return evaluation_detail::Read(out,[&](auto& value){return lease_.api.describeMesh(lease_.api.context,get(),model,&value);},evaluation_detail::MeshInfo);
    }
    MmsResult ReadIndices(std::uint32_t model,std::uint32_t first,std::uint32_t count,std::vector<std::uint32_t>& out) const noexcept {
        if(!*this)return MMS_E_NOT_READY;
        return evaluation_detail::MeshBatch(lease_.api,count,out,[&](auto* data){return lease_.api.readMeshIndices(lease_.api.context,get(),model,first,count,data);},[](auto){return true;});
    }
    MmsResult ReadMaterials(std::uint32_t model,std::uint32_t first,std::uint32_t count,std::vector<MmsEvaluationMeshMaterialV1>& out) const noexcept {
        if(!*this)return MMS_E_NOT_READY;
        return evaluation_detail::MeshBatch(lease_.api,count,out,[&](auto* data){return lease_.api.readMeshMaterials(lease_.api.context,get(),model,first,count,data);},evaluation_detail::MeshMaterial);
    }
    MmsResult ReadBindVertices(std::uint32_t model,std::uint32_t first,std::uint32_t count,std::vector<MmsEvaluationMeshVertexV1>& out) const noexcept {
        if(!*this)return MMS_E_NOT_READY;
        return evaluation_detail::MeshBatch(lease_.api,count,out,[&](auto* data){return lease_.api.readMeshBindVertices(lease_.api.context,get(),model,first,count,data);},evaluation_detail::MeshVertex);
    }
    MmsResult Evaluate(MmsTime time,EvaluationMeshFrame& out,EvaluationFrameOptions options={}) const noexcept {
        if(!*this)return MMS_E_NOT_READY;
        if(out)return MMS_E_BUSY;
        const MmsEvaluationFrameQueryV1 query{evaluation_detail::Header<MmsEvaluationFrameQueryV1>(),get(),time,options.maxRetainedBytes,options.maxWorkspaceBytes,0,0};
        MmsHandle candidate=0;
        const auto result=lease_.Evaluate(query,candidate);
        if(result!=MMS_OK)return result;
        if(!candidate || candidate==get())return MMS_E_FAILED;
        out.lease_.Adopt(lease_.api,candidate,lease_.signedEvaluate);return MMS_OK;
    }
    MmsResult Retain(EvaluationMeshSource& out) const noexcept { return lease_.Retain(out.lease_); }
    MmsResult Release() noexcept { return lease_.Release(); }
    MmsHandle detach() noexcept { return lease_.Detach(); }
};

class EvaluationMeshServices {
    MmsEvaluationApiV1 api_{};
    bool ready_=false;
public:
    EvaluationMeshServices() noexcept=default;
    static MmsResult Query(const MmsHostV1& host,EvaluationMeshServices& out) noexcept {
        return evaluation_detail::Call([&]() -> MmsResult {
            MmsEvaluationApiV1 table{};
            const auto result=evaluation_detail::QueryUnified(host,table);
            if(result!=MMS_OK)return result;
            if(!evaluation_detail::CompleteMesh(table))return MMS_E_UNSUPPORTED;
            EvaluationMeshServices candidate;candidate.api_=table;candidate.ready_=true;out=candidate;return MMS_OK;
        });
    }
    bool ready() const noexcept {return ready_;}
    const MmsEvaluationApiV1& api() const noexcept {return api_;}
    MmsResult Capabilities(MmsEvaluationMeshCapsV1& out) const noexcept {
        if(!ready_)return MMS_E_NOT_READY;return evaluation_detail::MeshCapabilities(api_,out);
    }
    MmsResult Capture(EvaluationMeshSource& out,std::uint64_t maxRetainedBytes=0) const noexcept {
        if(!ready_)return MMS_E_NOT_READY;if(out)return MMS_E_BUSY;
        const MmsEvaluationSceneQueryV1 query{evaluation_detail::Header<MmsEvaluationSceneQueryV1>(),maxRetainedBytes,0,0};
        MmsHandle candidate=0;
        const auto result=evaluation_detail::Call([&]{return api_.createMeshSceneSource(api_.context,&query,&candidate);});
        if(result!=MMS_OK)return result;if(!candidate)return MMS_E_FAILED;
        out.lease_.Adopt(api_,candidate);return MMS_OK;
    }
};

namespace evaluation_detail {
inline bool CompleteMaterial(const MmsEvaluationApiV1& api) noexcept {
    return CompleteMesh(api) && api.getMaterialCapabilities && api.createMaterialSceneSource && api.materialAt && api.readFrameMaterials;
}
inline bool MaterialCaps(const MmsEvaluationMaterialCapsV1& value) noexcept {
    constexpr std::uint32_t known=MMS_EVALUATION_MATERIAL_CAP_CPU_VALUES|MMS_EVALUATION_MATERIAL_CAP_PMD|MMS_EVALUATION_MATERIAL_CAP_PMX;
    return !(value.flags&~known) && value.maxItemsPerRead && !value.reserved[0] && !value.reserved[1];
}
inline bool MaterialResult(const MmsEvaluationMaterialV1& value,std::uint32_t index) noexcept {
    if(!Id(value.material) || value.index!=index || value.reserved[0] || value.reserved[1] ||
       (value.flags!=MMS_EVALUATION_MATERIAL_FORMAT_PMD && value.flags!=MMS_EVALUATION_MATERIAL_FORMAT_PMX)) return false;
    for(float v:value.nativeDiffuse)if(!std::isfinite(v))return false;
    for(float v:value.diffuseMirrorAndAlpha)if(!std::isfinite(v))return false;
    for(float v:value.specular)if(!std::isfinite(v))return false;
    for(float v:value.ambient)if(!std::isfinite(v))return false;
    if(!std::isfinite(value.specularPower)||!std::isfinite(value.edgeSize))return false;
    for(float v:value.edgeColor)if(!std::isfinite(v))return false;
    for(float v:value.textureAdd)if(!std::isfinite(v))return false;
    for(float v:value.textureMultiply)if(!std::isfinite(v))return false;
    for(float v:value.sphereAdd)if(!std::isfinite(v))return false;
    for(float v:value.sphereMultiply)if(!std::isfinite(v))return false;
    for(float v:value.toonAdd)if(!std::isfinite(v))return false;
    for(float v:value.toonMultiply)if(!std::isfinite(v))return false;
    return true;
}
inline MmsResult MaterialCapabilities(const MmsEvaluationApiV1& api,MmsEvaluationMaterialCapsV1& out) noexcept {
    return Read(out,[&](auto& value){return api.getMaterialCapabilities(api.context,&value);},MaterialCaps);
}
}

class EvaluationMaterialSource;
class EvaluationMaterialFrame {
    EvaluationMeshFrame mesh_;
    friend class EvaluationMaterialSource;
public:
    EvaluationMaterialFrame() noexcept=default;
    EvaluationMaterialFrame(const EvaluationMaterialFrame&)=delete;
    EvaluationMaterialFrame& operator=(const EvaluationMaterialFrame&)=delete;
    EvaluationMaterialFrame(EvaluationMaterialFrame&&) noexcept=default;
    EvaluationMaterialFrame& operator=(EvaluationMaterialFrame&&)=delete;
    explicit operator bool() const noexcept {return bool(mesh_);}
    MmsHandle get() const noexcept {return mesh_.get();}
    const EvaluationMeshFrame& Mesh() const noexcept {return mesh_;}
    const MmsEvaluationApiV1& api() const noexcept {return mesh_.api();}
    MmsResult ReadMaterials(std::uint32_t model,std::uint32_t first,std::uint32_t count,
        std::vector<MmsEvaluationMaterialV1>& out) const noexcept {
        if(!*this)return MMS_E_NOT_READY;
        return evaluation_detail::Call([&]() -> MmsResult {
            MmsEvaluationMaterialCapsV1 caps{};const auto status=evaluation_detail::MaterialCapabilities(api(),caps);
            if(status!=MMS_OK)return status;
            if(count>caps.maxItemsPerRead || count>UINT32_MAX-first)return MMS_E_ARGUMENT;
            std::vector<MmsEvaluationMaterialV1> values(count);
            const auto result=api().readFrameMaterials(api().context,get(),model,first,count,count?values.data():nullptr);
            if(result!=MMS_OK)return result;
            for(std::uint32_t i=0;i<count;++i){
                if(!evaluation_detail::ValueHeader(values[i]))return MMS_E_VERSION;
                if(!evaluation_detail::MaterialResult(values[i],first+i))return MMS_E_FAILED;
            }
            out.swap(values);return MMS_OK;
        });
    }
    MmsResult Retain(EvaluationMaterialFrame& out) const noexcept { return mesh_.Retain(out.mesh_); }
    MmsResult Release() noexcept { return mesh_.Release(); }
    MmsHandle detach() noexcept { return mesh_.detach(); }
};

class EvaluationMaterialServices;
class EvaluationMaterialSource {
    EvaluationMeshSource mesh_;
    friend class EvaluationMaterialServices;
    friend class EvaluationReferenceServices;
    friend class EvaluationSignedSceneServices;
public:
    EvaluationMaterialSource() noexcept=default;
    EvaluationMaterialSource(const EvaluationMaterialSource&)=delete;
    EvaluationMaterialSource& operator=(const EvaluationMaterialSource&)=delete;
    EvaluationMaterialSource(EvaluationMaterialSource&&) noexcept=default;
    EvaluationMaterialSource& operator=(EvaluationMaterialSource&&)=delete;
    explicit operator bool() const noexcept {return bool(mesh_);}
    MmsHandle get() const noexcept {return mesh_.get();}
    const EvaluationMeshSource& Mesh() const noexcept {return mesh_;}
    const MmsEvaluationApiV1& api() const noexcept {return mesh_.api();}
    MmsResult MaterialAt(std::uint32_t model,std::uint32_t index,MmsEvaluationMaterialIdV1& out) const noexcept {
        if(!*this)return MMS_E_NOT_READY;
        return evaluation_detail::Read(out,[&](auto& value){return api().materialAt(api().context,get(),model,index,&value);},
            [index](const auto& value){return evaluation_detail::Id(value.material)&&value.index==index&&!value.reserved;});
    }
    MmsResult Evaluate(MmsTime time,EvaluationMaterialFrame& out,EvaluationFrameOptions options={}) const noexcept {
        if(!*this)return MMS_E_NOT_READY;if(out)return MMS_E_BUSY;
        return mesh_.Evaluate(time,out.mesh_,options);
    }
    MmsResult Retain(EvaluationMaterialSource& out) const noexcept { return mesh_.Retain(out.mesh_); }
    MmsResult Release() noexcept { return mesh_.Release(); }
    MmsHandle detach() noexcept { return mesh_.detach(); }
};

class EvaluationMaterialServices {
    MmsEvaluationApiV1 api_{};
    bool ready_=false;
public:
    EvaluationMaterialServices() noexcept=default;
    static MmsResult Query(const MmsHostV1& host,EvaluationMaterialServices& out) noexcept {
        return evaluation_detail::Call([&]() -> MmsResult {
            MmsEvaluationApiV1 table{};
            const auto result=evaluation_detail::QueryUnified(host,table);
            if(result!=MMS_OK)return result;
            if(!evaluation_detail::CompleteMaterial(table))return MMS_E_UNSUPPORTED;
            EvaluationMaterialServices candidate;candidate.api_=table;candidate.ready_=true;out=candidate;return MMS_OK;
        });
    }
    bool ready() const noexcept {return ready_;}
    const MmsEvaluationApiV1& api() const noexcept {return api_;}
    MmsResult Capabilities(MmsEvaluationMaterialCapsV1& out) const noexcept {
        if(!ready_)return MMS_E_NOT_READY;return evaluation_detail::MaterialCapabilities(api_,out);
    }
    MmsResult Capture(EvaluationMaterialSource& out,std::uint64_t maxRetainedBytes=0) const noexcept {
        if(!ready_)return MMS_E_NOT_READY;if(out)return MMS_E_BUSY;
        const MmsEvaluationSceneQueryV1 query{evaluation_detail::Header<MmsEvaluationSceneQueryV1>(),maxRetainedBytes,0,0};
        MmsHandle candidate=0;const auto result=evaluation_detail::Call([&]{return api_.createMaterialSceneSource(api_.context,&query,&candidate);});
        if(result!=MMS_OK)return result;if(!candidate)return MMS_E_FAILED;
        out.mesh_.lease_.Adopt(api_,candidate);return MMS_OK;
    }
};

namespace evaluation_detail {
inline bool CompleteReference(const MmsEvaluationApiV1& api) noexcept {
    return CompleteMaterial(api) && api.getReferenceCapabilities && api.createReferenceSceneSource &&
        api.readMaterialReferences && api.readToonTable;
}
template<std::size_t N> bool Terminated(const uint16_t (&text)[N]) noexcept {
    for(auto value:text) if(!value)return true;
    return false;
}
}

class EvaluationReferenceServices;
class EvaluationReferenceSource {
    EvaluationMaterialSource material_;
    friend class EvaluationReferenceServices;
    friend class EvaluationSignedSceneServices;
public:
    EvaluationReferenceSource() noexcept=default;
    EvaluationReferenceSource(const EvaluationReferenceSource&)=delete;
    EvaluationReferenceSource& operator=(const EvaluationReferenceSource&)=delete;
    EvaluationReferenceSource(EvaluationReferenceSource&&) noexcept=default;
    EvaluationReferenceSource& operator=(EvaluationReferenceSource&&)=delete;
    explicit operator bool() const noexcept {return bool(material_);}
    MmsHandle get() const noexcept {return material_.get();}
    const EvaluationMaterialSource& Material() const noexcept {return material_;}
    const MmsEvaluationApiV1& api() const noexcept {return material_.api();}
    MmsResult ReadMaterialReferences(std::uint32_t model,std::uint32_t index,MmsEvaluationMaterialReferencesV1& out) const noexcept {
        if(!*this)return MMS_E_NOT_READY;
        return evaluation_detail::Read(out,[&](auto& value){return api().readMaterialReferences(api().context,get(),model,index,&value);},
            [index](const auto& value){return evaluation_detail::Id(value.material) && value.index==index && !value.reserved &&
                (value.flags==MMS_EVALUATION_MATERIAL_FORMAT_PMD || value.flags==MMS_EVALUATION_MATERIAL_FORMAT_PMX) &&
                evaluation_detail::Terminated(value.texturePath) && evaluation_detail::Terminated(value.spherePath) && evaluation_detail::Terminated(value.toonPath);});
    }
    MmsResult ReadToonTable(std::uint32_t model,MmsEvaluationToonTableV1& out) const noexcept {
        if(!*this)return MMS_E_NOT_READY;
        return evaluation_detail::Read(out,[&](auto& value){return api().readToonTable(api().context,get(),model,&value);},
            [](const auto& value){return evaluation_detail::Terminated(value.modelDirectory);});
    }
    MmsResult Retain(EvaluationReferenceSource& out) const noexcept { return material_.Retain(out.material_); }
    MmsResult Release() noexcept { return material_.Release(); }
    MmsHandle detach() noexcept { return material_.detach(); }
};

class EvaluationReferenceServices {
    MmsEvaluationApiV1 api_{};
    bool ready_=false;
public:
    EvaluationReferenceServices() noexcept=default;
    static MmsResult Query(const MmsHostV1& host,EvaluationReferenceServices& out) noexcept {
        return evaluation_detail::Call([&]() -> MmsResult {
            MmsEvaluationApiV1 table{};
            const auto result=evaluation_detail::QueryUnified(host,table);
            if(result!=MMS_OK)return result;
            if(!evaluation_detail::CompleteReference(table))return MMS_E_UNSUPPORTED;
            EvaluationReferenceServices candidate;candidate.api_=table;candidate.ready_=true;out=candidate;return MMS_OK;
        });
    }
    bool ready() const noexcept {return ready_;}
    const MmsEvaluationApiV1& api() const noexcept {return api_;}
    MmsResult Capabilities(MmsEvaluationReferenceCapsV1& out) const noexcept {
        if(!ready_)return MMS_E_NOT_READY;
        return evaluation_detail::Read(out,[&](auto& value){return api_.getReferenceCapabilities(api_.context,&value);},
            [](const auto& value){return !(value.flags&~MMS_EVALUATION_REFERENCE_CAP_RUNTIME_FIELDS)&&!value.reserved;});
    }
    MmsResult Capture(EvaluationReferenceSource& out,std::uint64_t maxRetainedBytes=0) const noexcept {
        if(!ready_)return MMS_E_NOT_READY;if(out)return MMS_E_BUSY;
        const MmsEvaluationSceneQueryV1 query{evaluation_detail::Header<MmsEvaluationSceneQueryV1>(),maxRetainedBytes,0,0};
        MmsHandle candidate=0;const auto result=evaluation_detail::Call([&]{return api_.createReferenceSceneSource(api_.context,&query,&candidate);});
        if(result!=MMS_OK)return result;if(!candidate)return MMS_E_FAILED;
        out.material_.mesh_.lease_.Adopt(api_,candidate);return MMS_OK;
    }
};

class EvaluationSignedSceneServices {
    MmsEvaluationApiV1 api_{};
    MmsResult CaptureHandle(std::uint32_t kind, std::uint64_t limit, MmsHandle& handle) const noexcept {
        if (!ready()) return MMS_E_NOT_READY;
        const MmsEvaluationSignedSceneQueryV1 query{evaluation_detail::Header<MmsEvaluationSignedSceneQueryV1>(),
            limit, kind, 0};
        const auto result = evaluation_detail::Call([&] {
            return api_.createSignedSceneSource(api_.context, &query, &handle);
        });
        return result == MMS_OK && !handle ? MMS_E_FAILED : result;
    }
public:
    static MmsResult Query(const MmsHostV1& host, EvaluationSignedSceneServices& out) noexcept {
        return evaluation_detail::Call([&]() -> MmsResult {
            MmsEvaluationApiV1 table{};
            const auto result = evaluation_detail::QueryUnified(host, table);
            if (result != MMS_OK) return result;
            if (!evaluation_detail::CompleteReference(table) ||
                !table.createSignedSceneSource || !table.evaluateSignedFrame) return MMS_E_UNSUPPORTED;
            out.api_ = table;
            return MMS_OK;
        });
    }
    bool ready() const noexcept { return api_.createSignedSceneSource != nullptr; }
    MmsResult Capture(EvaluationSceneSource& out, std::uint64_t limit = 0) const noexcept {
        if (out) return MMS_E_BUSY;
        MmsHandle handle = 0;
        if (const auto status = CaptureHandle(MMS_EVALUATION_SIGNED_SCENE_SKELETON, limit, handle); status != MMS_OK)
            return status;
        out.lease_.Adopt(api_, handle, api_.evaluateSignedFrame);
        return MMS_OK;
    }
    MmsResult Capture(EvaluationMeshSource& out, std::uint64_t limit = 0) const noexcept {
        if (out) return MMS_E_BUSY;
        MmsHandle handle = 0;
        if (const auto status = CaptureHandle(MMS_EVALUATION_SIGNED_SCENE_MESH, limit, handle); status != MMS_OK)
            return status;
        out.lease_.Adopt(api_, handle, api_.evaluateSignedFrame);
        return MMS_OK;
    }
    MmsResult Capture(EvaluationMaterialSource& out, std::uint64_t limit = 0) const noexcept {
        if (out) return MMS_E_BUSY;
        MmsHandle handle = 0;
        if (const auto status = CaptureHandle(MMS_EVALUATION_SIGNED_SCENE_MATERIALS, limit, handle); status != MMS_OK)
            return status;
        out.mesh_.lease_.Adopt(api_, handle, api_.evaluateSignedFrame);
        return MMS_OK;
    }
    MmsResult Capture(EvaluationReferenceSource& out, std::uint64_t limit = 0) const noexcept {
        if (out) return MMS_E_BUSY;
        MmsHandle handle = 0;
        if (const auto status = CaptureHandle(MMS_EVALUATION_SIGNED_SCENE_REFERENCES, limit, handle); status != MMS_OK)
            return status;
        out.material_.mesh_.lease_.Adopt(api_, handle, api_.evaluateSignedFrame);
        return MMS_OK;
    }
};

namespace evaluation_detail {
inline bool CompleteBoneMotion(const MmsEvaluationApiV1& api) noexcept {
    return CompleteReference(api) && api.createBoneMotionSource && api.describeBoneMotion &&
        api.boneMotionTrackAt && api.readBoneMotionKeys && api.boneMotionIkAt;
}
inline bool BoneMotionKey(const MmsBoneMotionKeyV1& key) noexcept {
    constexpr auto flags=MMS_MOTION_KEY_SELECTED | MMS_MOTION_KEY_NATIVE_CONTROLS |
        MMS_MOTION_KEY_PHYSICS_KNOWN | MMS_MOTION_KEY_PHYSICS_DISABLED;
    if(key.reserved || (key.flags&~flags) ||
       ((key.flags&MMS_MOTION_KEY_PHYSICS_DISABLED) && !(key.flags&MMS_MOTION_KEY_PHYSICS_KNOWN))) return false;
    for(double value:key.position) if(!std::isfinite(value)) return false;
    for(double value:key.rotation) if(!std::isfinite(value)) return false;
    for(double value:key.scale) if(!std::isfinite(value)) return false;
    return true;
}
}

class EvaluationBoneMotionServices;
class EvaluationBoneMotionSource {
    evaluation_detail::Lease lease_;
    friend class EvaluationBoneMotionServices;
public:
    EvaluationBoneMotionSource() noexcept=default;
    EvaluationBoneMotionSource(const EvaluationBoneMotionSource&)=delete;
    EvaluationBoneMotionSource& operator=(const EvaluationBoneMotionSource&)=delete;
    EvaluationBoneMotionSource(EvaluationBoneMotionSource&&) noexcept=default;
    EvaluationBoneMotionSource& operator=(EvaluationBoneMotionSource&&)=delete;
    explicit operator bool() const noexcept { return lease_.handle!=0; }
    MmsHandle get() const noexcept { return lease_.handle; }
    const MmsEvaluationApiV1& api() const noexcept { return lease_.api; }
    MmsResult Info(MmsBoneMotionInfoV1& out) const noexcept {
        if(!*this) return MMS_E_NOT_READY;
        return evaluation_detail::Read(out,[&](auto& value) {
            return lease_.api.describeBoneMotion(lease_.api.context,get(),&value);
        },[](const auto& value) {
            return evaluation_detail::Object(value.object) && value.captureId && value.retainedBytes &&
                !value.reserved && !(value.flags&~MMS_MOTION_ACTIVE_MODEL) &&
                ((value.flags&MMS_MOTION_ACTIVE_MODEL) || !evaluation_detail::Id(value.activeBone));
        });
    }
    MmsResult TrackAt(std::uint32_t index,MmsBoneMotionTrackV1& out) const noexcept {
        if(!*this) return MMS_E_NOT_READY;
        return evaluation_detail::Read(out,[&](auto& value) {
            return lease_.api.boneMotionTrackAt(lease_.api.context,get(),index,&value);
        },[](const auto& value) {
            return evaluation_detail::Id(value.bone) && !value.reserved &&
                !(value.flags&~MMS_MOTION_BONE_SELECTED) && value.keyCount<=UINT32_MAX-value.firstKey;
        });
    }
    MmsResult ReadKeys(std::uint32_t first,std::uint32_t count,std::vector<MmsBoneMotionKeyV1>& out) const noexcept {
        if(!*this) return MMS_E_NOT_READY;
        if(count>MMS_MOTION_MAX_KEYS_PER_READ || count>UINT32_MAX-first) return MMS_E_ARGUMENT;
        return evaluation_detail::Call([&]() -> MmsResult {
            std::vector<MmsBoneMotionKeyV1> candidate(count);
            const auto result=lease_.api.readBoneMotionKeys(lease_.api.context,get(),first,count,count ? candidate.data() : nullptr);
            if(result!=MMS_OK) return result;
            for(const auto& key:candidate) {
                if(!evaluation_detail::ValueHeader(key)) return MMS_E_VERSION;
                if(!evaluation_detail::BoneMotionKey(key)) return MMS_E_FAILED;
            }
            out.swap(candidate);
            return MMS_OK;
        });
    }
    MmsResult IkAt(std::uint32_t index,MmsBoneMotionIkV1& out) const noexcept {
        if(!*this) return MMS_E_NOT_READY;
        return evaluation_detail::Read(out,[&](auto& value) {
            return lease_.api.boneMotionIkAt(lease_.api.context,get(),index,&value);
        },[](const auto& value) { return evaluation_detail::Id(value.bone) && value.enabled<=1 && !value.reserved; });
    }
    MmsResult Retain(EvaluationBoneMotionSource& out) const noexcept { return lease_.Retain(out.lease_); }
    MmsResult Release() noexcept { return lease_.Release(); }
    MmsHandle detach() noexcept { return lease_.Detach(); }
};

class EvaluationBoneMotionServices {
    MmsEvaluationApiV1 api_{};
public:
    static MmsResult Query(const MmsHostV1& host,EvaluationBoneMotionServices& out) noexcept {
        return evaluation_detail::Call([&]() -> MmsResult {
            MmsEvaluationApiV1 table{};
            const auto result=evaluation_detail::QueryUnified(host,table);
            if(result!=MMS_OK) return result;
            if(!evaluation_detail::CompleteBoneMotion(table)) return MMS_E_UNSUPPORTED;
            out.api_=table;
            return MMS_OK;
        });
    }
    bool ready() const noexcept { return api_.createBoneMotionSource!=nullptr; }
    const MmsEvaluationApiV1& api() const noexcept { return api_; }
    MmsResult Capture(EvaluationBoneMotionSource& out,MmsObjectRef object={},
                      std::uint64_t maxRetainedBytes=0) const noexcept {
        if(!ready()) return MMS_E_NOT_READY;
        if(out) return MMS_E_BUSY;
        const MmsEvaluationSourceQueryV1 query{evaluation_detail::Header<MmsEvaluationSourceQueryV1>(),object,maxRetainedBytes,0,0};
        MmsHandle handle=0;
        const auto result=evaluation_detail::Call([&] { return api_.createBoneMotionSource(api_.context,&query,&handle); });
        if(result!=MMS_OK) return result;
        if(!handle) return MMS_E_FAILED;
        out.lease_.Adopt(api_,handle);
        return MMS_OK;
    }
};

class EvaluationCameraMotionServices;
class EvaluationCameraMotionSource {
    evaluation_detail::Lease lease_;
    friend class EvaluationCameraMotionServices;
public:
    EvaluationCameraMotionSource() noexcept = default;
    EvaluationCameraMotionSource(EvaluationCameraMotionSource&&) noexcept = default;
    explicit operator bool() const noexcept { return lease_.handle != 0; }
    MmsHandle handle() const noexcept { return lease_.handle; }
    MmsResult Release() noexcept { return lease_.Release(); }
    MmsResult Retain(EvaluationCameraMotionSource& out) const noexcept { return lease_.Retain(out.lease_); }
    MmsResult Describe(MmsCameraMotionInfoV1& out) const noexcept {
        if (!lease_.handle) return MMS_E_NOT_READY;
        return evaluation_detail::Read(out, [&](auto& value) {
            return lease_.api.describeCameraMotion(lease_.api.context, lease_.handle, &value);
        }, [](const auto& value) {
            return value.captureId && value.retainedBytes && value.keyCount && !value.reserved &&
                !(value.flags & ~(MMS_CAMERA_MOTION_ACTIVE_CAMERA | MMS_CAMERA_MOTION_CURVE_OVERRIDE));
        });
    }
    MmsResult ReadKeys(uint32_t first, uint32_t count, std::vector<MmsCameraMotionKeyV1>& out) const noexcept {
        if (!lease_.handle) return MMS_E_NOT_READY;
        if (count > MMS_MOTION_MAX_KEYS_PER_READ) return MMS_E_ARGUMENT;
        return evaluation_detail::Call([&]() -> MmsResult {
            std::vector<MmsCameraMotionKeyV1> result(count);
            const auto status = lease_.api.readCameraMotionKeys(lease_.api.context, lease_.handle, first, count, result.data());
            if (status != MMS_OK) return status;
            int64_t previous = int64_t(INT32_MIN) - 1;
            for (const auto& row : result) {
                if (!evaluation_detail::ValueHeader(row)) return MMS_E_VERSION;
                if (row.frame <= previous || row.orthographic > 1 || !std::isfinite(row.distance) || !std::isfinite(row.fovDegrees) ||
                    (row.flags & ~(MMS_MOTION_KEY_SELECTED | MMS_MOTION_KEY_NATIVE_CONTROLS | MMS_CAMERA_MOTION_KEY_CURVE_OVERRIDE)))
                    return MMS_E_FAILED;
                for (unsigned axis = 0; axis < 3; ++axis)
                    if (!std::isfinite(row.position[axis]) || !std::isfinite(row.rotation[axis])) return MMS_E_FAILED;
                if (!evaluation_detail::CameraParent(row.parentKind, row.parentModel, row.parentBone))
                    return MMS_E_FAILED;
                previous = row.frame;
            }
            out = std::move(result);
            return MMS_OK;
        });
    }
    MmsResult ReplaceRange(int32_t first, int32_t last, const MmsCameraMotionKeyV1* keys, uint64_t count) const noexcept {
        if (!lease_.handle) return MMS_E_NOT_READY;
        if (!lease_.api.replaceSignedCameraMotionRange) return MMS_E_UNSUPPORTED;
        const MmsCameraMotionReplaceV1 edit{evaluation_detail::Header<MmsCameraMotionReplaceV1>(), first, last,
            {keys, count, sizeof(MmsCameraMotionKeyV1), 1}};
        return evaluation_detail::Call([&] {
            return lease_.api.replaceSignedCameraMotionRange(lease_.api.context, lease_.handle, &edit);
        });
    }
    MmsResult ReplaceNegativeCurves(const MmsCameraCurveEditV1* edits, uint64_t count) const noexcept {
        if (!lease_.handle) return MMS_E_NOT_READY;
        if (!lease_.api.replaceNegativeCameraMotionCurves) return MMS_E_UNSUPPORTED;
        const MmsCameraCurveReplaceV1 request{evaluation_detail::Header<MmsCameraCurveReplaceV1>(),
            {edits, count, sizeof(MmsCameraCurveEditV1), 1}};
        return evaluation_detail::Call([&] {
            return lease_.api.replaceNegativeCameraMotionCurves(lease_.api.context, lease_.handle, &request);
        });
    }
    MmsResult ReplacePositiveCurves(const MmsPositiveCameraCurvesV1& request) const noexcept {
        if (!lease_.handle) return MMS_E_NOT_READY;
        if (!lease_.api.replacePositiveCameraMotionCurves) return MMS_E_UNSUPPORTED;
        return evaluation_detail::Call([&] {
            return lease_.api.replacePositiveCameraMotionCurves(lease_.api.context, lease_.handle, &request);
        });
    }
    MmsResult Sample(MmsTime time, MmsCameraMotionSampleV1& out) const noexcept {
        if (!lease_.handle) return MMS_E_NOT_READY;
        if (!lease_.api.sampleCameraMotion) return MMS_E_UNSUPPORTED;
        return evaluation_detail::Read(out, [&](auto& value) {
            return lease_.api.sampleCameraMotion(lease_.api.context, lease_.handle, time, &value);
        }, evaluation_detail::ValidCameraSample);
    }
    MmsResult SampleTransform(MmsTime time, MmsCameraTransformV1& out,
        const EvaluationSceneFrame* frame = nullptr) const noexcept {
        if (!lease_.handle) return MMS_E_NOT_READY;
        if (!lease_.api.sampleCameraTransform) return MMS_E_UNSUPPORTED;
        if (frame && !*frame) return MMS_E_NOT_READY;
        if (frame && frame->api().context != lease_.api.context) return MMS_E_ARGUMENT;
        return evaluation_detail::Read(out, [&](auto& value) {
            return lease_.api.sampleCameraTransform(lease_.api.context, lease_.handle, frame ? frame->get() : 0, time, &value);
        }, [](const auto& value) {
            if (!evaluation_detail::ValueHeader(value.local) || !evaluation_detail::ValidCameraSample(value.local) ||
                value.local.parentKind == MMS_CAMERA_MOTION_PARENT_UNRESOLVED) return false;
            for (double element : value.worldToView) if (!std::isfinite(element)) return false;
            for (double element : value.viewToWorld) if (!std::isfinite(element)) return false;
            return true;
        });
    }
};

class EvaluationCameraMotionServices {
    MmsEvaluationApiV1 api_{};
    bool authored_ = false;
    static MmsResult QueryImpl(const MmsHostV1& host, EvaluationCameraMotionServices& out, bool authored) noexcept {
        return evaluation_detail::Call([&]() -> MmsResult {
            MmsEvaluationApiV1 candidate{};
            const auto status = evaluation_detail::QueryUnified(host, candidate);
            if (status != MMS_OK) return status;
            if (!candidate.retain || !candidate.release || !candidate.createCameraMotionSource ||
                !candidate.describeCameraMotion || !candidate.readCameraMotionKeys ||
                !candidate.replaceSignedCameraMotionRange || !candidate.sampleCameraMotion ||
                !candidate.createCameraSamplingSource || !candidate.replaceNegativeCameraMotionCurves ||
                !candidate.replacePositiveCameraMotionCurves || !candidate.sampleCameraTransform)
                return MMS_E_UNSUPPORTED;
            out.api_ = candidate;
            out.authored_ = authored;
            return MMS_OK;
        });
    }
public:
    static MmsResult Query(const MmsHostV1& host, EvaluationCameraMotionServices& out) noexcept {
        return QueryImpl(host, out, false);
    }
    static MmsResult QueryWritable(const MmsHostV1& host, EvaluationCameraMotionServices& out) noexcept {
        return QueryImpl(host, out, false);
    }
    static MmsResult QuerySampling(const MmsHostV1& host, EvaluationCameraMotionServices& out) noexcept {
        return QueryImpl(host, out, false);
    }
    static MmsResult QueryAuthoredSampling(const MmsHostV1& host, EvaluationCameraMotionServices& out) noexcept {
        return QueryImpl(host, out, true);
    }
    static MmsResult QueryAuthoredEditing(const MmsHostV1& host, EvaluationCameraMotionServices& out) noexcept {
        return QueryImpl(host, out, true);
    }
    static MmsResult QueryPositiveCurveEditing(const MmsHostV1& host, EvaluationCameraMotionServices& out) noexcept {
        return QueryImpl(host, out, true);
    }
    static MmsResult QueryTransform(const MmsHostV1& host, EvaluationCameraMotionServices& out) noexcept {
        return QueryImpl(host, out, true);
    }
    bool ready() const noexcept { return api_.createCameraMotionSource != nullptr; }
    MmsResult Capture(EvaluationCameraMotionSource& out, uint64_t maxRetainedBytes = 0) const noexcept {
        if (!ready()) return MMS_E_NOT_READY;
        if (out) return MMS_E_BUSY;
        const MmsEvaluationSceneQueryV1 query{evaluation_detail::Header<MmsEvaluationSceneQueryV1>(), maxRetainedBytes, 0, 0};
        const auto create = authored_ ? api_.createCameraSamplingSource : api_.createCameraMotionSource;
        MmsHandle handle = 0;
        const auto result = evaluation_detail::Call([&] { return create(api_.context, &query, &handle); });
        if (result != MMS_OK) return result;
        if (!handle) return MMS_E_FAILED;
        out.lease_.Adopt(api_, handle);
        return MMS_OK;
    }
};

namespace evaluation_detail {
inline bool ValidEnvironmentValue(const MmsEnvironmentLightV1& light) noexcept {
    for (float value : light.direction) if (!std::isfinite(value)) return false;
    for (float value : light.color) if (!std::isfinite(value)) return false;
    return true;
}
inline bool ValidEnvironmentValue(const MmsEnvironmentShadowV1& shadow) noexcept {
    return shadow.mode <= 2 && std::isfinite(shadow.distance);
}
inline bool ValidEnvironmentValue(const MmsEnvironmentGravityV1& gravity) noexcept {
    for (float value : gravity.direction) if (!std::isfinite(value)) return false;
    return gravity.noiseEnabled <= 1 && std::isfinite(gravity.acceleration);
}
}

class EvaluationEnvironmentMotionSource {
    evaluation_detail::Lease lease_;
    friend class EvaluationEnvironmentMotionServices;

    MmsResult SubmitPositiveCurves(uint32_t track, uint32_t flags, const MmsEnvironmentCurveLaneV1* lanes,
        uint64_t count) const noexcept {
        if (!*this) return MMS_E_NOT_READY;
        if (!lease_.api.replacePositiveEnvironmentCurves) return MMS_E_UNSUPPORTED;
        const MmsPositiveEnvironmentCurvesV1 request{evaluation_detail::Header<MmsPositiveEnvironmentCurvesV1>(),
            track, flags, {lanes, count, sizeof(MmsEnvironmentCurveLaneV1), 1}};
        return evaluation_detail::Call([&] {
            return lease_.api.replacePositiveEnvironmentCurves(lease_.api.context, lease_.handle, &request);
        });
    }
public:
    explicit operator bool() const noexcept { return lease_.handle != 0; }
    MmsHandle handle() const noexcept { return lease_.handle; }
    MmsResult Release() noexcept { return lease_.Release(); }
    MmsResult Retain(EvaluationEnvironmentMotionSource& out) const noexcept { return lease_.Retain(out.lease_); }
    MmsResult Describe(MmsEnvironmentMotionInfoV1& out) const noexcept {
        if (!*this) return MMS_E_NOT_READY;
        return evaluation_detail::Read(out, [&](auto& value) {
            return lease_.api.describeEnvironmentMotion(lease_.api.context, lease_.handle, &value);
        }, [](const auto& value) {
            return value.captureId && value.retainedBytes && !(value.authoredTracks & ~7u) &&
                value.keyCounts[0] && value.keyCounts[1] && value.keyCounts[2];
        });
    }
    MmsResult ReadKeys(uint32_t track, uint32_t first, uint32_t count,
        std::vector<MmsEnvironmentMotionKeyV1>& out) const noexcept {
        if (!*this) return MMS_E_NOT_READY;
        if (track > MMS_ENVIRONMENT_GRAVITY || count > MMS_MOTION_MAX_KEYS_PER_READ) return MMS_E_ARGUMENT;
        return evaluation_detail::Call([&]() -> MmsResult {
            std::vector<MmsEnvironmentMotionKeyV1> candidate(count);
            const auto status = lease_.api.readEnvironmentMotionKeys(lease_.api.context, lease_.handle, track, first, count,
                count ? candidate.data() : nullptr);
            if (status != MMS_OK) return status;
            int64_t previous = int64_t(INT32_MIN) - 1;
            for (const auto& key : candidate) {
                if (!evaluation_detail::ValueHeader(key)) return MMS_E_VERSION;
                const bool valid = track == MMS_ENVIRONMENT_LIGHT ? evaluation_detail::ValidEnvironmentValue(key.value.light) :
                    track == MMS_ENVIRONMENT_SHADOW ? evaluation_detail::ValidEnvironmentValue(key.value.shadow) :
                    evaluation_detail::ValidEnvironmentValue(key.value.gravity);
                if (!valid || key.frame <= previous ||
                    (key.flags & ~(MMS_MOTION_KEY_SELECTED | MMS_ENVIRONMENT_KEY_AUTHORED))) return MMS_E_FAILED;
                previous = key.frame;
            }
            out.swap(candidate);
            return MMS_OK;
        });
    }
    MmsResult Sample(MmsTime time, MmsEnvironmentMotionSampleV1& out, uint32_t flags = 0) const noexcept {
        if (!*this) return MMS_E_NOT_READY;
        return evaluation_detail::Read(out, [&](auto& value) {
            return lease_.api.sampleEnvironmentMotion(lease_.api.context, lease_.handle, time, flags, &value);
        }, [](const auto& value) {
            return evaluation_detail::ValidEnvironmentValue(value.light) &&
                evaluation_detail::ValidEnvironmentValue(value.shadow) &&
                evaluation_detail::ValidEnvironmentValue(value.gravity);
        });
    }
    MmsResult ReplaceRange(uint32_t track, int32_t first, int32_t last,
        const std::vector<MmsEnvironmentMotionKeyV1>& keys) const noexcept {
        if (!*this) return MMS_E_NOT_READY;
        if (!lease_.api.replaceEnvironmentMotionRange) return MMS_E_UNSUPPORTED;
        const MmsEnvironmentMotionReplaceV1 edit{evaluation_detail::Header<MmsEnvironmentMotionReplaceV1>(),
            first, last, track, 0, {keys.data(), keys.size(), sizeof(MmsEnvironmentMotionKeyV1), 1}};
        return evaluation_detail::Call([&] { return lease_.api.replaceEnvironmentMotionRange(lease_.api.context, lease_.handle, &edit); });
    }
    MmsResult ReplaceNegativeCurves(uint32_t track, const MmsEnvironmentCurveEditV1* edits,
        uint64_t count) const noexcept {
        if (!*this) return MMS_E_NOT_READY;
        if (!lease_.api.replaceNegativeEnvironmentCurves) return MMS_E_UNSUPPORTED;
        const MmsEnvironmentCurveReplaceV1 request{evaluation_detail::Header<MmsEnvironmentCurveReplaceV1>(),
            track, 0, {edits, count, sizeof(MmsEnvironmentCurveEditV1), 1}};
        return evaluation_detail::Call([&] {
            return lease_.api.replaceNegativeEnvironmentCurves(lease_.api.context, lease_.handle, &request);
        });
    }
    MmsResult ReplacePositiveCurves(uint32_t track, const MmsEnvironmentCurveLaneV1* lanes,
        uint64_t count) const noexcept {
        return SubmitPositiveCurves(track, 0, lanes, count);
    }
    MmsResult RemovePositiveCurves(uint32_t track) const noexcept {
        return SubmitPositiveCurves(track, MMS_ENVIRONMENT_CURVE_REMOVE, nullptr, 0);
    }
    MmsResult DescribeTail(uint32_t track, MmsEnvironmentTailInfoV1& out) const noexcept {
        if (!*this) return MMS_E_NOT_READY;
        if (!lease_.api.describeEnvironmentTail) return MMS_E_UNSUPPORTED;
        if (track > MMS_ENVIRONMENT_GRAVITY) return MMS_E_ARGUMENT;
        return evaluation_detail::Read(out, [&](auto& value) {
            return lease_.api.describeEnvironmentTail(lease_.api.context, lease_.handle, track, &value);
        }, [track](const auto& value) {
            return value.track == track && !value.reserved && value.firstFrame <= 0 &&
                value.mode <= MMS_ENVIRONMENT_CURVE_AUTHORED &&
                (value.firstFrame < 0 || value.mode == MMS_ENVIRONMENT_CURVE_LEGACY);
        });
    }
    MmsResult ReplaceTailCurves(uint32_t track, uint32_t mode, const MmsEnvironmentCurveLaneV1* lanes = nullptr,
        uint64_t count = 0) const noexcept {
        if (!*this) return MMS_E_NOT_READY;
        if (!lease_.api.replaceEnvironmentTailCurves) return MMS_E_UNSUPPORTED;
        const MmsEnvironmentTailEditV1 edit{evaluation_detail::Header<MmsEnvironmentTailEditV1>(),
            track, mode, {lanes, count, sizeof(MmsEnvironmentCurveLaneV1), 1}};
        return evaluation_detail::Call([&] {
            return lease_.api.replaceEnvironmentTailCurves(lease_.api.context, lease_.handle, &edit);
        });
    }
};

class EvaluationEnvironmentMotionServices {
    MmsEvaluationApiV1 api_{};
    static MmsResult QueryImpl(const MmsHostV1& host, EvaluationEnvironmentMotionServices& out) noexcept {
        return evaluation_detail::Call([&]() -> MmsResult {
            MmsEvaluationApiV1 table{};
            const auto status = evaluation_detail::QueryUnified(host, table);
            if (status != MMS_OK) return status;
            if (!table.retain || !table.release || !table.createEnvironmentMotionSource ||
                !table.describeEnvironmentMotion || !table.readEnvironmentMotionKeys ||
                !table.sampleEnvironmentMotion || !table.replaceEnvironmentMotionRange ||
                !table.replaceNegativeEnvironmentCurves || !table.replacePositiveEnvironmentCurves ||
                !table.describeEnvironmentTail || !table.replaceEnvironmentTailCurves)
                return MMS_E_UNSUPPORTED;
            out.api_ = table;
            return MMS_OK;
        });
    }
public:
    static MmsResult Query(const MmsHostV1& host, EvaluationEnvironmentMotionServices& out) noexcept {
        return QueryImpl(host, out);
    }
    static MmsResult QueryWrite(const MmsHostV1& host, EvaluationEnvironmentMotionServices& out) noexcept {
        return QueryImpl(host, out);
    }
    static MmsResult QueryCurveWrite(const MmsHostV1& host, EvaluationEnvironmentMotionServices& out) noexcept {
        return QueryImpl(host, out);
    }
    static MmsResult QueryPositiveCurveWrite(const MmsHostV1& host, EvaluationEnvironmentMotionServices& out) noexcept {
        return QueryImpl(host, out);
    }
    static MmsResult QueryTail(const MmsHostV1& host, EvaluationEnvironmentMotionServices& out) noexcept {
        return QueryImpl(host, out);
    }
    MmsResult Capture(EvaluationEnvironmentMotionSource& out, uint64_t maxRetainedBytes = 0) const noexcept {
        if (!api_.createEnvironmentMotionSource) return MMS_E_NOT_READY;
        if (out) return MMS_E_BUSY;
        const MmsEvaluationSceneQueryV1 query{evaluation_detail::Header<MmsEvaluationSceneQueryV1>(),
            maxRetainedBytes, 0, 0};
        MmsHandle handle = 0;
        const auto status = evaluation_detail::Call([&] { return api_.createEnvironmentMotionSource(api_.context, &query, &handle); });
        if (status != MMS_OK) return status;
        if (!handle) return MMS_E_FAILED;
        out.lease_.Adopt(api_, handle);
        return MMS_OK;
    }
};

namespace evaluation_detail {
inline bool ValidAccessoryPose(const MmsAccessoryMotionPoseV1& pose) noexcept {
    if (pose.visible > 1 || pose.shadowEnabled > 1 || pose.reserved ||
        !std::isfinite(pose.scale) || !std::isfinite(pose.opacity)) return false;
    for (unsigned axis = 0; axis < 3; ++axis)
        if (!std::isfinite(pose.position[axis]) || !std::isfinite(pose.rotation[axis])) return false;
    if (pose.parentKind == MMS_ACCESSORY_MOTION_PARENT_BONE)
        return Object(pose.parentModel) && Id(pose.parentBone);
    return (pose.parentKind == MMS_ACCESSORY_MOTION_PARENT_NONE ||
        pose.parentKind == MMS_ACCESSORY_MOTION_PARENT_UNRESOLVED) &&
        !Id(pose.parentModel.id) && !pose.parentModel.generation && !Id(pose.parentBone);
}
} // namespace evaluation_detail

class EvaluationAccessoryMotionSource {
    evaluation_detail::Lease lease_;
    friend class EvaluationAccessoryMotionServices;
    MmsResult SubmitPositiveCurves(uint32_t flags, const MmsEnvironmentCurveLaneV1* lanes,
        uint64_t laneCount, const MmsCameraCurveParentPointV1* parents, uint64_t parentCount) const noexcept {
        if (!*this) return MMS_E_NOT_READY;
        if (!lease_.api.replacePositiveAccessoryMotionCurves) return MMS_E_UNSUPPORTED;
        if (flags == 0 && (!lanes || laneCount != 10 || !parents || !parentCount ||
            parentCount > MMS_ACCESSORY_CURVE_MAX_POINTS)) return MMS_E_ARGUMENT;
        const MmsPositiveAccessoryCurvesV1 edit{evaluation_detail::Header<MmsPositiveAccessoryCurvesV1>(),
            flags, 0, {lanes, laneCount, sizeof(MmsEnvironmentCurveLaneV1), 1},
            {parents, parentCount, sizeof(MmsCameraCurveParentPointV1), 1}};
        return evaluation_detail::Call([&] { return lease_.api.replacePositiveAccessoryMotionCurves(lease_.api.context, lease_.handle, &edit); });
    }
public:
    EvaluationAccessoryMotionSource() noexcept = default;
    EvaluationAccessoryMotionSource(EvaluationAccessoryMotionSource&&) noexcept = default;
    explicit operator bool() const noexcept { return lease_.handle != 0; }
    MmsHandle handle() const noexcept { return lease_.handle; }
    MmsResult Release() noexcept { return lease_.Release(); }
    MmsResult Retain(EvaluationAccessoryMotionSource& out) const noexcept { return lease_.Retain(out.lease_); }
    MmsResult Describe(MmsAccessoryMotionSourceInfoV1& out) const noexcept {
        if (!*this) return MMS_E_NOT_READY;
        return evaluation_detail::Read(out, [&](auto& value) {
            return lease_.api.describeAccessoryMotion(lease_.api.context, lease_.handle, &value);
        }, [](const auto& value) {
            return evaluation_detail::Object(value.object) && value.captureId && value.retainedBytes &&
                value.keyCount && !value.flags;
        });
    }
    MmsResult ReadKeys(uint32_t first, uint32_t count, std::vector<MmsAccessoryMotionKeyV1>& out) const noexcept {
        if (!*this) return MMS_E_NOT_READY;
        if (count > MMS_MOTION_MAX_KEYS_PER_READ || count > UINT32_MAX - first) return MMS_E_ARGUMENT;
        return evaluation_detail::Call([&]() -> MmsResult {
            std::vector<MmsAccessoryMotionKeyV1> candidate(count);
            const auto status = lease_.api.readAccessoryMotionKeys(lease_.api.context, lease_.handle, first, count,
                count ? candidate.data() : nullptr);
            if (status != MMS_OK) return status;
            int64_t previous = int64_t(INT32_MIN) - 1;
            for (const auto& key : candidate) {
                if (!evaluation_detail::ValueHeader(key) || !evaluation_detail::ValueHeader(key.pose))
                    return MMS_E_VERSION;
                if (key.frame <= previous || (key.flags & ~MMS_MOTION_KEY_SELECTED) ||
                    !evaluation_detail::ValidAccessoryPose(key.pose)) return MMS_E_FAILED;
                previous = key.frame;
            }
            out.swap(candidate);
            return MMS_OK;
        });
    }
    MmsResult Sample(MmsTime time, MmsAccessoryMotionPoseV1& out) const noexcept {
        if (!*this) return MMS_E_NOT_READY;
        return evaluation_detail::Read(out, [&](auto& value) {
            return lease_.api.sampleAccessoryMotion(lease_.api.context, lease_.handle, time, &value);
        }, evaluation_detail::ValidAccessoryPose);
    }
    MmsResult SampleTransform(MmsTime time, MmsAccessoryTransformV1& out,
        const EvaluationSceneFrame* frame = nullptr) const noexcept {
        if (!*this) return MMS_E_NOT_READY;
        if (!lease_.api.sampleAccessoryTransform) return MMS_E_UNSUPPORTED;
        if (frame && !*frame) return MMS_E_NOT_READY;
        if (frame && frame->api().context != lease_.api.context) return MMS_E_ARGUMENT;
        return evaluation_detail::Read(out, [&](auto& value) {
            return lease_.api.sampleAccessoryTransform(lease_.api.context, lease_.handle, frame ? frame->get() : 0, time, &value);
        }, [](const auto& value) {
            if (!evaluation_detail::ValueHeader(value.local) || !evaluation_detail::ValidAccessoryPose(value.local) ||
                value.local.parentKind == MMS_ACCESSORY_MOTION_PARENT_UNRESOLVED) return false;
            for (float element : value.localToWorld) if (!std::isfinite(element)) return false;
            return true;
        });
    }
    MmsResult ReplaceRange(int32_t first, int32_t last, const MmsAccessoryMotionKeyV1* keys,
        uint64_t count) const noexcept {
        if (!*this) return MMS_E_NOT_READY;
        if (!lease_.api.replaceAccessoryMotionRange) return MMS_E_UNSUPPORTED;
        if (first > last || count > MMS_MOTION_MAX_KEYS_PER_WRITE || (count && !keys)) return MMS_E_ARGUMENT;
        bool hasRequiredZero = first > 0 || last < 0;
        int64_t previous = int64_t(first) - 1;
        for (uint64_t index = 0; index < count; ++index) {
            const auto frame = keys[index].frame;
            if (frame <= previous || frame > last) return MMS_E_ARGUMENT;
            hasRequiredZero |= frame == 0;
            previous = frame;
        }
        if (!hasRequiredZero) return MMS_E_ARGUMENT;
        const MmsAccessoryMotionReplaceV1 edit{evaluation_detail::Header<MmsAccessoryMotionReplaceV1>(),
            first, last, {keys, count, sizeof(MmsAccessoryMotionKeyV1), 1}};
        return evaluation_detail::Call([&] { return lease_.api.replaceAccessoryMotionRange(lease_.api.context, lease_.handle, &edit); });
    }
    MmsResult ReplaceNegativeCurves(const MmsAccessoryCurveEditV1* edits, uint64_t count) const noexcept {
        if (!*this) return MMS_E_NOT_READY;
        if (!lease_.api.replaceNegativeAccessoryMotionCurves) return MMS_E_UNSUPPORTED;
        if (!edits || !count || count > MMS_ACCESSORY_CURVE_MAX_EDITS) return MMS_E_ARGUMENT;
        int64_t previous = int64_t(INT32_MIN) - 1;
        for (uint64_t index = 0; index < count; ++index) {
            const auto& edit = edits[index];
            if (edit.frame <= previous || edit.frame >= 0 || edit.mode > MMS_ACCESSORY_CURVE_AUTHORED)
                return MMS_E_ARGUMENT;
            previous = edit.frame;
        }
        const MmsAccessoryCurveReplaceV1 edit{evaluation_detail::Header<MmsAccessoryCurveReplaceV1>(),
            {edits, count, sizeof(MmsAccessoryCurveEditV1), 1}};
        return evaluation_detail::Call([&] { return lease_.api.replaceNegativeAccessoryMotionCurves(lease_.api.context, lease_.handle, &edit); });
    }
    MmsResult ReplacePositiveCurves(const MmsEnvironmentCurveLaneV1* lanes, uint64_t laneCount,
        const MmsCameraCurveParentPointV1* parents, uint64_t parentCount) const noexcept {
        return SubmitPositiveCurves(0, lanes, laneCount, parents, parentCount);
    }
    MmsResult RemovePositiveCurves() const noexcept {
        return SubmitPositiveCurves(MMS_ACCESSORY_POSITIVE_CURVE_REMOVE, nullptr, 0, nullptr, 0);
    }
    MmsResult DescribeTail(MmsAccessoryTailInfoV1& out) const noexcept {
        if (!*this) return MMS_E_NOT_READY;
        if (!lease_.api.describeAccessoryTail) return MMS_E_UNSUPPORTED;
        return evaluation_detail::Read(out, [&](auto& value) {
            return lease_.api.describeAccessoryTail(lease_.api.context, lease_.handle, &value);
        }, [](const auto& value) {
            return value.firstFrame <= 0 && value.mode <= MMS_ACCESSORY_CURVE_AUTHORED &&
                (value.firstFrame < 0 || value.mode == MMS_ACCESSORY_CURVE_LEGACY);
        });
    }
    MmsResult ReplaceTailCurves(uint32_t mode, const MmsEnvironmentCurveLaneV1* lanes = nullptr,
        uint64_t laneCount = 0, const MmsCameraCurveParentPointV1* parents = nullptr,
        uint64_t parentCount = 0) const noexcept {
        if (!*this) return MMS_E_NOT_READY;
        if (!lease_.api.replaceAccessoryTailCurves) return MMS_E_UNSUPPORTED;
        if (mode > MMS_ACCESSORY_CURVE_AUTHORED) return MMS_E_ARGUMENT;
        if (mode == MMS_ACCESSORY_CURVE_AUTHORED) {
            if (!lanes || laneCount != 10 || !parents || !parentCount ||
                parentCount > MMS_ACCESSORY_CURVE_MAX_POINTS) return MMS_E_ARGUMENT;
        } else {
            if (laneCount || parentCount) return MMS_E_ARGUMENT;
            lanes = nullptr;
            parents = nullptr;
        }
        const MmsAccessoryTailEditV1 edit{evaluation_detail::Header<MmsAccessoryTailEditV1>(),
            mode, 0, {lanes, laneCount, sizeof(MmsEnvironmentCurveLaneV1), 1},
            {parents, parentCount, sizeof(MmsCameraCurveParentPointV1), 1}};
        return evaluation_detail::Call([&] {
            return lease_.api.replaceAccessoryTailCurves(lease_.api.context, lease_.handle, &edit);
        });
    }
};

class EvaluationAccessoryMotionServices {
    MmsEvaluationApiV1 api_{};
    static MmsResult QueryImpl(const MmsHostV1& host, EvaluationAccessoryMotionServices& out, uint32_t requiredCaps) noexcept {
        return evaluation_detail::Call([&]() -> MmsResult {
            MmsEvaluationApiV1 table{};
            const auto status = evaluation_detail::QueryUnified(host, table);
            if (status != MMS_OK) return status;
            if (!table.retain || !table.release || !table.getCapabilities ||
                !table.createAccessoryMotionSource || !table.describeAccessoryMotion ||
                !table.readAccessoryMotionKeys || !table.sampleAccessoryMotion ||
                !table.sampleAccessoryTransform || !table.replaceAccessoryMotionRange ||
                !table.replaceNegativeAccessoryMotionCurves || !table.replacePositiveAccessoryMotionCurves ||
                !table.describeAccessoryTail || !table.replaceAccessoryTailCurves)
                return MMS_E_UNSUPPORTED;
            MmsEvaluationCapsV1 capabilities{};
            capabilities.h = evaluation_detail::Header<MmsEvaluationCapsV1>();
            if (const auto result = table.getCapabilities(table.context, &capabilities); result != MMS_OK) return result;
            if (!evaluation_detail::ValueHeader(capabilities)) return MMS_E_VERSION;
            if ((capabilities.flags & requiredCaps) != requiredCaps) return MMS_E_UNSUPPORTED;
            out.api_ = table;
            return MMS_OK;
        });
    }
public:
    static MmsResult Query(const MmsHostV1& host, EvaluationAccessoryMotionServices& out) noexcept {
        return QueryImpl(host, out, MMS_EVALUATION_CAP_ACCESSORY_MOTION);
    }
    static MmsResult QueryTransform(const MmsHostV1& host, EvaluationAccessoryMotionServices& out) noexcept {
        return QueryImpl(host, out, MMS_EVALUATION_CAP_ACCESSORY_MOTION | MMS_EVALUATION_CAP_ACCESSORY_TRANSFORM);
    }
    static MmsResult QueryWrite(const MmsHostV1& host, EvaluationAccessoryMotionServices& out) noexcept {
        return QueryImpl(host, out, MMS_EVALUATION_CAP_ACCESSORY_MOTION | MMS_EVALUATION_CAP_ACCESSORY_TRANSFORM | MMS_EVALUATION_CAP_ACCESSORY_MOTION_WRITE);
    }
    static MmsResult QueryCurveWrite(const MmsHostV1& host, EvaluationAccessoryMotionServices& out) noexcept {
        return QueryImpl(host, out, MMS_EVALUATION_CAP_ACCESSORY_MOTION | MMS_EVALUATION_CAP_ACCESSORY_TRANSFORM | MMS_EVALUATION_CAP_ACCESSORY_MOTION_WRITE | MMS_EVALUATION_CAP_ACCESSORY_CURVE_WRITE);
    }
    static MmsResult QueryPositiveCurveWrite(const MmsHostV1& host, EvaluationAccessoryMotionServices& out) noexcept {
        return QueryImpl(host, out, MMS_EVALUATION_CAP_ACCESSORY_MOTION | MMS_EVALUATION_CAP_ACCESSORY_TRANSFORM | MMS_EVALUATION_CAP_ACCESSORY_MOTION_WRITE | MMS_EVALUATION_CAP_ACCESSORY_CURVE_WRITE | MMS_EVALUATION_CAP_ACCESSORY_POSITIVE_CURVE_WRITE);
    }
    static MmsResult QueryTail(const MmsHostV1& host, EvaluationAccessoryMotionServices& out) noexcept {
        return QueryImpl(host, out, MMS_EVALUATION_CAP_ACCESSORY_MOTION | MMS_EVALUATION_CAP_ACCESSORY_TRANSFORM | MMS_EVALUATION_CAP_ACCESSORY_MOTION_WRITE | MMS_EVALUATION_CAP_ACCESSORY_CURVE_WRITE | MMS_EVALUATION_CAP_ACCESSORY_POSITIVE_CURVE_WRITE | MMS_EVALUATION_CAP_ACCESSORY_TAIL_CURVE_WRITE);
    }
    bool ready() const noexcept { return api_.createAccessoryMotionSource != nullptr; }
    MmsResult Capture(EvaluationAccessoryMotionSource& out, MmsObjectRef object,
        uint64_t maxRetainedBytes = 0) const noexcept {
        if (!ready()) return MMS_E_NOT_READY;
        if (out) return MMS_E_BUSY;
        if (!evaluation_detail::Object(object)) return MMS_E_ARGUMENT;
        const MmsEvaluationSourceQueryV1 query{evaluation_detail::Header<MmsEvaluationSourceQueryV1>(),
            object, maxRetainedBytes, 0, 0};
        MmsHandle handle = 0;
        const auto status = evaluation_detail::Call([&] { return api_.createAccessoryMotionSource(api_.context, &query, &handle); });
        if (status != MMS_OK) return status;
        if (!handle) return MMS_E_FAILED;
        out.lease_.Adopt(api_, handle);
        return MMS_OK;
    }
};
} // namespace mms::sdk
