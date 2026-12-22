#pragma once
#include "scene_store.hpp"
#include "mesh_export_writer.hpp"
#include <mms/edit.h>
#include <mms/bone_curve_edit.h>
#include "mikumikustudio/animation_curve.hpp"
#include "mikumikustudio/evaluation_time.hpp"
#include <array>
#include <condition_variable>
#include <thread>
namespace mikumikustudio::bone_curve { class AuthoringState; }
namespace mikumikustudio::negative_frames::authoring { class KeyData; }
namespace mikumikustudio { struct BoneScenePhysicsSeed; }
namespace mikumikustudio::physics_simulation { class Store; struct PoseInputs; }

namespace mikumikustudio::plugins {
class HistoryChange;
inline constexpr uint32_t kEvaluationBoneMotion = 8u;
inline constexpr uint32_t kEvaluationMorphMotion = 16u;
inline constexpr uint32_t kEvaluationCameraMotion = 32u;
inline constexpr uint32_t kEvaluationEnvironmentMotion = 64u;
inline constexpr uint32_t kEvaluationAccessoryMotion = MMS_EVALUATION_CAP_ACCESSORY_MOTION;
inline constexpr uint32_t kCaptureCameraSampling = 1u; // Internal capture flag; scene query flags stay reserved.
inline constexpr uint32_t kCaptureAccessoryMesh = 2u;
struct CameraAuthorParent {
    MmsObjectRef model{};
    MmsId bone{};
    uint32_t kind = MMS_CAMERA_MOTION_PARENT_UNRESOLVED;
};
using CameraAuthorParents = std::map<std::pair<int, int>, CameraAuthorParent>;
// Both references belong to the frozen source. They name the same row for
// exact and clamped samples. Only sparse authors need the registered pose.
struct CameraSamplePoint {
    const MmsCameraMotionKeyV1& left;
    const MmsCameraMotionKeyV1& right;
    int32_t floor;
    uint64_t remainder, denominator;
    double Frame() const noexcept;
    MmsResult SampleRegistered(MmsCameraMotionSampleV1&) const noexcept;
};
struct CameraMotionData {
    MmsCameraMotionInfoV1 info{};
    std::vector<MmsCameraMotionKeyV1> keys;
    uint64_t keyPoolIdentity = 0;
    std::array<uint8_t, 32> nativeParentDigest{};
    bool playbackCurveOverride = false;
    bool withAuthors = false;
    std::array<uint64_t, 2> positiveAuthorStamp{};
    std::vector<std::pair<int32_t, const void*>> authorIdentities; // Owned indirectly by sampleAuthors.
    std::shared_ptr<const CameraAuthorParents> authorParents;
    // Owns only detached curve/identity data. NOT_FOUND means use the registered
    // kernel for this interval; other errors must not fall back silently.
    std::function<MmsResult(const CameraSamplePoint&, MmsCameraMotionSampleV1&)> sampleAuthors;
};
using EnvironmentKeys = std::array<std::vector<MmsEnvironmentMotionKeyV1>, 3>;
struct FrozenEnvironmentTracks;
struct EnvironmentMotionData {
    MmsEnvironmentMotionInfoV1 info{};
    EnvironmentKeys keys;
    std::array<MmsEnvironmentTailInfoV1, 3> tails{};
    std::shared_ptr<const FrozenEnvironmentTracks> tracks;
    std::function<MmsResult(const EnvironmentKeys&, const EvaluationTime&, uint32_t,
        MmsEnvironmentMotionSampleV1&)> sample;
};
struct FrozenAccessoryMotion;
struct AccessoryMotionData {
    MmsAccessoryMotionSourceInfoV1 info{};
    MmsAccessoryTailInfoV1 tail{{sizeof(MmsAccessoryTailInfoV1), 1, 0}, 0, MMS_ACCESSORY_CURVE_LEGACY};
    std::vector<MmsAccessoryMotionKeyV1> keys;
    std::shared_ptr<const FrozenAccessoryMotion> track;
    std::function<MmsResult(const EvaluationTime&, MmsAccessoryMotionPoseV1&, std::array<float, 3>* parentRest)> sample;
};
struct AccessoryMeshFrameData {
    MmsAccessoryMeshFrameInfoV1 info{};
    std::vector<MmsEvaluationMeshVertexV1> vertices;
    std::vector<std::uint32_t> indices;
    std::vector<MmsEvaluationMeshMaterialV1> materials;
};
struct MorphMotionData {
    uint64_t editRevision = 0;
    MmsMorphMotionInfoV1 info{};
    std::vector<MmsMorphMotionTrackV1> tracks;
    std::vector<MmsMorphMotionKeyV1> keys;
    uint64_t sceneRevision = 0;
};
struct BoneMotionData {
    uint64_t editRevision = 0;
    MmsBoneMotionInfoV1 info{};
    std::vector<MmsBoneMotionTrackV1> tracks;
    std::vector<MmsBoneMotionKeyV1> keys;
    std::vector<MmsBoneMotionIkV1> ik;
    std::shared_ptr<const bone_curve::AuthoringState> authored;
    // Sorted flat indices. Legacy linear rows have no owner. Keep the same
    // immutable author for both stale-write checks and worker reads.
    struct SignedAuthor {
        uint32_t keyIndex;
        std::shared_ptr<const negative_frames::authoring::KeyData> data;
        bool operator==(const SignedAuthor& other) const noexcept {
            return keyIndex == other.keyIndex && data == other.data;
        }
    };
    std::vector<SignedAuthor> negativeAuthors;
};
struct MorphMotionBatchInput {
    MmsObjectRef object;
    const MorphMotionData* motion;
    const MmsMorphMotionReplaceV1* range;
};
struct BoneMotionBatchInput {
    MmsObjectRef object;
    const BoneMotionData* motion;
    const MmsBoneMotionReplaceV1* range;
};
bool CopyBoneCurveKey(const animation_curve::Key&, MmsBoneCurveKeyV1&) noexcept;
// Built only by a trusted UI-thread host. The callback owns immutable sampling
// data; it must never capture a live model, plugin code or caller-owned memory.
struct EvaluationData {
    MmsObjectRef object{};
    uint64_t hostRevision = 0, retainedBytes = 0, boneSceneRevision = 0;
    uint32_t channels = MMS_EVALUATION_CAP_BONE_CHANNELS;
    std::vector<MmsEvaluationBoneV1> bones;
    std::function<MmsResult(uint32_t index, double frame, MmsBoneChannelsV1&)> sample;
    // Shares sample's immutable snapshot. This internal view is borrowed only
    // while the source is pinned; callers receive copied scalar keys.
    std::function<const std::array<animation_curve::Track, 9>*(uint32_t, bool&)> boneCurves;
    std::vector<MmsEvaluationMorphV1> morphs;
    std::function<MmsResult(uint32_t index, double frame, MmsMorphWeightV1&)> sampleMorph;
    std::vector<MmsEvaluationIkV1> ik;
    std::vector<MmsEvaluationSelectorV1> selectors;
    std::function<MmsResult(double frame, MmsDisplayStateV1&)> sampleVisibility;
    std::function<MmsResult(uint32_t index, double frame, MmsIkStateV1&)> sampleIk;
    std::function<MmsResult(uint32_t index, double frame, MmsParentSelectionV1&)> sampleParent;
    // Canonical parent state when supplied; otherwise adapt the legacy host
    // callback. Both public sampling versions use one validation/lease path.
    std::function<MmsResult(uint32_t index, double frame, MmsParentStateV1&)> sampleParentState;
    std::shared_ptr<const BoneMotionData> motion;
    std::shared_ptr<const MorphMotionData> morphMotion;
    std::shared_ptr<const CameraMotionData> cameraMotion;
    std::shared_ptr<const EnvironmentMotionData> environmentMotion;
    std::shared_ptr<const AccessoryMotionData> accessoryMotion;
    std::function<MmsResult(double, const float*, uint64_t, AccessoryMeshFrameData&)> sampleAccessoryMesh;
    uint64_t accessoryMeshCacheRevision = 0;
    uint32_t accessoryMeshSlot = UINT32_MAX;
};
// Trusted host data. Both scene payloads hold the same immutable identity map;
// each payload's retainedBytes accounts that map independently.
struct EvaluationSceneModelData {
    MmsObjectRef object{};
    std::vector<MmsId> bones;
    uint32_t slot = UINT32_MAX;
};
using EvaluationSceneModels = std::vector<EvaluationSceneModelData>;
using EvaluationMaterialIds = std::vector<std::vector<MmsId>>;
struct EvaluationSceneFrameData {
    std::shared_ptr<const EvaluationSceneModels> models;
    std::vector<uint8_t> visibility;
    uint64_t retainedBytes = 0;
    std::function<MmsResult(uint32_t model, uint32_t bone, MmsEvaluationScenePoseV1&)> sample;
    std::function<bool(uint32_t model, uint32_t bone, bool&)> physicsDisabled;
    std::function<MmsResult(uint32_t model, uint32_t bone, MmsBoneMotionKeyV1&)> readBakedBoneKey;
    std::function<MmsResult(uint32_t model, uint32_t index, MmsEvaluationImpulseV1*, uint32_t*)> readImpulse;
    std::vector<uint32_t> meshVertexCounts;
    std::vector<uint32_t> meshAdditionalUvCounts;
    std::function<MmsResult(uint32_t model, uint32_t vertex, MmsEvaluationMeshVertexV1&)> meshVertex;
    std::shared_ptr<const EvaluationMaterialIds> materialIds;
    std::function<MmsResult(uint32_t model, uint32_t material, MmsEvaluationMaterialV1&)> material;
};
struct EvaluationSceneSourceData {
    std::shared_ptr<const EvaluationSceneModels> models;
    uint64_t hostRevision = 0, retainedBytes = 0;
    uint64_t sceneGeneration = 0, sceneRevision = 0;
    std::function<MmsResult(uint32_t model, MmsEvaluationMeshInfoV1&)> meshInfo;
    std::function<MmsResult(uint32_t model, uint32_t index, uint32_t&)> meshIndex;
    std::function<MmsResult(uint32_t model, uint32_t material, MmsEvaluationMeshMaterialV1&)> meshMaterial;
    std::function<MmsResult(uint32_t model, uint32_t vertex, MmsEvaluationMeshVertexV1&)> meshBindVertex;
    std::shared_ptr<const EvaluationMaterialIds> materialIds;
    std::function<MmsResult(uint32_t,uint32_t,MmsEvaluationMaterialReferencesV1&)> references;
    std::function<MmsResult(uint32_t,MmsEvaluationToonTableV1&)> toonTable;
    std::function<MmsResult(const EvaluationTime&, uint64_t maxFrameBytes,
        uint64_t maxWorkspaceBytes, std::shared_ptr<const EvaluationSceneFrameData>&)> evaluate;
    std::function<MmsResult(const EvaluationTime&, uint64_t maxFrameBytes, uint64_t maxWorkspaceBytes,
        std::shared_ptr<const EvaluationSceneFrameData>&, const std::vector<BoneScenePhysicsSeed>*)> evaluatePhysics;
};
class EvaluationStore {
    friend class physics_simulation::Store;
public:
    struct Client {
        EvaluationStore* owner = nullptr; // Set once before publication.
        physics_simulation::Store* simulation = nullptr;
        const void* simulationOwner = nullptr;
        bool retired = false;
        uint32_t handles = 0, active = 0;
        uint64_t bytes = 0;
        uint64_t workspaceBytes = 0;
        bool exportingMesh = false;
        MmsHandle meshJob = 0;
        uint32_t sampleJobs = 0;
        Client() = default;
        Client(const Client&) = delete;
        Client& operator=(const Client&) = delete;
    };
    using Capture = std::function<MmsResult(const MmsEvaluationSourceQueryV1&,
        uint64_t maxBytes, std::shared_ptr<const EvaluationData>&)>;
    explicit EvaluationStore(Capture);
    using CaptureChannels = std::function<MmsResult(const MmsEvaluationSourceQueryV1&,
        uint32_t channels, uint64_t maxBytes, std::shared_ptr<const EvaluationData>&)>;
    using CaptureScene = std::function<MmsResult(const MmsEvaluationSceneQueryV1&,
        uint64_t maxBytes, std::shared_ptr<const EvaluationSceneSourceData>&)>;
    using CaptureSignedScene = std::function<MmsResult(uint32_t kind,
        uint64_t maxBytes, std::shared_ptr<const EvaluationSceneSourceData>&)>;
    using ReplaceBoneMotion = std::function<MmsResult(MmsObjectRef, const BoneMotionData&,
        const MmsBoneMotionReplaceV1&, bool signedRange, std::shared_ptr<HistoryChange>* staged)>;
    using ReplaceBoneMotionBatch = std::function<MmsResult(const std::vector<BoneMotionBatchInput>&,
        std::shared_ptr<HistoryChange>*)>;
    using StageMotionBatch = std::function<MmsResult(const std::vector<BoneMotionBatchInput>&,
        const std::vector<MorphMotionBatchInput>&, std::shared_ptr<HistoryChange>&)>;
    using BoneCurveEditor = std::function<MmsResult(const EvaluationData&, uint32_t,
        const MmsBoneCurveHandleV1&, MmsBoneCurvePreviewV1&, std::shared_ptr<HistoryChange>*)>;
    using OpenAlembic = decltype(&CreateAlembicWriter);
    using OpenAccessoryCache = decltype(&CreateAccessoryProjectCacheWriter);
    using SamplePlaybackCache = std::function<MmsResult(const MmsPlaybackProjectMeshCacheRequestV1&,
        const ProjectMeshCachePublication&, const std::vector<uint32_t>&, MeshExportWriter&)>;
    using CacheRevision = uint64_t (*)();
    using PublishProjectCache = std::function<MmsResult(const std::filesystem::path&, const ProjectMeshCachePublication&)>;
    using ReplaceMorphMotion = std::function<MmsResult(MmsObjectRef, const MorphMotionData&,
        const MmsMorphMotionReplaceV1&, std::shared_ptr<HistoryChange>* staged)>;
    using ReplaceCameraMotion = std::function<MmsResult(const CameraMotionData&, const MmsCameraMotionReplaceV1&)>;
    using ReplaceCameraCurves = std::function<MmsResult(const CameraMotionData&, const MmsCameraCurveReplaceV1&)>;
    using ReplacePositiveCameraCurves = std::function<MmsResult(const CameraMotionData&, const MmsPositiveCameraCurvesV1&)>;
    using ReplaceEnvironmentMotion = std::function<MmsResult(const EnvironmentMotionData&, const MmsEnvironmentMotionReplaceV1&)>;
    using ReplaceEnvironmentCurves = std::function<MmsResult(const EnvironmentMotionData&, const MmsEnvironmentCurveReplaceV1&)>;
    using ReplacePositiveEnvironmentCurves = std::function<MmsResult(const EnvironmentMotionData&, const MmsPositiveEnvironmentCurvesV1&)>;
    using ReplaceEnvironmentTail = std::function<MmsResult(const EnvironmentMotionData&, const MmsEnvironmentTailEditV1&)>;
    using ReplaceAccessoryMotion = std::function<MmsResult(const AccessoryMotionData&, const MmsAccessoryMotionReplaceV1&)>;
    using ReplaceAccessoryCurves = std::function<MmsResult(const AccessoryMotionData&, const MmsAccessoryCurveReplaceV1&)>;
    using ReplaceAccessoryTail = std::function<MmsResult(const AccessoryMotionData&, const MmsAccessoryTailEditV1&)>;
    using ReplacePositiveAccessoryCurves = std::function<MmsResult(const AccessoryMotionData&, const MmsPositiveAccessoryCurvesV1&)>;
    explicit EvaluationStore(CaptureChannels, uint32_t supportedChannels = 3, CaptureScene scene = {},
        CaptureScene meshScene = {}, CaptureScene materialScene = {}, CaptureScene referenceScene = {},
        ReplaceBoneMotion replaceMotion = {}, ReplaceMorphMotion replaceMorphMotion = {},
        ReplaceCameraMotion replaceCameraMotion = {}, ReplaceCameraCurves replaceCameraCurves = {},
        ReplacePositiveCameraCurves replacePositiveCameraCurves = {}, CaptureSignedScene signedScene = {},
        ReplaceEnvironmentMotion replaceEnvironmentMotion = {}, ReplaceEnvironmentCurves replaceEnvironmentCurves = {},
        ReplacePositiveEnvironmentCurves replacePositiveEnvironmentCurves = {}, ReplaceEnvironmentTail replaceEnvironmentTail = {},
        ReplaceAccessoryMotion replaceAccessoryMotion = {}, ReplaceAccessoryCurves replaceAccessoryCurves = {},
        ReplacePositiveAccessoryCurves replacePositiveAccessoryCurves = {}, ReplaceAccessoryTail replaceAccessoryTail = {},
        ReplaceBoneMotionBatch replaceBoneMotionBatch = {}, OpenAlembic openAlembic = nullptr,
        OpenAlembic openProjectCache = nullptr, CacheRevision cacheRevision = nullptr, PublishProjectCache publishProjectCache = {},
        bool accessoryMesh = false, OpenAccessoryCache openAccessoryCache = nullptr, SamplePlaybackCache samplePlaybackCache = {},
        StageMotionBatch stageMotionBatch = {}, BoneCurveEditor boneCurveEditor = {});
    ~EvaluationStore();
    EvaluationStore(const EvaluationStore&) = delete;
    EvaluationStore& operator=(const EvaluationStore&) = delete;
    MmsEvaluationApiV1 Api(Client&);
    bool SupportsAccessoryMesh() const noexcept { return accessoryMesh_ && SupportsAccessoryMotion(); }
    // Trusted host visitor: must not retain the frame, reenter the store or call plugin code.
    MmsResult UsePhysicsFrame(Client&, MmsHandle, uint64_t generation, uint64_t revision,
        const std::function<MmsResult(const EvaluationSceneFrameData&)>&);
    MmsResult EvaluatePhysicsFrame(Client&, const MmsEvaluationFrameQueryV1*, MmsHandle*,
        const physics_simulation::PoseInputs&);
    MmsResult ReadBakedBoneKey(Client&, MmsHandle, uint32_t model, uint32_t bone, MmsBoneMotionKeyV1*);
    bool SupportsAccessoryTailCurveWrite() const noexcept {
        return SupportsPositiveAccessoryCurveWrite() && bool(replaceAccessoryTail_);
    }
    bool SupportsPositiveAccessoryCurveWrite() const noexcept {
        return SupportsAccessoryCurveWrite() && bool(replacePositiveAccessoryCurves_);
    }
    bool SupportsAccessoryCurveWrite() const noexcept { return SupportsAccessoryMotionWrite() && bool(replaceAccessoryCurves_); }
    bool SupportsAccessoryMotionWrite() const noexcept { return SupportsAccessoryMotion() && bool(replaceAccessoryMotion_); }
    bool SupportsAccessoryMotion() const noexcept {
        return SupportsEnvironmentTail() && (supportedChannels_ & kEvaluationAccessoryMotion) != 0;
    }
    bool SupportsCameraMotion() const noexcept { return (supportedChannels_ & kEvaluationCameraMotion) != 0; }
    bool SupportsCameraMotionWrite() const noexcept { return SupportsCameraMotion() && bool(replaceCameraMotion_); }
    bool SupportsCameraCurveWrite() const noexcept { return SupportsCameraMotionWrite() && bool(replaceCameraCurves_); }
    bool SupportsPositiveCameraCurveWrite() const noexcept { return SupportsCameraCurveWrite() && bool(replacePositiveCameraCurves_); }
    bool SupportsCameraTransform() const noexcept { return SupportsPositiveCameraCurveWrite() && bool(captureScene_); }
    bool SupportsSignedScene() const noexcept { return SupportsCameraTransform() && bool(captureSignedScene_); }
    bool SupportsEnvironmentMotion() const noexcept {
        return SupportsSignedScene() && (supportedChannels_ & kEvaluationEnvironmentMotion) != 0;
    }
    bool SupportsEnvironmentMotionWrite() const noexcept {
        return SupportsEnvironmentMotion() && bool(replaceEnvironmentMotion_);
    }
    bool SupportsEnvironmentCurveWrite() const noexcept {
        return SupportsEnvironmentMotionWrite() && bool(replaceEnvironmentCurves_);
    }
    bool SupportsPositiveEnvironmentCurveWrite() const noexcept {
        return SupportsEnvironmentCurveWrite() && bool(replacePositiveEnvironmentCurves_);
    }
    bool SupportsEnvironmentTail() const noexcept {
        return SupportsPositiveEnvironmentCurveWrite() && bool(replaceEnvironmentTail_);
    }
    bool SupportsMotionWrite() const noexcept { return bool(replaceMotion_); }
    bool SupportsBoneCurveEdit() const noexcept { return bool(boneCurveEditor_); }
    MmsResult PreviewBoneCurve(Client&, MmsHandle, const MmsBoneCurveHandleV1*, MmsBoneCurvePreviewV1*);
    MmsResult StageBoneCurve(Client&, MmsHandle, const MmsBoneCurveHandleV1*, std::shared_ptr<HistoryChange>&);
    bool SupportsMorphMotionWrite() const noexcept { return bool(replaceMorphMotion_); }
    bool SupportsMotionBatch() const noexcept { return bool(stageMotionBatch_); }
    MmsResult StageCombinedMotion(Client&, const MmsMotionBatchV1*, std::shared_ptr<HistoryChange>&);
    bool SupportsBoneMotionBatch() const noexcept { return bool(replaceBoneMotionBatch_); }
    bool SupportsMeshExport() const noexcept { return openAlembic_ != nullptr; }
    bool SupportsProjectMeshCache() const noexcept { return openProjectCache_ && cacheRevision_ && publishProjectCache_; }
    bool SupportsAccessoryProjectCache() const noexcept {
        return SupportsProjectMeshCache() && SupportsAccessoryMesh() && openAccessoryCache_;
    }
    bool SupportsPlaybackProjectCache() const noexcept { return SupportsAccessoryProjectCache() && bool(samplePlaybackCache_); }
    MmsMeshExportApiV1 MeshExportApi(Client&) noexcept;
    MmsResult WriteMotionBatch(Client&, const MmsBoneMotionBatchV1*, std::shared_ptr<HistoryChange>*, bool signedRange = false);
    MmsResult StageMotion(Client& client, MmsHandle source, const MmsBoneMotionReplaceV1* edit,
        std::shared_ptr<HistoryChange>& out) { return ReplaceMotion(client, source, edit, true, &out); }
    MmsResult StageMorphMotion(Client& client, MmsHandle source, const MmsMorphMotionReplaceV1* edit,
        std::shared_ptr<HistoryChange>& out) { return ReplaceMorphRange(client, source, edit, &out); }
    // Retire rejects new operations except release. Existing source handles
    // and admitted calls pin the client until plugins drain them and join work.
    void Retire(Client&) noexcept;
    bool HasLeases(Client&) const;
private:
    struct Payload;
    struct MeshJob;
    struct SampleJob;
    struct Entry { Client* owner; std::shared_ptr<const Payload> data; };
    Capture capture_;
    CaptureChannels captureChannels_;
    CaptureScene captureScene_;
    CaptureScene captureMeshScene_;
    CaptureScene captureMaterialScene_;
    CaptureScene captureReferenceScene_;
    CaptureSignedScene captureSignedScene_;
    ReplaceBoneMotion replaceMotion_;
    ReplaceMorphMotion replaceMorphMotion_;
    ReplaceCameraMotion replaceCameraMotion_;
    ReplaceCameraCurves replaceCameraCurves_;
    ReplacePositiveCameraCurves replacePositiveCameraCurves_;
    ReplaceEnvironmentMotion replaceEnvironmentMotion_;
    ReplaceEnvironmentCurves replaceEnvironmentCurves_;
    ReplacePositiveEnvironmentCurves replacePositiveEnvironmentCurves_;
    ReplaceEnvironmentTail replaceEnvironmentTail_;
    ReplaceAccessoryMotion replaceAccessoryMotion_;
    ReplaceAccessoryCurves replaceAccessoryCurves_;
    ReplacePositiveAccessoryCurves replacePositiveAccessoryCurves_;
    ReplaceAccessoryTail replaceAccessoryTail_;
    ReplaceBoneMotionBatch replaceBoneMotionBatch_;
    StageMotionBatch stageMotionBatch_;
    BoneCurveEditor boneCurveEditor_;
    MmsResult EditBoneCurve(Client&, MmsHandle, const MmsBoneCurveHandleV1*, MmsBoneCurvePreviewV1&,
        std::shared_ptr<HistoryChange>*);
    OpenAlembic openAlembic_ = nullptr;
    OpenAlembic openProjectCache_ = nullptr;
    OpenAccessoryCache openAccessoryCache_ = nullptr;
    SamplePlaybackCache samplePlaybackCache_;
    CacheRevision cacheRevision_ = nullptr;
    PublishProjectCache publishProjectCache_;
    bool accessoryMesh_ = false;
    uint32_t supportedChannels_ = MMS_EVALUATION_CAP_BONE_CHANNELS;
    DWORD thread_ = GetCurrentThreadId();
    mutable std::mutex mutex_;
    std::map<MmsHandle, Entry> sources_;
    std::map<MmsHandle, std::unique_ptr<MeshJob>> meshJobs_;
    std::condition_variable meshWake_;
    std::thread meshWorker_;
    bool meshStopping_ = false;
    std::map<MmsHandle, std::unique_ptr<SampleJob>> sampleJobs_;
    std::condition_variable sampleWake_;
    std::thread sampleWorker_;
    bool sampleStopping_ = false;
    uint64_t next_ = (uint64_t(1) << 62) | 1u, captureId_ = 1, totalBytes_ = 0;
    uint64_t totalWorkspaceBytes_ = 0;
    bool acquiring_ = false;
    MmsResult Capabilities(Client&, MmsEvaluationCapsV1*, uint32_t extra = 0);
    static MmsResult MMS_CALL UnifiedCapabilities(void*, MmsEvaluationCapsV1*);
    MmsResult Create(Client&, const MmsEvaluationSourceQueryV1*, MmsHandle*);
    MmsResult CreateChannels(Client&, const MmsEvaluationSourceQueryV1*, uint32_t, MmsHandle*,
        bool motion = false, uint32_t captureFlags = 0);
    enum class MotionRecord { Info, Track, Keys, Ik, EnvironmentTail, AccessoryTail };
    MmsResult ReadMotion(Client&, MmsHandle, MotionRecord, uint32_t first, uint32_t count, void*);
    MmsResult ReadMorphMotion(Client&, MmsHandle, MotionRecord, uint32_t first, uint32_t count, void*);
    MmsResult ReadCameraMotion(Client&, MmsHandle, MotionRecord, uint32_t first, uint32_t count, void*);
    MmsResult ReadEnvironmentMotion(Client&, MmsHandle, MotionRecord, uint32_t track, uint32_t first,
        uint32_t count, void*);
    MmsResult SampleEnvironmentMotion(Client&, MmsHandle, MmsTime, uint32_t flags, MmsEnvironmentMotionSampleV1*);
    MmsResult ReadAccessoryMotion(Client&, MmsHandle, MotionRecord, uint32_t first, uint32_t count, void*);
    MmsResult SampleAccessoryMotion(Client&, MmsHandle, MmsTime, MmsAccessoryMotionPoseV1*);
    MmsResult SampleAccessoryTransform(Client&, MmsHandle, MmsHandle, MmsTime, MmsAccessoryTransformV1*);
    MmsResult AccessoryPlacement(const Payload&, const Payload*, const EvaluationTime&, MmsAccessoryTransformV1&);
    MmsResult SampleAccessoryMesh(Client&, const MmsAccessoryMeshSampleQueryV1*, MmsHandle*);
    MmsResult DescribeAccessoryMeshFrame(Client&, MmsHandle, MmsAccessoryMeshFrameInfoV1*);
    template<class Row> MmsResult ReadAccessoryMesh(Client&, MmsHandle, uint32_t, uint32_t, Row*,
        std::vector<Row> AccessoryMeshFrameData::*);
    MmsResult ReplaceAccessoryRange(Client&, MmsHandle, const MmsAccessoryMotionReplaceV1*);
    MmsResult ReplaceNegativeAccessoryCurves(Client&, MmsHandle, const MmsAccessoryCurveReplaceV1*);
    MmsResult ReplacePositiveAccessoryTrack(Client&, MmsHandle, const MmsPositiveAccessoryCurvesV1*);
    MmsResult ReplaceAccessoryTailCurves(Client&, MmsHandle, const MmsAccessoryTailEditV1*);
    MmsResult MatchTransformFrame(Client&, MmsHandle, MmsTime normalized, const Payload& source,
        uint64_t generation, uint64_t revision, std::shared_ptr<const Payload>& frame);
    MmsResult SampleCameraMotion(Client&, MmsHandle, MmsTime, MmsCameraMotionSampleV1*);
    MmsResult SampleCameraTransform(Client&, MmsHandle, MmsHandle, MmsTime, MmsCameraTransformV1*);
    MmsResult ReplaceMotion(Client&, MmsHandle, const MmsBoneMotionReplaceV1*, bool signedRange = false,
        std::shared_ptr<HistoryChange>* staged = nullptr);
    MmsResult ReplaceMorphRange(Client&, MmsHandle, const MmsMorphMotionReplaceV1*,
        std::shared_ptr<HistoryChange>* staged = nullptr);
    MmsResult ReplaceCameraRange(Client&, MmsHandle, const MmsCameraMotionReplaceV1*);
    MmsResult ReplaceEnvironmentRange(Client&, MmsHandle, const MmsEnvironmentMotionReplaceV1*);
    MmsResult ReplaceNegativeEnvironmentCurves(Client&, MmsHandle, const MmsEnvironmentCurveReplaceV1*);
    MmsResult ReplacePositiveEnvironmentTrack(Client&, MmsHandle, const MmsPositiveEnvironmentCurvesV1*);
    MmsResult ReplaceEnvironmentTailCurves(Client&, MmsHandle, const MmsEnvironmentTailEditV1*);
    MmsResult ReplaceNegativeCameraCurves(Client&, MmsHandle, const MmsCameraCurveReplaceV1*);
    MmsResult ReplacePositiveCameraTrack(Client&, MmsHandle, const MmsPositiveCameraCurvesV1*);
    template<class Write> MmsResult WriteMotion(Client&, MmsHandle, uint32_t channel, Write&&);
    MmsResult Describe(Client&, MmsHandle, MmsEvaluationSourceInfoV1*);
    MmsResult DescribeChannels(Client&, MmsHandle, MmsEvaluationSourceInfoV1*);
    MmsResult BoneAt(Client&, MmsHandle, uint32_t, MmsEvaluationBoneV1*);
    MmsResult MorphAt(Client&, MmsHandle, uint32_t, MmsEvaluationMorphV1*);
    MmsResult Sample(Client&, MmsHandle, MmsId, MmsTime, MmsBoneChannelsV1*);
    MmsResult SampleMorph(Client&, MmsHandle, MmsId, MmsTime, MmsMorphWeightV1*);
    MmsResult DescribeDisplay(Client&, MmsHandle, MmsEvaluationSourceInfoV1*);
    MmsResult IkAt(Client&, MmsHandle, uint32_t, MmsEvaluationIkV1*);
    MmsResult SelectorAt(Client&, MmsHandle, uint32_t, MmsEvaluationSelectorV1*);
    MmsResult SampleVisibility(Client&, MmsHandle, MmsTime, MmsDisplayStateV1*);
    MmsResult SampleIk(Client&, MmsHandle, uint32_t, MmsTime, MmsIkStateV1*);
    MmsResult SampleParent(Client&, MmsHandle, uint32_t, MmsTime, MmsParentSelectionV1*);
    MmsResult SampleParentState(Client&, MmsHandle, uint32_t, MmsTime, MmsParentStateV1*);
    MmsResult ReadDisplay(Client&, MmsHandle, uint32_t kind, uint32_t index, MmsTime, void*);
    MmsResult SceneCapabilities(Client&, MmsEvaluationSceneCapsV1*);
    MmsResult CreateScene(Client&, const MmsEvaluationSceneQueryV1*, MmsHandle*, uint32_t kind = 0,
        bool signedScene = false);
    MmsResult MeshCapabilities(Client&, MmsEvaluationMeshCapsV1*);
    MmsResult DescribeMesh(Client&, MmsHandle, uint32_t, MmsEvaluationMeshInfoV1*);
    MmsResult ReadMesh(Client&, MmsHandle, uint32_t, uint32_t, uint32_t, void*, uint32_t);
    MmsResult MaterialCapabilities(Client&, MmsEvaluationMaterialCapsV1*);
    MmsResult MaterialAt(Client&, MmsHandle, uint32_t, uint32_t, MmsEvaluationMaterialIdV1*);
    MmsResult ExportAlembic(Client&, const MmsAlembicExportV1*, const MmsMeshExportCallbacksV1*,
        MmsMeshExportResultV1*, MeshJob* job = nullptr);
    template<uint32_t Flags> static MmsResult MMS_CALL MeshExportCapabilities(void*, MmsMeshExportCapsV1*) noexcept;
    template<auto Method, class... Args> static MmsResult MMS_CALL MeshJobCall(void*, Args...) noexcept;
    MmsResult SubmitMeshJob(Client&, const MmsAlembicExportV1*, MmsHandle*);
    MmsResult SubmitPhysicsMeshJob(Client&, const MmsSimulatedAlembicExportV1*, MmsHandle*);
    MmsResult SubmitProjectMeshCache(Client&, const MmsProjectMeshCacheRequestV1*, MmsHandle*);
    MmsResult SubmitAccessoryProjectMeshCache(Client&, const MmsAccessoryProjectMeshCacheRequestV1*, MmsHandle*);
    MmsResult PreparePlaybackProjectMeshCache(Client&, const MmsPlaybackProjectMeshCacheRequestV1*, MmsHandle*);
    MmsResult ExportAccessoryProjectCache(MeshJob&, MmsMeshExportResultV1&);
    MmsResult PublishProjectMeshCache(Client&, MmsHandle);
    MmsResult EnqueueMeshJob(Client&, const MmsAlembicExportV1*, MmsHandle*, const MmsSimulatedAlembicExportV1*, bool cache = false);
    MmsResult CheckMeshJobCapacity(const Client&, bool cache, size_t retainedCount) const;
    MmsResult QueueMeshJob(Client&, std::unique_ptr<MeshJob>, const std::vector<std::shared_ptr<const Payload>>&, MmsHandle*);
    MmsResult QueryMeshJob(Client&, MmsHandle, MmsMeshExportJobInfoV1*);
    MmsResult CancelMeshJob(Client&, MmsHandle);
    MmsResult ReleaseMeshJob(Client&, MmsHandle);
    void RunMeshJobs() noexcept;
    MmsResult ReferenceCapabilities(Client&, MmsEvaluationReferenceCapsV1*);
    MmsResult ReadReference(Client&, MmsHandle, uint32_t, uint32_t, void*, bool);
    void FinishMeshRead(std::shared_ptr<const Payload>&, Client&, uint64_t workspace) noexcept;
    MmsResult DescribeScene(Client&, MmsHandle, MmsEvaluationSceneInfoV1*);
    MmsResult SceneModelAt(Client&, MmsHandle, uint32_t, MmsEvaluationSceneModelV1*);
    MmsResult SceneBoneAt(Client&, MmsHandle, uint32_t, uint32_t, MmsEvaluationSceneBoneV1*);
    MmsResult EvaluateFrame(Client&, const MmsEvaluationFrameQueryV1*, MmsHandle*, bool signedScene = false,
        const physics_simulation::PoseInputs* physics = nullptr, SampleJob* batch = nullptr);
    MmsResult SampleCapabilities(Client&, MmsSampleCapsV1*);
    MmsResult RequestSamples(Client&, const MmsSampleRequestV1*, MmsHandle*);
    MmsResult QuerySamples(Client&, MmsHandle, MmsSampleJobInfoV1*);
    MmsResult ReadSample(Client&, MmsHandle, uint32_t, MmsSampleResultV1*);
    MmsResult StopSamples(Client&, MmsHandle, bool release);
    SampleJob* FindSamples(Client&, MmsHandle);
    void SampleWorker();
    void DestroySamples(std::unique_ptr<SampleJob>);
    void RetireSamples(Client&, std::unique_lock<std::mutex>&);
    MmsResult InspectPhysicsBakeSource(Client&, MmsHandle, uint64_t generation, uint64_t revision,
        bool needsSigned, std::shared_ptr<const EvaluationSceneModels>&);
    MmsResult DescribeFrame(Client&, MmsHandle, MmsEvaluationFrameInfoV1*);
    MmsResult FrameModelAt(Client&, MmsHandle, uint32_t, MmsEvaluationSceneModelV1*);
    MmsResult ReadBonePose(Client&, MmsHandle, uint32_t, uint32_t, MmsEvaluationScenePoseV1*);
    MmsResult ReadBonePoses(Client&, MmsHandle, uint32_t, uint32_t, uint32_t, MmsEvaluationScenePoseV1*);
    MmsResult SampleBones(Client&, MmsHandle, const MmsId*, uint32_t, MmsTime, MmsBoneChannelsV1*);
    MmsResult SampleMorphs(Client&, MmsHandle, const MmsId*, uint32_t, MmsTime, MmsMorphWeightV1*);
    MmsResult QueryData(Client&, MmsHandle, uint32_t, MmsString, void*, uint32_t);
    MmsResult FrameImpulse(Client&, MmsHandle, uint32_t, uint32_t, MmsEvaluationImpulseV1*, uint32_t*);
    MmsResult Retain(Client&, MmsHandle, MmsHandle*);
    MmsResult Release(Client&, MmsHandle);
};
}
