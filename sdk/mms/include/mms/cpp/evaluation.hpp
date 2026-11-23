#pragma once

// C++17 ownership over mms.scene.evaluate tables and handles.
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
// A wrapper may own only a prefix of the advertised service table. Publish
// the size and version of that local table, preserving its context/callbacks.
template<class T> void NormalizeApiHeader(T& api,std::uint16_t minor) noexcept {
    api.h={static_cast<std::uint32_t>(sizeof(T)),1,minor};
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
inline bool Complete(const MmsEvaluationApiV1_4& api) noexcept {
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
    using EvaluateFrame = decltype(MmsEvaluationApiV1_4::evaluateFrame);
    MmsEvaluationApiV1_4 api{};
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
    void Adopt(const MmsEvaluationApiV1_4& table,MmsHandle value,EvaluateFrame evaluate=nullptr) noexcept {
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
        // A failed C call MUST NOT publish a handle. A nonzero value written
        // despite failure is not safe to adopt or release: it may be arbitrary.
        if(result!=MMS_OK) return result;
        // Retain must issue a distinct handle. Never release a malformed alias
        // here, since that could destroy the original owner's valid handle.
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
public:
    EvaluationSceneFrame() noexcept=default;
    EvaluationSceneFrame(const EvaluationSceneFrame&)=delete;
    EvaluationSceneFrame& operator=(const EvaluationSceneFrame&)=delete;
    EvaluationSceneFrame(EvaluationSceneFrame&&) noexcept=default;
    EvaluationSceneFrame& operator=(EvaluationSceneFrame&&)=delete;
    ~EvaluationSceneFrame() noexcept=default;
    explicit operator bool() const noexcept { return lease_.handle!=0; }
    MmsHandle get() const noexcept { return lease_.handle; }
    const MmsEvaluationApiV1_4& api() const noexcept { return lease_.api; }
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
    MmsResult Retain(EvaluationSceneFrame& out) const noexcept { return lease_.Retain(out.lease_); }
    MmsResult Release() noexcept { return lease_.Release(); }
    // Borrowing get()/api() does not transfer ownership. To transfer it, first
    // copy api(), then detach(), and release through that ORIGINAL table.
    MmsHandle detach() noexcept { return lease_.Detach(); }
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
    const MmsEvaluationApiV1_4& api() const noexcept { return lease_.api; }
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
        if(result!=MMS_OK) return result; // Failed calls cannot transfer ownership.
        if(!candidate || candidate==lease_.handle) return MMS_E_FAILED;
        // No description call or allocation after success: the immutable frame
        // is immediately owned and may outlive this source, not its host context.
        out.lease_.Adopt(lease_.api,candidate,lease_.signedEvaluate); return MMS_OK;
    }
    MmsResult Retain(EvaluationSceneSource& out) const noexcept { return lease_.Retain(out.lease_); }
    MmsResult Release() noexcept { return lease_.Release(); }
    MmsHandle detach() noexcept { return lease_.Detach(); }
};

class EvaluationServices {
    MmsEvaluationApiV1_4 api_{};
    bool ready_=false;
public:
    EvaluationServices() noexcept=default;
    // Negotiate the actual 1.4 table. This records no presumed UI-thread ID;
    // host createSceneSource remains the authority for capture thread rules.
    static MmsResult Query(const MmsHostV1& host,EvaluationServices& out) noexcept {
        if(host.h.size<sizeof(host) || host.h.major!=1) return MMS_E_VERSION;
        if(!host.queryService) return MMS_E_ARGUMENT;
        return evaluation_detail::Call([&]() -> MmsResult {
            MmsEvaluationApiV1_4 table{};
            const auto result=host.queryService(host.context,{"mms.scene.evaluate",18},1,4,static_cast<std::uint32_t>(sizeof(table)),&table);
            if(result!=MMS_OK) return result;
            if(table.h.size<sizeof(table) || table.h.major!=1 || table.h.minor<4) return MMS_E_VERSION;
            if(!evaluation_detail::Complete(table)) return MMS_E_UNSUPPORTED;
            evaluation_detail::NormalizeApiHeader(table,4);
            EvaluationServices candidate;candidate.api_=table;candidate.ready_=true;out=candidate;return MMS_OK;
        });
    }
    bool ready() const noexcept { return ready_; }
    const MmsEvaluationApiV1_4& api() const noexcept { return api_; }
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
        // On error an illegally written nonzero value is not a published C
        // lease. The wrapper cannot safely release or repair a violating host.
        if(result!=MMS_OK) return result;
        if(!candidate) return MMS_E_FAILED;
        out.lease_.Adopt(api_,candidate);return MMS_OK;
    }
};

// Mesh wrappers negotiate 1.5 explicitly. They own the SAME C source and
// frame handles as the 1.4 functions; there is no parallel object registry.
namespace evaluation_detail {
inline MmsEvaluationApiV1_4 Prefix(const MmsEvaluationApiV1_5& api) noexcept {
    MmsEvaluationApiV1_4 result{};
    static_assert(offsetof(MmsEvaluationApiV1_5,getMeshCapabilities)==sizeof(result),"evaluation prefix");
    std::memcpy(&result,&api,sizeof(result));
    NormalizeApiHeader(result,4);
    return result;
}
inline bool CompleteMesh(const MmsEvaluationApiV1_5& api) noexcept {
    return Complete(Prefix(api)) && api.getMeshCapabilities && api.createMeshSceneSource && api.describeMesh &&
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
inline MmsResult MeshCapabilities(const MmsEvaluationApiV1_5& api,MmsEvaluationMeshCapsV1& out) noexcept {
    return Read(out,[&](auto& value){return api.getMeshCapabilities(api.context,&value);},MeshCaps);
}
template<class T,class ReadFunction,class Validate>
MmsResult MeshBatch(const MmsEvaluationApiV1_5& api,std::uint32_t count,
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
    MmsEvaluationApiV1_5 api_{};
    friend class EvaluationMeshSource;
public:
    EvaluationMeshFrame() noexcept=default;
    EvaluationMeshFrame(const EvaluationMeshFrame&)=delete;
    EvaluationMeshFrame& operator=(const EvaluationMeshFrame&)=delete;
    EvaluationMeshFrame(EvaluationMeshFrame&&) noexcept=default;
    EvaluationMeshFrame& operator=(EvaluationMeshFrame&&)=delete;
    explicit operator bool() const noexcept {return lease_.handle!=0;}
    MmsHandle get() const noexcept {return lease_.handle;}
    const MmsEvaluationApiV1_5& api() const noexcept {return api_;}
    MmsResult Info(MmsEvaluationFrameInfoV1& out) const noexcept {
        if(!*this)return MMS_E_NOT_READY;
        return evaluation_detail::Read(out,[&](auto& value){return api_.describeFrame(api_.context,get(),&value);},
            [&](const auto& value) { return evaluation_detail::FrameInfo(value,lease_.signedEvaluate != nullptr); });
    }
    MmsResult ModelAt(std::uint32_t index,MmsEvaluationSceneModelV1& out) const noexcept {
        if(!*this)return MMS_E_NOT_READY;
        return evaluation_detail::Read(out,[&](auto& value){return api_.frameModelAt(api_.context,get(),index,&value);},
            [](const auto& value){return evaluation_detail::Model(value,true);});
    }
    MmsResult ReadBonePose(std::uint32_t model,std::uint32_t bone,MmsEvaluationScenePoseV1& out) const noexcept {
        if(!*this)return MMS_E_NOT_READY;
        return evaluation_detail::Read(out,[&](auto& value){return api_.readBonePose(api_.context,get(),model,bone,&value);},evaluation_detail::Pose);
    }
    MmsResult ReadVertices(std::uint32_t model,std::uint32_t first,std::uint32_t count,
        std::vector<MmsEvaluationMeshVertexV1>& out) const noexcept {
        if(!*this)return MMS_E_NOT_READY;
        return evaluation_detail::MeshBatch(api_,count,out,[&](auto* data){return api_.readMeshVertices(api_.context,get(),model,first,count,data);},evaluation_detail::MeshVertex);
    }
    MmsResult Retain(EvaluationMeshFrame& out) const noexcept {
        const auto result=lease_.Retain(out.lease_);if(result==MMS_OK)out.api_=api_;return result;
    }
    MmsResult Release() noexcept {const auto result=lease_.Release();if(result==MMS_OK)api_={};return result;}
    MmsHandle detach() noexcept {api_={};return lease_.Detach();}
};

class EvaluationMeshSource {
    evaluation_detail::Lease lease_;
    MmsEvaluationApiV1_5 api_{};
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
    const MmsEvaluationApiV1_5& api() const noexcept {return api_;}
    MmsResult Info(MmsEvaluationSceneInfoV1& out) const noexcept {
        if(!*this)return MMS_E_NOT_READY;
        return evaluation_detail::Read(out,[&](auto& value){return api_.describeSceneSource(api_.context,get(),&value);},evaluation_detail::SourceInfo);
    }
    MmsResult ModelAt(std::uint32_t index,MmsEvaluationSceneModelV1& out) const noexcept {
        if(!*this)return MMS_E_NOT_READY;
        return evaluation_detail::Read(out,[&](auto& value){return api_.sceneModelAt(api_.context,get(),index,&value);},
            [](const auto& value){return evaluation_detail::Model(value,false);});
    }
    MmsResult BoneAt(std::uint32_t model,std::uint32_t index,MmsEvaluationSceneBoneV1& out) const noexcept {
        if(!*this)return MMS_E_NOT_READY;
        return evaluation_detail::Read(out,[&](auto& value){return api_.sceneBoneAt(api_.context,get(),model,index,&value);},
            [index](const auto& value){return evaluation_detail::Id(value.bone)&&value.index==index&&!value.reserved;});
    }
    MmsResult MeshInfo(std::uint32_t model,MmsEvaluationMeshInfoV1& out) const noexcept {
        if(!*this)return MMS_E_NOT_READY;
        return evaluation_detail::Read(out,[&](auto& value){return api_.describeMesh(api_.context,get(),model,&value);},evaluation_detail::MeshInfo);
    }
    MmsResult ReadIndices(std::uint32_t model,std::uint32_t first,std::uint32_t count,std::vector<std::uint32_t>& out) const noexcept {
        if(!*this)return MMS_E_NOT_READY;
        return evaluation_detail::MeshBatch(api_,count,out,[&](auto* data){return api_.readMeshIndices(api_.context,get(),model,first,count,data);},[](auto){return true;});
    }
    MmsResult ReadMaterials(std::uint32_t model,std::uint32_t first,std::uint32_t count,std::vector<MmsEvaluationMeshMaterialV1>& out) const noexcept {
        if(!*this)return MMS_E_NOT_READY;
        return evaluation_detail::MeshBatch(api_,count,out,[&](auto* data){return api_.readMeshMaterials(api_.context,get(),model,first,count,data);},evaluation_detail::MeshMaterial);
    }
    MmsResult ReadBindVertices(std::uint32_t model,std::uint32_t first,std::uint32_t count,std::vector<MmsEvaluationMeshVertexV1>& out) const noexcept {
        if(!*this)return MMS_E_NOT_READY;
        return evaluation_detail::MeshBatch(api_,count,out,[&](auto* data){return api_.readMeshBindVertices(api_.context,get(),model,first,count,data);},evaluation_detail::MeshVertex);
    }
    MmsResult Evaluate(MmsTime time,EvaluationMeshFrame& out,EvaluationFrameOptions options={}) const noexcept {
        if(!*this)return MMS_E_NOT_READY;
        if(out)return MMS_E_BUSY;
        const MmsEvaluationFrameQueryV1 query{evaluation_detail::Header<MmsEvaluationFrameQueryV1>(),get(),time,options.maxRetainedBytes,options.maxWorkspaceBytes,0,0};
        MmsHandle candidate=0;
        const auto result=lease_.Evaluate(query,candidate);
        if(result!=MMS_OK)return result;
        if(!candidate || candidate==get())return MMS_E_FAILED;
        out.lease_.Adopt(evaluation_detail::Prefix(api_),candidate,lease_.signedEvaluate);out.api_=api_;return MMS_OK;
    }
    MmsResult Retain(EvaluationMeshSource& out) const noexcept {
        const auto result=lease_.Retain(out.lease_);if(result==MMS_OK)out.api_=api_;return result;
    }
    MmsResult Release() noexcept {const auto result=lease_.Release();if(result==MMS_OK)api_={};return result;}
    MmsHandle detach() noexcept {api_={};return lease_.Detach();}
};

class EvaluationMeshServices {
    MmsEvaluationApiV1_5 api_{};
    bool ready_=false;
public:
    EvaluationMeshServices() noexcept=default;
    static MmsResult Query(const MmsHostV1& host,EvaluationMeshServices& out) noexcept {
        if(host.h.size<sizeof(host)||host.h.major!=1)return MMS_E_VERSION;
        if(!host.queryService)return MMS_E_ARGUMENT;
        return evaluation_detail::Call([&]() -> MmsResult {
            MmsEvaluationApiV1_5 table{};
            const auto result=host.queryService(host.context,{"mms.scene.evaluate",18},1,5,static_cast<std::uint32_t>(sizeof(table)),&table);
            if(result!=MMS_OK)return result;
            if(table.h.size<sizeof(table)||table.h.major!=1||table.h.minor<5)return MMS_E_VERSION;
            if(!evaluation_detail::CompleteMesh(table))return MMS_E_UNSUPPORTED;
            evaluation_detail::NormalizeApiHeader(table,5);
            EvaluationMeshServices candidate;candidate.api_=table;candidate.ready_=true;out=candidate;return MMS_OK;
        });
    }
    bool ready() const noexcept {return ready_;}
    const MmsEvaluationApiV1_5& api() const noexcept {return api_;}
    MmsResult Capabilities(MmsEvaluationMeshCapsV1& out) const noexcept {
        if(!ready_)return MMS_E_NOT_READY;return evaluation_detail::MeshCapabilities(api_,out);
    }
    MmsResult Capture(EvaluationMeshSource& out,std::uint64_t maxRetainedBytes=0) const noexcept {
        if(!ready_)return MMS_E_NOT_READY;if(out)return MMS_E_BUSY;
        const MmsEvaluationSceneQueryV1 query{evaluation_detail::Header<MmsEvaluationSceneQueryV1>(),maxRetainedBytes,0,0};
        MmsHandle candidate=0;
        const auto result=evaluation_detail::Call([&]{return api_.createMeshSceneSource(api_.context,&query,&candidate);});
        if(result!=MMS_OK)return result;if(!candidate)return MMS_E_FAILED;
        out.lease_.Adopt(evaluation_detail::Prefix(api_),candidate);out.api_=api_;return MMS_OK;
    }
};

// Material wrappers negotiate 1.6 explicitly. Query failure preserves the
// output service; callers may separately query EvaluationMeshServices for a
// 1.5 fallback. All objects operate on the same underlying C handles.
namespace evaluation_detail {
inline MmsEvaluationApiV1_5 MeshPrefix(const MmsEvaluationApiV1_6& api) noexcept {
    MmsEvaluationApiV1_5 result{};
    static_assert(offsetof(MmsEvaluationApiV1_6,getMaterialCapabilities)==sizeof(result),"evaluation material prefix");
    std::memcpy(&result,&api,sizeof(result));
    NormalizeApiHeader(result,5);
    return result;
}
inline bool CompleteMaterial(const MmsEvaluationApiV1_6& api) noexcept {
    return CompleteMesh(MeshPrefix(api)) && api.getMaterialCapabilities && api.createMaterialSceneSource && api.materialAt && api.readFrameMaterials;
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
inline MmsResult MaterialCapabilities(const MmsEvaluationApiV1_6& api,MmsEvaluationMaterialCapsV1& out) noexcept {
    return Read(out,[&](auto& value){return api.getMaterialCapabilities(api.context,&value);},MaterialCaps);
}
}

class EvaluationMaterialSource;
class EvaluationMaterialFrame {
    EvaluationMeshFrame mesh_;
    MmsEvaluationApiV1_6 api_{};
    friend class EvaluationMaterialSource;
public:
    EvaluationMaterialFrame() noexcept=default;
    EvaluationMaterialFrame(const EvaluationMaterialFrame&)=delete;
    EvaluationMaterialFrame& operator=(const EvaluationMaterialFrame&)=delete;
    EvaluationMaterialFrame(EvaluationMaterialFrame&&) noexcept=default;
    EvaluationMaterialFrame& operator=(EvaluationMaterialFrame&&)=delete;
    explicit operator bool() const noexcept {return bool(mesh_);}
    MmsHandle get() const noexcept {return mesh_.get();}
    // The borrowed view is the very same handle, valid only as long as this owner.
    const EvaluationMeshFrame& Mesh() const noexcept {return mesh_;}
    const MmsEvaluationApiV1_6& api() const noexcept {return api_;}
    MmsResult ReadMaterials(std::uint32_t model,std::uint32_t first,std::uint32_t count,
        std::vector<MmsEvaluationMaterialV1>& out) const noexcept {
        if(!*this)return MMS_E_NOT_READY;
        return evaluation_detail::Call([&]() -> MmsResult {
            MmsEvaluationMaterialCapsV1 caps{};const auto status=evaluation_detail::MaterialCapabilities(api_,caps);
            if(status!=MMS_OK)return status;
            if(count>caps.maxItemsPerRead || count>UINT32_MAX-first)return MMS_E_ARGUMENT;
            std::vector<MmsEvaluationMaterialV1> values(count);
            const auto result=api_.readFrameMaterials(api_.context,get(),model,first,count,count?values.data():nullptr);
            if(result!=MMS_OK)return result;
            for(std::uint32_t i=0;i<count;++i){
                if(!evaluation_detail::ValueHeader(values[i]))return MMS_E_VERSION;
                if(!evaluation_detail::MaterialResult(values[i],first+i))return MMS_E_FAILED;
            }
            out.swap(values);return MMS_OK;
        });
    }
    MmsResult Retain(EvaluationMaterialFrame& out) const noexcept {
        const auto result=mesh_.Retain(out.mesh_);if(result==MMS_OK)out.api_=api_;return result;
    }
    MmsResult Release() noexcept {const auto result=mesh_.Release();if(result==MMS_OK)api_={};return result;}
    MmsHandle detach() noexcept {api_={};return mesh_.detach();}
};

class EvaluationMaterialServices;
class EvaluationMaterialSource {
    EvaluationMeshSource mesh_;
    MmsEvaluationApiV1_6 api_{};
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
    const MmsEvaluationApiV1_6& api() const noexcept {return api_;}
    MmsResult MaterialAt(std::uint32_t model,std::uint32_t index,MmsEvaluationMaterialIdV1& out) const noexcept {
        if(!*this)return MMS_E_NOT_READY;
        return evaluation_detail::Read(out,[&](auto& value){return api_.materialAt(api_.context,get(),model,index,&value);},
            [index](const auto& value){return evaluation_detail::Id(value.material)&&value.index==index&&!value.reserved;});
    }
    MmsResult Evaluate(MmsTime time,EvaluationMaterialFrame& out,EvaluationFrameOptions options={}) const noexcept {
        if(!*this)return MMS_E_NOT_READY;if(out)return MMS_E_BUSY;
        const auto result=mesh_.Evaluate(time,out.mesh_,options);if(result==MMS_OK)out.api_=api_;return result;
    }
    MmsResult Retain(EvaluationMaterialSource& out) const noexcept {
        const auto result=mesh_.Retain(out.mesh_);if(result==MMS_OK)out.api_=api_;return result;
    }
    MmsResult Release() noexcept {const auto result=mesh_.Release();if(result==MMS_OK)api_={};return result;}
    MmsHandle detach() noexcept {api_={};return mesh_.detach();}
};

class EvaluationMaterialServices {
    MmsEvaluationApiV1_6 api_{};
    bool ready_=false;
public:
    EvaluationMaterialServices() noexcept=default;
    static MmsResult Query(const MmsHostV1& host,EvaluationMaterialServices& out) noexcept {
        if(host.h.size<sizeof(host)||host.h.major!=1)return MMS_E_VERSION;
        if(!host.queryService)return MMS_E_ARGUMENT;
        return evaluation_detail::Call([&]() -> MmsResult {
            MmsEvaluationApiV1_6 table{};
            const auto result=host.queryService(host.context,{"mms.scene.evaluate",18},1,6,static_cast<std::uint32_t>(sizeof(table)),&table);
            if(result!=MMS_OK)return result;
            if(table.h.size<sizeof(table)||table.h.major!=1||table.h.minor<6)return MMS_E_VERSION;
            if(!evaluation_detail::CompleteMaterial(table))return MMS_E_UNSUPPORTED;
            evaluation_detail::NormalizeApiHeader(table,6);
            EvaluationMaterialServices candidate;candidate.api_=table;candidate.ready_=true;out=candidate;return MMS_OK;
        });
    }
    bool ready() const noexcept {return ready_;}
    const MmsEvaluationApiV1_6& api() const noexcept {return api_;}
    MmsResult Capabilities(MmsEvaluationMaterialCapsV1& out) const noexcept {
        if(!ready_)return MMS_E_NOT_READY;return evaluation_detail::MaterialCapabilities(api_,out);
    }
    MmsResult Capture(EvaluationMaterialSource& out,std::uint64_t maxRetainedBytes=0) const noexcept {
        if(!ready_)return MMS_E_NOT_READY;if(out)return MMS_E_BUSY;
        const MmsEvaluationSceneQueryV1 query{evaluation_detail::Header<MmsEvaluationSceneQueryV1>(),maxRetainedBytes,0,0};
        MmsHandle candidate=0;const auto result=evaluation_detail::Call([&]{return api_.createMaterialSceneSource(api_.context,&query,&candidate);});
        if(result!=MMS_OK)return result;if(!candidate)return MMS_E_FAILED;
        const auto prefix=evaluation_detail::MeshPrefix(api_);
        out.mesh_.lease_.Adopt(evaluation_detail::Prefix(prefix),candidate);out.mesh_.api_=prefix;out.api_=api_;return MMS_OK;
    }
};

// 1.7 owns the same source handle used by the material/mesh views. Reference
// reads return caller-owned copies; they do not retain pixels or files.
namespace evaluation_detail {
inline MmsEvaluationApiV1_6 MaterialPrefix(const MmsEvaluationApiV1_7& api) noexcept {
    MmsEvaluationApiV1_6 result{};
    static_assert(offsetof(MmsEvaluationApiV1_7,getReferenceCapabilities)==sizeof(result),"evaluation reference prefix");
    std::memcpy(&result,&api,sizeof(result));
    NormalizeApiHeader(result,6);
    return result;
}
inline bool CompleteReference(const MmsEvaluationApiV1_7& api) noexcept {
    return CompleteMaterial(MaterialPrefix(api)) && api.getReferenceCapabilities && api.createReferenceSceneSource &&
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
    MmsEvaluationApiV1_7 api_{};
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
    const MmsEvaluationApiV1_7& api() const noexcept {return api_;}
    MmsResult ReadMaterialReferences(std::uint32_t model,std::uint32_t index,MmsEvaluationMaterialReferencesV1& out) const noexcept {
        if(!*this)return MMS_E_NOT_READY;
        return evaluation_detail::Read(out,[&](auto& value){return api_.readMaterialReferences(api_.context,get(),model,index,&value);},
            [index](const auto& value){return evaluation_detail::Id(value.material) && value.index==index && !value.reserved &&
                (value.flags==MMS_EVALUATION_MATERIAL_FORMAT_PMD || value.flags==MMS_EVALUATION_MATERIAL_FORMAT_PMX) &&
                evaluation_detail::Terminated(value.texturePath) && evaluation_detail::Terminated(value.spherePath) && evaluation_detail::Terminated(value.toonPath);});
    }
    MmsResult ReadToonTable(std::uint32_t model,MmsEvaluationToonTableV1& out) const noexcept {
        if(!*this)return MMS_E_NOT_READY;
        return evaluation_detail::Read(out,[&](auto& value){return api_.readToonTable(api_.context,get(),model,&value);},
            [](const auto& value){return evaluation_detail::Terminated(value.modelDirectory);});
    }
    MmsResult Retain(EvaluationReferenceSource& out) const noexcept {
        const auto result=material_.Retain(out.material_);if(result==MMS_OK)out.api_=api_;return result;
    }
    MmsResult Release() noexcept {const auto result=material_.Release();if(result==MMS_OK)api_={};return result;}
    MmsHandle detach() noexcept {api_={};return material_.detach();}
};

class EvaluationReferenceServices {
    MmsEvaluationApiV1_7 api_{};
    bool ready_=false;
public:
    EvaluationReferenceServices() noexcept=default;
    static MmsResult Query(const MmsHostV1& host,EvaluationReferenceServices& out) noexcept {
        if(host.h.size<sizeof(host)||host.h.major!=1)return MMS_E_VERSION;
        if(!host.queryService)return MMS_E_ARGUMENT;
        return evaluation_detail::Call([&]() -> MmsResult {
            MmsEvaluationApiV1_7 table{};
            const auto result=host.queryService(host.context,{"mms.scene.evaluate",18},1,7,static_cast<std::uint32_t>(sizeof(table)),&table);
            if(result!=MMS_OK)return result;
            if(table.h.size<sizeof(table)||table.h.major!=1||table.h.minor<7)return MMS_E_VERSION;
            if(!evaluation_detail::CompleteReference(table))return MMS_E_UNSUPPORTED;
            evaluation_detail::NormalizeApiHeader(table,7);
            EvaluationReferenceServices candidate;candidate.api_=table;candidate.ready_=true;out=candidate;return MMS_OK;
        });
    }
    bool ready() const noexcept {return ready_;}
    const MmsEvaluationApiV1_7& api() const noexcept {return api_;}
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
        const auto material=evaluation_detail::MaterialPrefix(api_);
        const auto mesh=evaluation_detail::MeshPrefix(material);
        out.material_.mesh_.lease_.Adopt(evaluation_detail::Prefix(mesh),candidate);
        out.material_.mesh_.api_=mesh;out.material_.api_=material;out.api_=api_;return MMS_OK;
    }
};

class EvaluationSignedSceneServices {
    MmsEvaluationApiV1_20 api_{};
    // 1.7 is the shared read prefix, with the same context and leases.
    const MmsEvaluationApiV1_7& ReferenceApi() const noexcept {
        return api_.base.base.base.base.base.base.base.base.base.base.base.base.base;
    }
    MmsResult CaptureHandle(std::uint32_t kind, std::uint64_t limit, MmsHandle& handle) const noexcept {
        if (!ready()) return MMS_E_NOT_READY;
        const auto prefix = evaluation_detail::MaterialPrefix(ReferenceApi());
        const MmsEvaluationSignedSceneQueryV1 query{evaluation_detail::Header<MmsEvaluationSignedSceneQueryV1>(),
            limit, kind, 0};
        const auto result = evaluation_detail::Call([&] {
            return api_.createSignedSceneSource(prefix.context, &query, &handle);
        });
        return result == MMS_OK && !handle ? MMS_E_FAILED : result;
    }
    void SetMeshSource(EvaluationMeshSource& out, MmsHandle handle) const noexcept {
        out.api_ = evaluation_detail::MeshPrefix(evaluation_detail::MaterialPrefix(ReferenceApi()));
        out.lease_.Adopt(evaluation_detail::Prefix(out.api_), handle, api_.evaluateSignedFrame);
    }
public:
    static MmsResult Query(const MmsHostV1& host, EvaluationSignedSceneServices& out) noexcept {
        if (host.h.size < sizeof(host) || host.h.major != 1) return MMS_E_VERSION;
        if (!host.queryService) return MMS_E_ARGUMENT;
        return evaluation_detail::Call([&]() -> MmsResult {
            EvaluationSignedSceneServices candidate;
            const auto result = host.queryService(host.context, {"mms.scene.evaluate",18}, 1, 20,
                sizeof(MmsEvaluationApiV1_20), &candidate.api_);
            if (result != MMS_OK) return result;
            const auto& header = candidate.ReferenceApi().h;
            if (header.size < sizeof(MmsEvaluationApiV1_20) || header.major != 1 || header.minor < 20)
                return MMS_E_VERSION;
            if (!evaluation_detail::CompleteReference(candidate.ReferenceApi()) ||
                !candidate.api_.createSignedSceneSource || !candidate.api_.evaluateSignedFrame) return MMS_E_UNSUPPORTED;
            out = candidate;
            return MMS_OK;
        });
    }
    bool ready() const noexcept { return api_.createSignedSceneSource != nullptr; }
    MmsResult Capture(EvaluationSceneSource& out, std::uint64_t limit = 0) const noexcept {
        if (out) return MMS_E_BUSY;
        MmsHandle handle = 0;
        if (const auto status = CaptureHandle(MMS_EVALUATION_SIGNED_SCENE_SKELETON, limit, handle); status != MMS_OK)
            return status;
        const auto mesh = evaluation_detail::MeshPrefix(evaluation_detail::MaterialPrefix(ReferenceApi()));
        out.lease_.Adopt(evaluation_detail::Prefix(mesh), handle, api_.evaluateSignedFrame);
        return MMS_OK;
    }
    MmsResult Capture(EvaluationMeshSource& out, std::uint64_t limit = 0) const noexcept {
        if (out) return MMS_E_BUSY;
        MmsHandle handle = 0;
        if (const auto status = CaptureHandle(MMS_EVALUATION_SIGNED_SCENE_MESH, limit, handle); status != MMS_OK)
            return status;
        SetMeshSource(out, handle);
        return MMS_OK;
    }
    MmsResult Capture(EvaluationMaterialSource& out, std::uint64_t limit = 0) const noexcept {
        if (out) return MMS_E_BUSY;
        MmsHandle handle = 0;
        if (const auto status = CaptureHandle(MMS_EVALUATION_SIGNED_SCENE_MATERIALS, limit, handle); status != MMS_OK)
            return status;
        SetMeshSource(out.mesh_, handle);
        out.api_ = evaluation_detail::MaterialPrefix(ReferenceApi());
        return MMS_OK;
    }
    MmsResult Capture(EvaluationReferenceSource& out, std::uint64_t limit = 0) const noexcept {
        if (out) return MMS_E_BUSY;
        MmsHandle handle = 0;
        if (const auto status = CaptureHandle(MMS_EVALUATION_SIGNED_SCENE_REFERENCES, limit, handle); status != MMS_OK)
            return status;
        SetMeshSource(out.material_.mesh_, handle);
        out.material_.api_ = evaluation_detail::MaterialPrefix(ReferenceApi());
        out.api_ = ReferenceApi();
        evaluation_detail::NormalizeApiHeader(out.api_, 7);
        return MMS_OK;
    }
};

namespace evaluation_detail {
inline bool CompleteBoneMotion(const MmsEvaluationApiV1_8& api) noexcept {
    return CompleteReference(api.base) && api.createBoneMotionSource && api.describeBoneMotion &&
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
    MmsEvaluationApiV1_8 api_{};
    friend class EvaluationBoneMotionServices;
public:
    EvaluationBoneMotionSource() noexcept=default;
    EvaluationBoneMotionSource(const EvaluationBoneMotionSource&)=delete;
    EvaluationBoneMotionSource& operator=(const EvaluationBoneMotionSource&)=delete;
    EvaluationBoneMotionSource(EvaluationBoneMotionSource&&) noexcept=default;
    EvaluationBoneMotionSource& operator=(EvaluationBoneMotionSource&&)=delete;
    explicit operator bool() const noexcept { return lease_.handle!=0; }
    MmsHandle get() const noexcept { return lease_.handle; }
    const MmsEvaluationApiV1_8& api() const noexcept { return api_; }
    MmsResult Info(MmsBoneMotionInfoV1& out) const noexcept {
        if(!*this) return MMS_E_NOT_READY;
        return evaluation_detail::Read(out,[&](auto& value) {
            return api_.describeBoneMotion(api_.base.context,get(),&value);
        },[](const auto& value) {
            return evaluation_detail::Object(value.object) && value.captureId && value.retainedBytes &&
                !value.reserved && !(value.flags&~MMS_MOTION_ACTIVE_MODEL) &&
                ((value.flags&MMS_MOTION_ACTIVE_MODEL) || !evaluation_detail::Id(value.activeBone));
        });
    }
    MmsResult TrackAt(std::uint32_t index,MmsBoneMotionTrackV1& out) const noexcept {
        if(!*this) return MMS_E_NOT_READY;
        return evaluation_detail::Read(out,[&](auto& value) {
            return api_.boneMotionTrackAt(api_.base.context,get(),index,&value);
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
            const auto result=api_.readBoneMotionKeys(api_.base.context,get(),first,count,count ? candidate.data() : nullptr);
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
            return api_.boneMotionIkAt(api_.base.context,get(),index,&value);
        },[](const auto& value) { return evaluation_detail::Id(value.bone) && value.enabled<=1 && !value.reserved; });
    }
    MmsResult Retain(EvaluationBoneMotionSource& out) const noexcept {
        const auto result=lease_.Retain(out.lease_);
        if(result==MMS_OK) out.api_=api_;
        return result;
    }
    MmsResult Release() noexcept {
        const auto result=lease_.Release();
        if(result==MMS_OK) api_={};
        return result;
    }
    MmsHandle detach() noexcept { api_={}; return lease_.Detach(); }
};

class EvaluationBoneMotionServices {
    MmsEvaluationApiV1_8 api_{};
public:
    static MmsResult Query(const MmsHostV1& host,EvaluationBoneMotionServices& out) noexcept {
        if(host.h.size<sizeof(host) || host.h.major!=1) return MMS_E_VERSION;
        if(!host.queryService) return MMS_E_ARGUMENT;
        return evaluation_detail::Call([&]() -> MmsResult {
            MmsEvaluationApiV1_8 table{};
            const auto result=host.queryService(host.context,{"mms.scene.evaluate",18},1,8,sizeof(table),&table);
            if(result!=MMS_OK) return result;
            if(table.base.h.size<sizeof(table) || table.base.h.major!=1 || table.base.h.minor<8) return MMS_E_VERSION;
            if(!evaluation_detail::CompleteBoneMotion(table)) return MMS_E_UNSUPPORTED;
            table.base.h={sizeof(table),1,8};
            out.api_=table;
            return MMS_OK;
        });
    }
    bool ready() const noexcept { return api_.createBoneMotionSource!=nullptr; }
    const MmsEvaluationApiV1_8& api() const noexcept { return api_; }
    // A zero object selects the current editable model. Capture on the UI thread.
    MmsResult Capture(EvaluationBoneMotionSource& out,MmsObjectRef object={},
                      std::uint64_t maxRetainedBytes=0) const noexcept {
        if(!ready()) return MMS_E_NOT_READY;
        if(out) return MMS_E_BUSY;
        const MmsEvaluationSourceQueryV1 query{evaluation_detail::Header<MmsEvaluationSourceQueryV1>(),object,maxRetainedBytes,0,0};
        MmsHandle handle=0;
        const auto result=evaluation_detail::Call([&] { return api_.createBoneMotionSource(api_.base.context,&query,&handle); });
        if(result!=MMS_OK) return result;
        if(!handle) return MMS_E_FAILED;
        const auto material=evaluation_detail::MaterialPrefix(api_.base);
        out.lease_.Adopt(evaluation_detail::Prefix(evaluation_detail::MeshPrefix(material)),handle);
        out.api_=api_;
        return MMS_OK;
    }
};

class EvaluationCameraMotionServices;
class EvaluationCameraMotionSource {
    evaluation_detail::Lease lease_;
    MmsEvaluationApiV1_18 api_{};
    decltype(MmsEvaluationApiV1_19::sampleCameraTransform) sampleTransform_ = nullptr;
    friend class EvaluationCameraMotionServices;
    const MmsEvaluationApiV1_15& SamplingApi() const noexcept { return api_.base.base.base; }
public:
    EvaluationCameraMotionSource() noexcept = default;
    EvaluationCameraMotionSource(EvaluationCameraMotionSource&&) noexcept = default;
    explicit operator bool() const noexcept { return lease_.handle != 0; }
    MmsHandle handle() const noexcept { return lease_.handle; }
    MmsResult Release() noexcept {
        const auto result = lease_.Release();
        if (result == MMS_OK) {
            api_ = {};
            sampleTransform_ = nullptr;
        }
        return result;
    }
    MmsResult Retain(EvaluationCameraMotionSource& out) const noexcept {
        const auto result = lease_.Retain(out.lease_);
        if (result == MMS_OK) {
            out.api_ = api_;
            out.sampleTransform_ = sampleTransform_;
        }
        return result;
    }
    MmsResult Describe(MmsCameraMotionInfoV1& out) const noexcept {
        if (!lease_.handle) return MMS_E_NOT_READY;
        return evaluation_detail::Read(out, [&](auto& value) {
            return SamplingApi().base.base.describeCameraMotion(lease_.api.context, lease_.handle, &value);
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
            const auto status = SamplingApi().base.base.readCameraMotionKeys(lease_.api.context, lease_.handle, first, count, result.data());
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
        const auto replace = SamplingApi().base.replaceSignedCameraMotionRange;
        if (!replace) return MMS_E_UNSUPPORTED;
        const MmsCameraMotionReplaceV1 edit{evaluation_detail::Header<MmsCameraMotionReplaceV1>(), first, last,
            {keys, count, sizeof(MmsCameraMotionKeyV1), 1}};
        return evaluation_detail::Call([&] {
            return replace(lease_.api.context, lease_.handle, &edit);
        });
    }
    // UI thread, using a 1.17 source. The source itself remains immutable.
    MmsResult ReplaceNegativeCurves(const MmsCameraCurveEditV1* edits, uint64_t count) const noexcept {
        if (!lease_.handle) return MMS_E_NOT_READY;
        const auto replace = api_.base.replaceNegativeCameraMotionCurves;
        if (!replace) return MMS_E_UNSUPPORTED;
        const MmsCameraCurveReplaceV1 request{evaluation_detail::Header<MmsCameraCurveReplaceV1>(),
            {edits, count, sizeof(MmsCameraCurveEditV1), 1}};
        return evaluation_detail::Call([&] {
            return replace(lease_.api.context, lease_.handle, &request);
        });
    }
    // UI thread, using a 1.18 source. The host validates the request and its spans.
    MmsResult ReplacePositiveCurves(const MmsPositiveCameraCurvesV1& request) const noexcept {
        if (!lease_.handle) return MMS_E_NOT_READY;
        if (!api_.replacePositiveCameraMotionCurves) return MMS_E_UNSUPPORTED;
        return evaluation_detail::Call([&] {
            return api_.replacePositiveCameraMotionCurves(lease_.api.context, lease_.handle, &request);
        });
    }
    // Worker-safe for an owned source. Time uses signed rational seconds.
    MmsResult Sample(MmsTime time, MmsCameraMotionSampleV1& out) const noexcept {
        if (!lease_.handle) return MMS_E_NOT_READY;
        const auto sample = SamplingApi().sampleCameraMotion;
        if (!sample) return MMS_E_UNSUPPORTED;
        return evaluation_detail::Read(out, [&](auto& value) {
            return sample(lease_.api.context, lease_.handle, time, &value);
        }, evaluation_detail::ValidCameraSample);
    }
    // The frame may be omitted when the sampled camera has no external parent.
    MmsResult SampleTransform(MmsTime time, MmsCameraTransformV1& out,
        const EvaluationSceneFrame* frame = nullptr) const noexcept {
        if (!lease_.handle) return MMS_E_NOT_READY;
        if (!sampleTransform_) return MMS_E_UNSUPPORTED;
        if (frame && !*frame) return MMS_E_NOT_READY;
        if (frame && frame->api().context != lease_.api.context) return MMS_E_ARGUMENT;
        return evaluation_detail::Read(out, [&](auto& value) {
            return sampleTransform_(lease_.api.context, lease_.handle, frame ? frame->get() : 0, time, &value);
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
    MmsEvaluationApiV1_19 api_{};
    static MmsResult QueryVersion(const MmsHostV1& host, EvaluationCameraMotionServices& out, uint16_t minor) noexcept {
        if (host.h.size < sizeof(host) || host.h.major != 1) return MMS_E_VERSION;
        if (!host.queryService) return MMS_E_ARGUMENT;
        return evaluation_detail::Call([&]() -> MmsResult {
            MmsEvaluationApiV1_19 candidate{};
            const auto& positive = candidate.base;
            const auto& negative = positive.base;
            const auto& authored = negative.base;
            const auto& sampling = authored.base;
            const auto& camera = sampling.base.base;
            const auto size = static_cast<uint32_t>(minor == 13 ? sizeof(camera) :
                minor == 14 ? sizeof(sampling.base) : minor == 15 ? sizeof(sampling) :
                minor == 16 ? sizeof(authored) : minor == 17 ? sizeof(negative) :
                minor == 18 ? sizeof(positive) : sizeof(candidate));
            const auto status = host.queryService(host.context, {"mms.scene.evaluate",18}, 1, minor, size, &candidate);
            if (status != MMS_OK) return status;
            const auto& prefix = camera.base.base.base.base.base.base;
            if (prefix.h.size < size || prefix.h.major != 1 || prefix.h.minor < minor) return MMS_E_VERSION;
            if (!prefix.retain || !prefix.release || !camera.createCameraMotionSource ||
                !camera.describeCameraMotion || !camera.readCameraMotionKeys ||
                (minor >= 14 && !sampling.base.replaceSignedCameraMotionRange) ||
                (minor >= 15 && !sampling.sampleCameraMotion) ||
                (minor >= 16 && !authored.createCameraSamplingSource) ||
                (minor >= 17 && !negative.replaceNegativeCameraMotionCurves) ||
                (minor >= 18 && !positive.replacePositiveCameraMotionCurves) ||
                (minor >= 19 && !candidate.sampleCameraTransform)) return MMS_E_UNSUPPORTED;
            out.api_ = candidate;
            return MMS_OK;
        });
    }
public:
    static MmsResult Query(const MmsHostV1& host, EvaluationCameraMotionServices& out) noexcept {
        return QueryVersion(host, out, 13);
    }
    static MmsResult QueryWritable(const MmsHostV1& host, EvaluationCameraMotionServices& out) noexcept {
        return QueryVersion(host, out, 14);
    }
    static MmsResult QuerySampling(const MmsHostV1& host, EvaluationCameraMotionServices& out) noexcept {
        return QueryVersion(host, out, 15);
    }
    // Opt in to capturing authored curves together with registered keys.
    static MmsResult QueryAuthoredSampling(const MmsHostV1& host, EvaluationCameraMotionServices& out) noexcept {
        return QueryVersion(host, out, 16);
    }
    static MmsResult QueryAuthoredEditing(const MmsHostV1& host, EvaluationCameraMotionServices& out) noexcept {
        return QueryVersion(host, out, 17);
    }
    static MmsResult QueryPositiveCurveEditing(const MmsHostV1& host, EvaluationCameraMotionServices& out) noexcept {
        return QueryVersion(host, out, 18);
    }
    static MmsResult QueryTransform(const MmsHostV1& host, EvaluationCameraMotionServices& out) noexcept {
        return QueryVersion(host, out, 19);
    }
    bool ready() const noexcept { return api_.base.base.base.base.base.base.createCameraMotionSource != nullptr; }
    MmsResult Capture(EvaluationCameraMotionSource& out, uint64_t maxRetainedBytes = 0) const noexcept {
        if (!ready()) return MMS_E_NOT_READY;
        if (out) return MMS_E_BUSY;
        const MmsEvaluationSceneQueryV1 query{evaluation_detail::Header<MmsEvaluationSceneQueryV1>(), maxRetainedBytes, 0, 0};
        const auto& authored = api_.base.base.base;
        const auto& camera = authored.base.base.base;
        const auto& prefix = camera.base.base.base.base.base.base;
        const auto create = authored.createCameraSamplingSource ? authored.createCameraSamplingSource : camera.createCameraMotionSource;
        MmsHandle handle = 0;
        const auto result = evaluation_detail::Call([&] { return create(prefix.context, &query, &handle); });
        if (result != MMS_OK) return result;
        if (!handle) return MMS_E_FAILED;
        const auto material = evaluation_detail::MaterialPrefix(prefix);
        out.lease_.Adopt(evaluation_detail::Prefix(evaluation_detail::MeshPrefix(material)), handle);
        out.api_ = api_.base;
        out.sampleTransform_ = api_.sampleCameraTransform;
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
struct EnvironmentMotionApi {
    decltype(MmsEvaluationApiV1_21::createEnvironmentMotionSource) create = nullptr;
    decltype(MmsEvaluationApiV1_21::describeEnvironmentMotion) describe = nullptr;
    decltype(MmsEvaluationApiV1_21::readEnvironmentMotionKeys) keys = nullptr;
    decltype(MmsEvaluationApiV1_21::sampleEnvironmentMotion) sample = nullptr;
    decltype(MmsEvaluationApiV1_22::replaceEnvironmentMotionRange) replace = nullptr;
    decltype(MmsEvaluationApiV1_23::replaceNegativeEnvironmentCurves) replaceNegativeCurves = nullptr;
    decltype(MmsEvaluationApiV1_24::replacePositiveEnvironmentCurves) replacePositiveCurves = nullptr;
    decltype(MmsEvaluationApiV1_25::describeEnvironmentTail) describeTail = nullptr;
    decltype(MmsEvaluationApiV1_25::replaceEnvironmentTailCurves) replaceTailCurves = nullptr;

    bool Bind(const MmsEvaluationApiV1_21& table) noexcept {
        create = table.createEnvironmentMotionSource;
        describe = table.describeEnvironmentMotion;
        keys = table.readEnvironmentMotionKeys;
        sample = table.sampleEnvironmentMotion;
        return create && describe && keys && sample;
    }
    bool Bind(const MmsEvaluationApiV1_22& table) noexcept {
        replace = table.replaceEnvironmentMotionRange;
        return replace && Bind(table.base);
    }
    bool Bind(const MmsEvaluationApiV1_23& table) noexcept {
        replaceNegativeCurves = table.replaceNegativeEnvironmentCurves;
        return replaceNegativeCurves && Bind(table.base);
    }
    bool Bind(const MmsEvaluationApiV1_24& table) noexcept {
        replacePositiveCurves = table.replacePositiveEnvironmentCurves;
        return replacePositiveCurves && Bind(table.base);
    }
    bool Bind(const MmsEvaluationApiV1_25& table) noexcept {
        describeTail = table.describeEnvironmentTail;
        replaceTailCurves = table.replaceEnvironmentTailCurves;
        return describeTail && replaceTailCurves && Bind(table.base);
    }
};
}

class EvaluationEnvironmentMotionSource {
    evaluation_detail::Lease lease_;
    evaluation_detail::EnvironmentMotionApi api_{};
    friend class EvaluationEnvironmentMotionServices;

    MmsResult SubmitPositiveCurves(uint32_t track, uint32_t flags, const MmsEnvironmentCurveLaneV1* lanes,
        uint64_t count) const noexcept {
        if (!*this) return MMS_E_NOT_READY;
        if (!api_.replacePositiveCurves) return MMS_E_UNSUPPORTED;
        const MmsPositiveEnvironmentCurvesV1 request{evaluation_detail::Header<MmsPositiveEnvironmentCurvesV1>(),
            track, flags, {lanes, count, sizeof(MmsEnvironmentCurveLaneV1), 1}};
        return evaluation_detail::Call([&] {
            return api_.replacePositiveCurves(lease_.api.context, lease_.handle, &request);
        });
    }
public:
    explicit operator bool() const noexcept { return lease_.handle != 0; }
    MmsHandle handle() const noexcept { return lease_.handle; }
    MmsResult Release() noexcept {
        const auto status = lease_.Release();
        if (status == MMS_OK) api_ = {};
        return status;
    }
    MmsResult Retain(EvaluationEnvironmentMotionSource& out) const noexcept {
        const auto status = lease_.Retain(out.lease_);
        if (status == MMS_OK) out.api_ = api_;
        return status;
    }
    MmsResult Describe(MmsEnvironmentMotionInfoV1& out) const noexcept {
        if (!*this) return MMS_E_NOT_READY;
        return evaluation_detail::Read(out, [&](auto& value) {
            return api_.describe(lease_.api.context, lease_.handle, &value);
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
            const auto status = api_.keys(lease_.api.context, lease_.handle, track, first, count,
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
            return api_.sample(lease_.api.context, lease_.handle, time, flags, &value);
        }, [](const auto& value) {
            return evaluation_detail::ValidEnvironmentValue(value.light) &&
                evaluation_detail::ValidEnvironmentValue(value.shadow) &&
                evaluation_detail::ValidEnvironmentValue(value.gravity);
        });
    }
    MmsResult ReplaceRange(uint32_t track, int32_t first, int32_t last,
        const std::vector<MmsEnvironmentMotionKeyV1>& keys) const noexcept {
        if (!*this) return MMS_E_NOT_READY;
        if (!api_.replace) return MMS_E_UNSUPPORTED;
        const MmsEnvironmentMotionReplaceV1 edit{evaluation_detail::Header<MmsEnvironmentMotionReplaceV1>(),
            first, last, track, 0, {keys.data(), keys.size(), sizeof(MmsEnvironmentMotionKeyV1), 1}};
        return evaluation_detail::Call([&] { return api_.replace(lease_.api.context, lease_.handle, &edit); });
    }
    // UI thread, using a source captured through QueryCurveWrite.
    MmsResult ReplaceNegativeCurves(uint32_t track, const MmsEnvironmentCurveEditV1* edits,
        uint64_t count) const noexcept {
        if (!*this) return MMS_E_NOT_READY;
        if (!api_.replaceNegativeCurves) return MMS_E_UNSUPPORTED;
        const MmsEnvironmentCurveReplaceV1 request{evaluation_detail::Header<MmsEnvironmentCurveReplaceV1>(),
            track, 0, {edits, count, sizeof(MmsEnvironmentCurveEditV1), 1}};
        return evaluation_detail::Call([&] {
            return api_.replaceNegativeCurves(lease_.api.context, lease_.handle, &request);
        });
    }
    // UI thread, using a source captured through QueryPositiveCurveWrite.
    MmsResult ReplacePositiveCurves(uint32_t track, const MmsEnvironmentCurveLaneV1* lanes,
        uint64_t count) const noexcept {
        return SubmitPositiveCurves(track, 0, lanes, count);
    }
    MmsResult RemovePositiveCurves(uint32_t track) const noexcept {
        return SubmitPositiveCurves(track, MMS_ENVIRONMENT_CURVE_REMOVE, nullptr, 0);
    }
    // Worker-safe for an owned source captured through QueryTail.
    MmsResult DescribeTail(uint32_t track, MmsEnvironmentTailInfoV1& out) const noexcept {
        if (!*this) return MMS_E_NOT_READY;
        if (!api_.describeTail) return MMS_E_UNSUPPORTED;
        if (track > MMS_ENVIRONMENT_GRAVITY) return MMS_E_ARGUMENT;
        return evaluation_detail::Read(out, [&](auto& value) {
            return api_.describeTail(lease_.api.context, lease_.handle, track, &value);
        }, [track](const auto& value) {
            return value.track == track && !value.reserved && value.firstFrame <= 0 &&
                value.mode <= MMS_ENVIRONMENT_CURVE_AUTHORED &&
                (value.firstFrame < 0 || value.mode == MMS_ENVIRONMENT_CURVE_LEGACY);
        });
    }
    // UI thread. Pass a typed empty span for LEGACY and NATIVE modes.
    MmsResult ReplaceTailCurves(uint32_t track, uint32_t mode, const MmsEnvironmentCurveLaneV1* lanes = nullptr,
        uint64_t count = 0) const noexcept {
        if (!*this) return MMS_E_NOT_READY;
        if (!api_.replaceTailCurves) return MMS_E_UNSUPPORTED;
        const MmsEnvironmentTailEditV1 edit{evaluation_detail::Header<MmsEnvironmentTailEditV1>(),
            track, mode, {lanes, count, sizeof(MmsEnvironmentCurveLaneV1), 1}};
        return evaluation_detail::Call([&] {
            return api_.replaceTailCurves(lease_.api.context, lease_.handle, &edit);
        });
    }
};

class EvaluationEnvironmentMotionServices {
    MmsEvaluationApiV1_4 prefix_{};
    evaluation_detail::EnvironmentMotionApi api_{};
    template<class Table>
    static MmsResult QueryVersion(const MmsHostV1& host, uint16_t minor,
        EvaluationEnvironmentMotionServices& out) noexcept {
        if (host.h.size < sizeof(host) || host.h.major != 1) return MMS_E_VERSION;
        if (!host.queryService) return MMS_E_ARGUMENT;
        return evaluation_detail::Call([&]() -> MmsResult {
            Table table;
            std::memset(&table, 0, sizeof(table));
            const auto status = host.queryService(host.context, {"mms.scene.evaluate",18}, 1, minor, sizeof(table), &table);
            if (status != MMS_OK) return status;
            EvaluationEnvironmentMotionServices candidate;
            std::memcpy(&candidate.prefix_, &table, sizeof(candidate.prefix_));
            const auto& header = candidate.prefix_.h;
            if (header.size < sizeof(table) || header.major != 1 || header.minor < minor) return MMS_E_VERSION;
            if (!candidate.prefix_.retain || !candidate.prefix_.release || !candidate.api_.Bind(table))
                return MMS_E_UNSUPPORTED;
            evaluation_detail::NormalizeApiHeader(candidate.prefix_, 4);
            out = candidate;
            return MMS_OK;
        });
    }
public:
    static MmsResult Query(const MmsHostV1& host, EvaluationEnvironmentMotionServices& out) noexcept {
        return QueryVersion<MmsEvaluationApiV1_21>(host, 21, out);
    }
    static MmsResult QueryWrite(const MmsHostV1& host, EvaluationEnvironmentMotionServices& out) noexcept {
        return QueryVersion<MmsEvaluationApiV1_22>(host, 22, out);
    }
    static MmsResult QueryCurveWrite(const MmsHostV1& host, EvaluationEnvironmentMotionServices& out) noexcept {
        return QueryVersion<MmsEvaluationApiV1_23>(host, 23, out);
    }
    static MmsResult QueryPositiveCurveWrite(const MmsHostV1& host, EvaluationEnvironmentMotionServices& out) noexcept {
        return QueryVersion<MmsEvaluationApiV1_24>(host, 24, out);
    }
    static MmsResult QueryTail(const MmsHostV1& host, EvaluationEnvironmentMotionServices& out) noexcept {
        return QueryVersion<MmsEvaluationApiV1_25>(host, 25, out);
    }
    MmsResult Capture(EvaluationEnvironmentMotionSource& out, uint64_t maxRetainedBytes = 0) const noexcept {
        if (!api_.create) return MMS_E_NOT_READY;
        if (out) return MMS_E_BUSY;
        const MmsEvaluationSceneQueryV1 query{evaluation_detail::Header<MmsEvaluationSceneQueryV1>(),
            maxRetainedBytes, 0, 0};
        MmsHandle handle = 0;
        const auto status = evaluation_detail::Call([&] { return api_.create(prefix_.context, &query, &handle); });
        if (status != MMS_OK) return status;
        if (!handle) return MMS_E_FAILED;
        out.lease_.Adopt(prefix_, handle);
        out.api_ = api_;
        return MMS_OK;
    }
};

namespace evaluation_detail {
struct AccessoryMotionApi {
    decltype(MmsEvaluationApiV1_26::createAccessoryMotionSource) create = nullptr;
    decltype(MmsEvaluationApiV1_26::describeAccessoryMotion) describe = nullptr;
    decltype(MmsEvaluationApiV1_26::readAccessoryMotionKeys) keys = nullptr;
    decltype(MmsEvaluationApiV1_26::sampleAccessoryMotion) sample = nullptr;
    decltype(MmsEvaluationApiV1_27::sampleAccessoryTransform) transform = nullptr;
    decltype(MmsEvaluationApiV1_28::replaceAccessoryMotionRange) replace = nullptr;
    decltype(MmsEvaluationApiV1_29::replaceNegativeAccessoryMotionCurves) replaceCurves = nullptr;
    decltype(MmsEvaluationApiV1_30::replacePositiveAccessoryMotionCurves) replacePositiveCurves = nullptr;
    decltype(MmsEvaluationApiV1_31::describeAccessoryTail) describeTail = nullptr;
    decltype(MmsEvaluationApiV1_31::replaceAccessoryTailCurves) replaceTailCurves = nullptr;
};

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
    evaluation_detail::AccessoryMotionApi api_{};
    friend class EvaluationAccessoryMotionServices;
    MmsResult SubmitPositiveCurves(uint32_t flags, const MmsEnvironmentCurveLaneV1* lanes,
        uint64_t laneCount, const MmsCameraCurveParentPointV1* parents, uint64_t parentCount) const noexcept {
        if (!*this) return MMS_E_NOT_READY;
        if (!api_.replacePositiveCurves) return MMS_E_UNSUPPORTED;
        if (flags == 0 && (!lanes || laneCount != 10 || !parents || !parentCount ||
            parentCount > MMS_ACCESSORY_CURVE_MAX_POINTS)) return MMS_E_ARGUMENT;
        const MmsPositiveAccessoryCurvesV1 edit{evaluation_detail::Header<MmsPositiveAccessoryCurvesV1>(),
            flags, 0, {lanes, laneCount, sizeof(MmsEnvironmentCurveLaneV1), 1},
            {parents, parentCount, sizeof(MmsCameraCurveParentPointV1), 1}};
        return evaluation_detail::Call([&] { return api_.replacePositiveCurves(lease_.api.context, lease_.handle, &edit); });
    }
public:
    EvaluationAccessoryMotionSource() noexcept = default;
    EvaluationAccessoryMotionSource(EvaluationAccessoryMotionSource&&) noexcept = default;
    explicit operator bool() const noexcept { return lease_.handle != 0; }
    MmsHandle handle() const noexcept { return lease_.handle; }
    MmsResult Release() noexcept {
        const auto status = lease_.Release();
        if (status == MMS_OK) api_ = {};
        return status;
    }
    MmsResult Retain(EvaluationAccessoryMotionSource& out) const noexcept {
        const auto status = lease_.Retain(out.lease_);
        if (status == MMS_OK) out.api_ = api_;
        return status;
    }
    MmsResult Describe(MmsAccessoryMotionSourceInfoV1& out) const noexcept {
        if (!*this) return MMS_E_NOT_READY;
        return evaluation_detail::Read(out, [&](auto& value) {
            return api_.describe(lease_.api.context, lease_.handle, &value);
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
            const auto status = api_.keys(lease_.api.context, lease_.handle, first, count,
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
            return api_.sample(lease_.api.context, lease_.handle, time, &value);
        }, evaluation_detail::ValidAccessoryPose);
    }
    // Worker-safe. A bound pose requires a scene frame from the same snapshot
    // revision at the same rational time.
    MmsResult SampleTransform(MmsTime time, MmsAccessoryTransformV1& out,
        const EvaluationSceneFrame* frame = nullptr) const noexcept {
        if (!*this) return MMS_E_NOT_READY;
        if (!api_.transform) return MMS_E_UNSUPPORTED;
        if (frame && !*frame) return MMS_E_NOT_READY;
        if (frame && frame->api().context != lease_.api.context) return MMS_E_ARGUMENT;
        return evaluation_detail::Read(out, [&](auto& value) {
            return api_.transform(lease_.api.context, lease_.handle, frame ? frame->get() : 0, time, &value);
        }, [](const auto& value) {
            if (!evaluation_detail::ValueHeader(value.local) || !evaluation_detail::ValidAccessoryPose(value.local) ||
                value.local.parentKind == MMS_ACCESSORY_MOTION_PARENT_UNRESOLVED) return false;
            for (float element : value.localToWorld) if (!std::isfinite(element)) return false;
            return true;
        });
    }
    // UI thread, using a current source captured through QueryWrite.
    // The source keeps its captured keys after a successful edit.
    MmsResult ReplaceRange(int32_t first, int32_t last, const MmsAccessoryMotionKeyV1* keys,
        uint64_t count) const noexcept {
        if (!*this) return MMS_E_NOT_READY;
        if (!api_.replace) return MMS_E_UNSUPPORTED;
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
        return evaluation_detail::Call([&] { return api_.replace(lease_.api.context, lease_.handle, &edit); });
    }
    // UI thread, using a current source captured through QueryCurveWrite.
    MmsResult ReplaceNegativeCurves(const MmsAccessoryCurveEditV1* edits, uint64_t count) const noexcept {
        if (!*this) return MMS_E_NOT_READY;
        if (!api_.replaceCurves) return MMS_E_UNSUPPORTED;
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
        return evaluation_detail::Call([&] { return api_.replaceCurves(lease_.api.context, lease_.handle, &edit); });
    }
    // UI thread, using a current source captured through QueryPositiveCurveWrite.
    MmsResult ReplacePositiveCurves(const MmsEnvironmentCurveLaneV1* lanes, uint64_t laneCount,
        const MmsCameraCurveParentPointV1* parents, uint64_t parentCount) const noexcept {
        return SubmitPositiveCurves(0, lanes, laneCount, parents, parentCount);
    }
    MmsResult RemovePositiveCurves() const noexcept {
        return SubmitPositiveCurves(MMS_ACCESSORY_POSITIVE_CURVE_REMOVE, nullptr, 0, nullptr, 0);
    }
    // Worker-safe for an owned source captured through QueryTail.
    MmsResult DescribeTail(MmsAccessoryTailInfoV1& out) const noexcept {
        if (!*this) return MMS_E_NOT_READY;
        if (!api_.describeTail) return MMS_E_UNSUPPORTED;
        return evaluation_detail::Read(out, [&](auto& value) {
            return api_.describeTail(lease_.api.context, lease_.handle, &value);
        }, [](const auto& value) {
            return value.firstFrame <= 0 && value.mode <= MMS_ACCESSORY_CURVE_AUTHORED &&
                (value.firstFrame < 0 || value.mode == MMS_ACCESSORY_CURVE_LEGACY);
        });
    }
    // UI thread. Native and Legacy use two typed empty spans.
    MmsResult ReplaceTailCurves(uint32_t mode, const MmsEnvironmentCurveLaneV1* lanes = nullptr,
        uint64_t laneCount = 0, const MmsCameraCurveParentPointV1* parents = nullptr,
        uint64_t parentCount = 0) const noexcept {
        if (!*this) return MMS_E_NOT_READY;
        if (!api_.replaceTailCurves) return MMS_E_UNSUPPORTED;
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
            return api_.replaceTailCurves(lease_.api.context, lease_.handle, &edit);
        });
    }
};

class EvaluationAccessoryMotionServices {
    MmsEvaluationApiV1_4 prefix_{};
    evaluation_detail::AccessoryMotionApi api_{};
    static MmsResult QueryVersion(const MmsHostV1& host, EvaluationAccessoryMotionServices& out,
        uint16_t minor) noexcept {
        if (host.h.size < sizeof(host) || host.h.major != 1) return MMS_E_VERSION;
        if (!host.queryService) return MMS_E_ARGUMENT;
        return evaluation_detail::Call([&]() -> MmsResult {
            MmsEvaluationApiV1_31 table;
            std::memset(&table, 0, sizeof(table));
            const auto& positive = table.base;
            const auto& negative = positive.base;
            const auto& range = negative.base;
            const auto& world = range.base;
            const auto& motion = world.base;
            const bool transform = minor >= MMS_EVALUATION_SERVICE_VERSION_1_27;
            const bool write = minor >= MMS_EVALUATION_SERVICE_VERSION_1_28;
            const bool curveWrite = minor >= MMS_EVALUATION_SERVICE_VERSION_1_29;
            const bool positiveWrite = minor >= MMS_EVALUATION_SERVICE_VERSION_1_30;
            const bool tail = minor >= MMS_EVALUATION_SERVICE_VERSION_1_31;
            const auto bytes = static_cast<uint32_t>(tail ? sizeof(table) : positiveWrite ? sizeof(positive) :
                curveWrite ? sizeof(negative) : write ? sizeof(range) : transform ? sizeof(world) : sizeof(motion));
            const auto status = host.queryService(host.context, {"mms.scene.evaluate",18}, 1, minor, bytes, &table);
            if (status != MMS_OK) return status;
            EvaluationAccessoryMotionServices candidate;
            std::memcpy(&candidate.prefix_, &table, sizeof(candidate.prefix_));
            const auto& header = candidate.prefix_.h;
            if (header.size < bytes || header.major != 1 || header.minor < minor) return MMS_E_VERSION;
            const auto caps = candidate.prefix_.getCapabilities;
            if (!candidate.prefix_.retain || !candidate.prefix_.release || !caps || !motion.createAccessoryMotionSource ||
                !motion.describeAccessoryMotion || !motion.readAccessoryMotionKeys || !motion.sampleAccessoryMotion ||
                (transform && !world.sampleAccessoryTransform) || (write && !range.replaceAccessoryMotionRange) ||
                (curveWrite && !negative.replaceNegativeAccessoryMotionCurves) ||
                (positiveWrite && !positive.replacePositiveAccessoryMotionCurves) ||
                (tail && (!table.describeAccessoryTail || !table.replaceAccessoryTailCurves)))
                return MMS_E_UNSUPPORTED;
            MmsEvaluationCapsV1 capabilities{};
            capabilities.h = evaluation_detail::Header<MmsEvaluationCapsV1>();
            if (const auto result = caps(candidate.prefix_.context, &capabilities); result != MMS_OK) return result;
            if (!evaluation_detail::ValueHeader(capabilities)) return MMS_E_VERSION;
            const auto required = MMS_EVALUATION_CAP_ACCESSORY_MOTION |
                (transform ? MMS_EVALUATION_CAP_ACCESSORY_TRANSFORM : 0u) |
                (write ? MMS_EVALUATION_CAP_ACCESSORY_MOTION_WRITE : 0u) |
                (curveWrite ? MMS_EVALUATION_CAP_ACCESSORY_CURVE_WRITE : 0u) |
                (positiveWrite ? MMS_EVALUATION_CAP_ACCESSORY_POSITIVE_CURVE_WRITE : 0u) |
                (tail ? MMS_EVALUATION_CAP_ACCESSORY_TAIL_CURVE_WRITE : 0u);
            if ((capabilities.flags & required) != required) return MMS_E_UNSUPPORTED;
            evaluation_detail::NormalizeApiHeader(candidate.prefix_, 4);
            candidate.api_ = {motion.createAccessoryMotionSource, motion.describeAccessoryMotion,
                motion.readAccessoryMotionKeys, motion.sampleAccessoryMotion,
                transform ? world.sampleAccessoryTransform : nullptr,
                write ? range.replaceAccessoryMotionRange : nullptr,
                curveWrite ? negative.replaceNegativeAccessoryMotionCurves : nullptr,
                positiveWrite ? positive.replacePositiveAccessoryMotionCurves : nullptr,
                tail ? table.describeAccessoryTail : nullptr,
                tail ? table.replaceAccessoryTailCurves : nullptr};
            out = candidate;
            return MMS_OK;
        });
    }
public:
    static MmsResult Query(const MmsHostV1& host, EvaluationAccessoryMotionServices& out) noexcept {
        return QueryVersion(host, out, MMS_EVALUATION_SERVICE_VERSION_1_26);
    }
    static MmsResult QueryTransform(const MmsHostV1& host, EvaluationAccessoryMotionServices& out) noexcept {
        return QueryVersion(host, out, MMS_EVALUATION_SERVICE_VERSION_1_27);
    }
    static MmsResult QueryWrite(const MmsHostV1& host, EvaluationAccessoryMotionServices& out) noexcept {
        return QueryVersion(host, out, MMS_EVALUATION_SERVICE_VERSION_1_28);
    }
    static MmsResult QueryCurveWrite(const MmsHostV1& host, EvaluationAccessoryMotionServices& out) noexcept {
        return QueryVersion(host, out, MMS_EVALUATION_SERVICE_VERSION_1_29);
    }
    static MmsResult QueryPositiveCurveWrite(const MmsHostV1& host, EvaluationAccessoryMotionServices& out) noexcept {
        return QueryVersion(host, out, MMS_EVALUATION_SERVICE_VERSION_1_30);
    }
    static MmsResult QueryTail(const MmsHostV1& host, EvaluationAccessoryMotionServices& out) noexcept {
        return QueryVersion(host, out, MMS_EVALUATION_SERVICE_VERSION_1_31);
    }
    bool ready() const noexcept { return api_.create != nullptr; }
    // object is a stable accessory reference from mms.scene. Capture on the UI thread.
    MmsResult Capture(EvaluationAccessoryMotionSource& out, MmsObjectRef object,
        uint64_t maxRetainedBytes = 0) const noexcept {
        if (!ready()) return MMS_E_NOT_READY;
        if (out) return MMS_E_BUSY;
        if (!evaluation_detail::Object(object)) return MMS_E_ARGUMENT;
        const MmsEvaluationSourceQueryV1 query{evaluation_detail::Header<MmsEvaluationSourceQueryV1>(),
            object, maxRetainedBytes, 0, 0};
        MmsHandle handle = 0;
        const auto status = evaluation_detail::Call([&] { return api_.create(prefix_.context, &query, &handle); });
        if (status != MMS_OK) return status;
        if (!handle) return MMS_E_FAILED;
        out.lease_.Adopt(prefix_, handle);
        out.api_ = api_;
        return MMS_OK;
    }
};
} // namespace mms::sdk
