#include "scene_identity.hpp"
#include "scene_element_identity.hpp"
#include "scene_live_index.hpp"
#include "scene_geometry.hpp"
#include "scene_definitions.hpp"
#include "scene_history.hpp"
#include "mikumikustudio/plugin_scene.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/bone_layout.hpp"
#include "mikumikustudio/accessory_layout.hpp"
#include "mikumikustudio/text_encoding.hpp"
#include "mikumikustudio/texture_lookup.hpp"
#include "mikumikustudio/pmm_extension.hpp"
#include "mikumikustudio/runtime_log.hpp"
#include "mikumikustudio/build_profile.hpp"
#if !MMD_ORIGINAL_PROFILE
#include "scene_object_history.hpp"
#include "native_pose_scope.hpp"
#include "local_pose_host.hpp"
#include "local_bone_sample.hpp"
#include "native_bone_registration.hpp"
#include "native_bone_curve_write.hpp"
#include "native_model_keys.hpp"
#include "native_morph_keys.hpp"
#include "native_signed_key_delete.hpp"
#include "native_global_key_delete.hpp"
#include "native_history_commands.hpp"
#include "native_curve_write.hpp"
#include "legacy_scene_history.hpp"
#include "history_runtime.hpp"
#include "evaluation_store.hpp"
#include "scene_digest.hpp"
#include "scene_resource_budget.hpp"
#include "physics_simulation.hpp"
#include "../physics/physics_world_snapshot.hpp"
#include "mikumikustudio/physics_scene.hpp"
#include "mikumikustudio/scene_sampling.hpp"
#include "mikumikustudio/alembic_export.hpp"
#include "mikumikustudio/pmx21.hpp"
#include "mikumikustudio/bone_key_pool.hpp"
#include "mikumikustudio/key_pool.hpp"
#include "mikumikustudio/animation_curve_host.hpp"
#include "mikumikustudio/bone_curve.hpp"
#include "mikumikustudio/bone_motion_snapshot.hpp"
#include "mikumikustudio/display_capacity.hpp"
#include "mikumikustudio/frame_limits.hpp"
#include "mikumikustudio/negative_frames.hpp"
#include "mikumikustudio/morph_curve.hpp"
#include "mikumikustudio/morph_definition_snapshot.hpp"
#include "mikumikustudio/pmx21_morph.hpp"
#include "mikumikustudio/display_motion_snapshot.hpp"
#include "mikumikustudio/bone_scene_evaluation.hpp"
#include "mikumikustudio/mesh_scene_evaluation.hpp"
#include "../io/mesh_cache_history.hpp"
#include "../io/mesh_bake_replay.hpp"
#include "../render/mesh_bake_geometry.hpp"
#include "mikumikustudio/native_mesh_types.hpp"
#include "mikumikustudio/mesh_definition_snapshot.hpp"
#include "mikumikustudio/bone_transform_context.hpp"
#include "../animation/negative_key_sampling.hpp"
#include "../animation/bone_curve_limits.hpp"
#include "../animation/value_handle.hpp"
#include "../animation/camera_distance.hpp"
#include "../animation/negative_history.hpp"
#include "../animation/accessory_key_sampling.hpp"
#endif
#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <map>
#include <limits>
#include <new>
#include <set>
#include <tuple>
#if !MMD_ORIGINAL_PROFILE
#include "timeline_view_host.inc"
#include "timeline_selection_host.inc"
#endif

namespace mikumikustudio::plugins {
namespace {
constexpr char identityKey[] = "org.mikumikustudio.plugin.objectIdentity.v1";
SceneIdentity identities;
uint64_t revision = 1;
#if !MMD_ORIGINAL_PROFILE
MmsResult ReadEditRevision(MMDApp* app, uint64_t& revision) {
    if (auto* history = BoneCommandHistory(app)) return history->Revision(revision);
    return MMS_OK;
}

MmsResult ReadEvaluationRevision(MMDApp* app, uint64_t& revision) {
    if (auto* bound = BoundNativePoseHistory(app)) {
        if (auto status = bound->CheckNativeNavigation()) return status;
    }
    return ReadEditRevision(app, revision);
}

MmsResult CheckMotionEditRevision(MMDApp& app, uint64_t expected) {
    uint64_t current = 0;
    if (auto status = ReadEditRevision(&app, current)) return status;
    return current == expected ? MMS_OK : MMS_E_STALE;
}

void ChargeBoneMotion(uint64_t& bytes, uint64_t count, size_t stride, uint64_t limit) {
    if (bytes > limit || count > (limit - bytes) / stride) throw std::length_error("bone motion source budget");
    bytes += count * stride;
}

template<class T> void AppendMotionRecord(std::vector<T>& records, const T& value, uint64_t& bytes, uint64_t limit) {
    const auto capacity = records.capacity();
    if (records.size() == capacity && sizeof(T) > limit - bytes) throw std::length_error("bone motion source budget");
    records.push_back(value);
    ChargeBoneMotion(bytes, records.capacity() - capacity, sizeof(T), limit);
}

#include "environment_capture.inc"

struct SignedMotionKey {
    int bone;
    MmsBoneMotionKeyV1 key;
    negative_frames::authoring::Ptr author;
    uint64_t authorBytes;
};

MmsResult CaptureBoneMotion(MMDApp& app, const unsigned char* source, uint64_t limit,
                           EvaluationData& data) {
    static_assert(sizeof(MmsBoneMotionKeyV1) == 168, "motion digest record layout");
    const auto& model = *mdl::Mdl(source);
    const auto capacity = mdl::BoneKeyCapacity(model);
    if (model.boneCount > capacity || capacity > INT32_MAX ||
        (model.boneCount && (!model.boneTable || !model.boneKeys || !model.boneSelection)) ||
        (model.ikChainCount && !model.ikChains)) return MMS_E_NOT_READY;
    uint64_t bytes = sizeof(EvaluationData) + sizeof(BoneMotionData) + 256;
    ChargeBoneMotion(bytes, model.boneCount, sizeof(MmsBoneMotionTrackV1), limit);
    ChargeBoneMotion(bytes, model.ikChainCount, sizeof(MmsBoneMotionIkV1), limit);
    auto motion = std::make_shared<BoneMotionData>();
    motion->tracks.resize(model.boneCount);
    motion->ik.resize(model.ikChainCount);
    ChargeBoneMotion(bytes, motion->tracks.capacity() - model.boneCount, sizeof(MmsBoneMotionTrackV1), limit);
    ChargeBoneMotion(bytes, motion->ik.capacity() - model.ikChainCount, sizeof(MmsBoneMotionIkV1), limit);

    struct SignedKeys {
        std::vector<SignedMotionKey> rows;
        uint64_t bytes = 0, limit;
    } signedKeys{{}, 0, limit - bytes};
    negative_frames::VisitRegisteredBoneKeys(app, source, &signedKeys,
        [](void* context, const negative_frames::RegisteredBoneKey& source) {
        auto& signedKeys = *static_cast<SignedKeys*>(context);
        SignedMotionKey row{source.bone, {}, source.authorIdentity, source.authorBytes};
        auto& key = row.key;
        key.h = Header<MmsBoneMotionKeyV1>();
        key.frame = source.frame;
        key.flags = (source.selected ? MMS_MOTION_KEY_SELECTED : 0u) |
            (source.nativeControls ? MMS_MOTION_KEY_NATIVE_CONTROLS : 0u) |
            (source.physicsKnown ? MMS_MOTION_KEY_PHYSICS_KNOWN : 0u) |
            (source.physicsDisabled ? MMS_MOTION_KEY_PHYSICS_DISABLED : 0u);
        for (double value : source.values) if (!std::isfinite(value)) throw std::invalid_argument("invalid signed bone key value");
        std::copy_n(source.values.begin(), 3, key.position);
        std::copy_n(source.values.begin() + 3, 4, key.rotation);
        std::copy_n(source.values.begin() + 7, 9, key.scale);
        std::copy(source.interpolation.begin(), source.interpolation.end(), key.interpolation);
        std::copy(source.scaleInterpolation.begin(), source.scaleInterpolation.end(), key.scaleInterpolation);
        AppendMotionRecord(signedKeys.rows, row, signedKeys.bytes, signedKeys.limit);
    });
    std::sort(signedKeys.rows.begin(), signedKeys.rows.end(), [](const auto& a, const auto& b) {
        return std::tie(a.bone, a.key.frame) < std::tie(b.bone, b.key.frame);
    });

    auto negative = signedKeys.rows.begin();
    Digest digest;
    for (uint32_t bone = 0; bone < model.boneCount; ++bone) {
        auto& track = motion->tracks[bone];
        track.h = Header<MmsBoneMotionTrackV1>();
        track.bone = identities.Element(source, MMS_CHANNEL_BONES, bone);
        track.firstKey = static_cast<uint32_t>(motion->keys.size());
        if (model.boneSelection[bone]) track.flags = MMS_MOTION_BONE_SELECTED;
        int previousNegativeFrame = INT32_MIN;
        for (; negative != signedKeys.rows.end() && negative->bone == int(bone); ++negative) {
            if (negative->key.frame <= previousNegativeFrame) return MMS_E_FAILED;
            previousNegativeFrame = negative->key.frame;
            AppendMotionRecord(motion->keys, negative->key, bytes, limit);
            if(negative->author) {
                ChargeBoneMotion(bytes,negative->authorBytes,1,limit);
                const auto index = static_cast<uint32_t>(motion->keys.size() - 1);
                AppendMotionRecord(motion->negativeAuthors, {index, negative->author}, bytes, limit);
            }
        }
        uint32_t slot = bone, previousSlot = 0, previousFrame = 0;
        for (;;) {
            const auto& native = model.boneKeys[slot];
            if (native.frame > uint32_t(frame_limits::maximum) ||
                (slot == bone ? native.frame != 0 : (native.previous != previousSlot || native.frame <= previousFrame)))
                return MMS_E_FAILED;
            MmsBoneMotionKeyV1 key{};
            key.h = Header<MmsBoneMotionKeyV1>();
            key.frame = static_cast<int32_t>(native.frame);
            key.flags = MMS_MOTION_KEY_NATIVE_CONTROLS | MMS_MOTION_KEY_PHYSICS_KNOWN |
                (native.allocated ? MMS_MOTION_KEY_SELECTED : 0u) |
                (native.physicsDisabled ? MMS_MOTION_KEY_PHYSICS_DISABLED : 0u);
            std::copy_n(native.position, 3, key.position);
            std::copy_n(native.rotation, 4, key.rotation);
            const auto scale = bone_scale::Key(source, int(slot));
            std::copy(scale.v.begin(), scale.v.end(), key.scale);
            std::copy_n(native.interpolation, 16, key.interpolation);
            const auto scaleCurve = bone_scale::KeyCurve(source, int(slot));
            std::copy(scaleCurve.begin(), scaleCurve.end(), key.scaleInterpolation);
            AppendMotionRecord(motion->keys, key, bytes, limit);
            if (!native.next) break;
            if (native.next < model.boneCount || native.next >= capacity) return MMS_E_FAILED;
            previousSlot = slot;
            previousFrame = native.frame;
            slot = native.next;
        }
        track.keyCount = static_cast<uint32_t>(motion->keys.size()) - track.firstKey;
        digest.Add(&track.bone, sizeof(track.bone));
        digest.Add(&track.keyCount, sizeof(track.keyCount));
        std::array<MmsBoneMotionKeyV1,128> chunk;
        for (uint32_t offset = 0; offset < track.keyCount;) {
            const uint32_t count = std::min(track.keyCount - offset, static_cast<uint32_t>(chunk.size()));
            std::copy_n(motion->keys.data() + track.firstKey + offset, count, chunk.data());
            for (uint32_t i = 0; i < count; ++i) chunk[i].flags &= ~MMS_MOTION_KEY_SELECTED;
            digest.Add(chunk.data(), count * sizeof(chunk[0]));
            offset += count;
        }
    }
    for (uint32_t i = 0; i < model.ikChainCount; ++i) {
        const auto& ik = model.ikChains[i];
        if (ik.boneIndex < 0 || uint32_t(ik.boneIndex) >= model.boneCount) return MMS_E_FAILED;
        motion->ik[i] = {Header<MmsBoneMotionIkV1>(), motion->tracks[ik.boneIndex].bone, ik.enabled ? 1u : 0u, 0};
    }
    auto& info = motion->info;
    motion->editRevision = data.hostRevision;
    info.h = Header<MmsBoneMotionInfoV1>();
    info.sceneRevision = app.SceneRevision();
    info.playheadFrame = app.CurrentFrame();
    if (!app.CameraMode() && app.SelectedModel() == source) {
        info.flags = MMS_MOTION_ACTIVE_MODEL;
        if (model.selectedBone >= 0 && uint32_t(model.selectedBone) < model.boneCount)
            info.activeBone = motion->tracks[model.selectedBone].bone;
    }
    info.trackCount = model.boneCount;
    info.keyCount = static_cast<uint32_t>(motion->keys.size());
    info.ikCount = model.ikChainCount;
    const auto hash = digest.Finish();
    std::copy(hash.begin(), hash.end(), info.registeredKeyDigest);
    auto authored = bone_curve::AuthoringState::Capture(source);
    ChargeBoneMotion(bytes, authored->RetainedBytes(), 1, limit);
    motion->authored = std::move(authored);
    data.retainedBytes = bytes;
    data.motion = std::move(motion);
    return MMS_OK;
}

constexpr uint64_t kBoneElementPrefix = uint64_t(MMS_CHANNEL_BONES) << 32;

template<class Pose>
void CaptureMotionParent(MMDApp& app, int slot, int index, bool registerElements, Pose& key) {
    if (slot == -1) return;
    key.parentKind = MMS_CAMERA_MOTION_PARENT_UNRESOLVED;
    if (slot < 0 || unsigned(slot) >= kModelSlotCount || index < 0) return;
    const auto* token = app.ModelSlot(slot);
    if (!token) return;
    const auto& model = *mdl::Mdl(token);
    if (!model.boneTable || unsigned(index) >= model.boneCount) return;
    const auto* identity = identities.Retained(token);
    if (!identity || !identity->present || !identity->published) return;
    const auto element = identity->elements.find(kBoneElementPrefix | uint32_t(index));
    const auto bone = element != identity->elements.end() ? element->second :
        registerElements ? identities.Element(token, MMS_CHANNEL_BONES, uint32_t(index)) : MmsId{};
    if (Empty(bone)) return;
    key.parentModel = identity->object;
    key.parentBone = bone;
    key.parentKind = MMS_CAMERA_MOTION_PARENT_BONE;
}

} // namespace

#include "accessory_motion_capture.inc"
#include "accessory_mesh_capture.inc"

namespace {

namespace camera_author = negative_frames::authoring;
negative_frames::sampling::Values CameraValueEndpoint(const MmsCameraMotionKeyV1& key) {
    negative_frames::sampling::Values values{};
    std::copy_n(key.position, 3, values.begin());
    std::copy_n(key.rotation, 3, values.begin() + 3);
    values[6] = key.distance;
    values[7] = key.fovDegrees;
    values[8] = key.orthographic;
    return values;
}

// A pasted destination may retain a curve for a predecessor that is no
// longer adjacent. Match the same signed interval as the playback sampler.
bool HasActiveCameraValues(const MMDApp& app, const MmsCameraMotionKeyV1* rows, size_t count) {
    struct Search {
        const MmsCameraMotionKeyV1* begin;
        const MmsCameraMotionKeyV1* end;
        bool found = false;
    } search{rows, rows + count};
    negative_frames::VisitRegisteredCameraKeys(app, &search, [](void* context, const auto& source) {
        auto& state = *static_cast<Search*>(context);
        if (state.found || !source.curves || !source.curves->Data().valueOverrides) return;
        const auto* right = std::lower_bound(state.begin, state.end, source.frame,
            [](const auto& row, int frame) { return row.frame < frame; });
        if (right == state.begin || right == state.end || right->frame != source.frame) return;
        const auto& left = *(right - 1);
        const auto from = CameraValueEndpoint(left), to = CameraValueEndpoint(*right);
        for (const auto& lane : source.curves->Data().lanes)
            if (negative_frames::sampling::detail::MatchesInterval(*source.curves,
                    lane, left.frame, right->frame, from, to)) {
                state.found = true;
                break;
            }
    });
    return search.found;
}

struct FrozenCameraAuthors {
    std::vector<curve_editor::Channel> positive;
    std::map<int32_t, camera_author::CurvesPtr> negative;
    CameraAuthorParents pendingParents;
    std::shared_ptr<const CameraAuthorParents> parents;

    void CollectParents(const animation_curve::Track& models, const animation_curve::Track& bones,
        uint64_t& bytes, uint64_t limit) {
        // Sample only the reachable pairs, not the product of all bones and
        // models. A change in either independent step lane can form a pair.
        const auto& m = models.keys;
        const auto& b = bones.keys;
        size_t mi = 0, bi = 0;
        auto model = m.front().value, bone = b.front().value;
        const auto remember = [&] {
            if (model < 0) return;
            const auto pair = std::make_pair(int(std::clamp(model, 0., 254.)), int(std::clamp(bone, 0., 1000000.)));
            if (pendingParents.find(pair) != pendingParents.end()) return;
            ChargeBoneMotion(bytes, 1, sizeof(CameraAuthorParent) + sizeof(pair) + 64, limit);
            pendingParents.try_emplace(pair);
        };
        remember();
        while (mi < m.size() || bi < b.size()) {
            const auto at = mi == m.size() ? b[bi].frame : bi == b.size() ? m[mi].frame :
                (std::min)(m[mi].frame, b[bi].frame);
            if (mi < m.size() && m[mi].frame == at) model = m[mi++].value;
            if (bi < b.size() && b[bi].frame == at) bone = b[bi++].value;
            remember();
        }
    }

    static MmsResult SampleValues(const CameraSamplePoint& point, const camera_author::Curves& curves,
        MmsCameraMotionSampleV1& out) {
        // A sparse author owns only the open interval between its two
        // registrations. Exact keys and the bridge to zero stay registered.
        if (point.left.frame == point.right.frame || point.right.frame >= 0) return MMS_E_NOT_FOUND;
        if (auto status = point.SampleRegistered(out)) return status;
        negative_frames::sampling::Values sampled{};
        std::copy_n(out.position, 3, sampled.begin());
        std::copy_n(out.rotationRadians, 3, sampled.begin() + 3);
        sampled[6] = out.distance;
        sampled[7] = out.fovDegrees;
        if (!negative_frames::sampling::detail::ApplyValues(camera_author::Family::Camera, curves,
            point.left.frame, point.right.frame, point.Frame(), sampled,
            CameraValueEndpoint(point.left), CameraValueEndpoint(point.right)))
            return MMS_E_FAILED;
        std::copy_n(sampled.begin(), 3, out.position);
        std::copy_n(sampled.begin() + 3, 3, out.rotationRadians);
        out.distance = sampled[6];
        out.fovDegrees = sampled[7];
        return MMS_OK;
    }

    MmsResult Sample(const CameraSamplePoint& point, MmsCameraMotionSampleV1& out) const {
        const auto left = point.left.frame, right = point.right.frame;
        std::array<double, 11> values{};
        if (point.floor >= 0 || left == 0) {
            if (positive.empty()) return MMS_E_NOT_FOUND;
            if (!curve_host::SampleCameraAuthoring(positive, (std::max)(0., point.Frame()), (std::max)(0, point.floor), values))
                return MMS_E_FAILED;
        } else {
            // The destination owns an open interval; exact or clamped access
            // uses the selected row's author. Zero has no incoming author.
            const auto found = negative.find(right);
            if (found == negative.end()) return MMS_E_NOT_FOUND;
            if (found->second->Data().valueOverrides) return SampleValues(point, *found->second, out);
            negative_frames::sampling::Values sampled{};
            const int discrete = right == left ? left : point.floor;
            if (!negative_frames::sampling::detail::Authored(camera_author::Family::Camera,
                *found->second, right == left ? double(left) : point.Frame(), sampled, &discrete)) return MMS_E_FAILED;
            std::copy_n(sampled.begin(), values.size(), values.begin());
        }
        std::copy_n(values.begin(), 3, out.position);
        std::copy_n(values.begin() + 3, 3, out.rotationRadians);
        out.distance = values[6]; out.fovDegrees = values[7];
        out.orthographic = uint32_t(values[8]);
        const auto slot = int(values[9]);
        if (slot < 0) return MMS_OK;
        if (!parents) return MMS_E_FAILED;
        const auto parent = parents->find({slot, int(values[10])});
        if (parent == parents->end()) return MMS_E_FAILED;
        out.parentKind = parent->second.kind;
        out.parentModel = parent->second.model;
        out.parentBone = parent->second.bone;
        return MMS_OK;
    }
};

MmsResult CaptureCameraMotion(MMDApp& app, uint64_t limit, EvaluationData& data, bool registerElements = true,
    bool withAuthors = false) {
    const auto* pool = app.CameraKeys();
    const auto capacity = mdl::KeyPoolCapacity(pool);
    const auto poolIdentity = mdl::KeyPoolIdentity(pool);
    if (!pool || !capacity || !poolIdentity) return MMS_E_NOT_READY;
    if (pool[0].frame) return MMS_E_FAILED;
    size_t positiveCount = 1;
    for (size_t index = 0; pool[index].next; ++positiveCount) {
        const auto next = pool[index].next;
        if (next >= capacity || pool[next].previous != index || pool[next].frame <= pool[index].frame ||
            pool[next].frame > frame_limits::maximum) return MMS_E_FAILED;
        index = next;
    }
    size_t negativeCount = 0;
    negative_frames::VisitRegisteredCameraKeys(app, &negativeCount, [](void* context, const auto&) {
        ++*static_cast<size_t*>(context);
    });
    if (negativeCount > UINT32_MAX || positiveCount > UINT32_MAX - negativeCount) return MMS_E_MEMORY;
    const auto keyCount = positiveCount + negativeCount;
    uint64_t bytes = 0;
    ChargeBoneMotion(bytes, 1, sizeof(EvaluationData) + sizeof(CameraMotionData) + 256, limit);
    ChargeBoneMotion(bytes, keyCount, sizeof(MmsCameraMotionKeyV1), limit);
    auto motion = std::make_shared<CameraMotionData>();
    motion->withAuthors = withAuthors;
    if (withAuthors) motion->positiveAuthorStamp = curve_host::CameraAuthoringStamp(app);
    motion->keys.resize(keyCount);
    motion->keyPoolIdentity = poolIdentity;
    ChargeBoneMotion(bytes, motion->keys.capacity() - keyCount, sizeof(MmsCameraMotionKeyV1), limit);
    motion->info.h = Header<MmsCameraMotionInfoV1>();
    motion->info.sceneGeneration = app.SceneGeneration();
    motion->info.sceneRevision = app.SceneRevision();
    motion->info.playheadFrame = app.CurrentFrame();
    motion->info.keyCount = uint32_t(keyCount);
    if (app.CameraMode()) motion->info.flags |= MMS_CAMERA_MOTION_ACTIVE_CAMERA;
    if (curve_host::Has(&app, curve_host::Kind::Camera)) motion->info.flags |= MMS_CAMERA_MOTION_CURVE_OVERRIDE;
    motion->playbackCurveOverride = curve_host::HasCameraPlaybackOverride(&app);
    std::shared_ptr<FrozenCameraAuthors> authors;
    if (withAuthors) {
        ChargeBoneMotion(bytes, 1, sizeof(FrozenCameraAuthors) + 128, limit);
        authors = std::make_shared<FrozenCameraAuthors>();
        uint64_t authorBytes = 0;
        if (!curve_host::CaptureCameraSampling(app, limit - bytes, authors->positive, authorBytes))
            return MMS_E_UNSUPPORTED;
        ChargeBoneMotion(bytes, authorBytes, 1, limit);
        if (!authors->positive.empty())
            authors->CollectParents(authors->positive[9].track, authors->positive[10].track, bytes, limit);
    }

    Digest parentDigest;
    struct SignedCapture {
        MMDApp& app;
        MmsCameraMotionKeyV1* rows;
        size_t remaining;
        Digest& parents;
        bool registerElements;
        FrozenCameraAuthors* authors;
        uint64_t& bytes;
        uint64_t limit;
        bool valid = true;
        bool overridePresent = false;
        bool fullOverridePresent = false;
    };
    SignedCapture signedKeys{app, motion->keys.data(), negativeCount, parentDigest, registerElements,
        authors.get(), bytes, limit};
    negative_frames::VisitRegisteredCameraKeys(app, &signedKeys, [](void* context, const auto& source) {
        auto& captured = *static_cast<SignedCapture*>(context);
        if (!captured.valid) return;
        const auto parentIndex = [](double value) {
            return value >= INT32_MIN && value <= INT32_MAX && std::trunc(value) == value;
        };
        const auto& values = source.values;
        if (!captured.remaining || source.frame < frame_limits::minimum ||
            (values[8] != 0 && values[8] != 1) || !parentIndex(values[9]) || !parentIndex(values[10])) {
            captured.valid = false;
            return;
        }
        auto& row = *captured.rows++;
        --captured.remaining;
        row.h = Header<MmsCameraMotionKeyV1>();
        row.frame = source.frame;
        if (source.selected) row.flags |= MMS_MOTION_KEY_SELECTED;
        if (source.curveOverride) {
            row.flags |= MMS_CAMERA_MOTION_KEY_CURVE_OVERRIDE;
            captured.overridePresent = true;
            if (!source.curves) { captured.valid = false; return; }
            const auto& track = source.curves->Data();
            captured.fullOverridePresent |= !track.valueOverrides;
            if (captured.authors) {
                ChargeBoneMotion(captured.bytes, source.curves->RetainedBytes(), 1, captured.limit);
                ChargeBoneMotion(captured.bytes, 1, sizeof(camera_author::CurvesPtr) + 64, captured.limit);
                captured.authors->negative.emplace(row.frame, source.curves);
                if (!track.valueOverrides)
                    captured.authors->CollectParents(track.lanes[9].track, track.lanes[10].track, captured.bytes, captured.limit);
            }
        }
        if (source.nativeControls) {
            row.flags |= MMS_MOTION_KEY_NATIVE_CONTROLS;
            std::memcpy(row.interpolation, source.interpolation.data(), sizeof(row.interpolation));
        }
        std::copy_n(values.begin(), 3, row.position);
        std::copy_n(values.begin() + 3, 3, row.rotation);
        row.distance = values[6];
        row.fovDegrees = values[7];
        row.orthographic = uint32_t(values[8]);
        const int32_t parent[]{row.frame, int32_t(values[9]), int32_t(values[10])};
        captured.parents.Add(parent, sizeof(parent));
        CaptureMotionParent(captured.app, parent[1], parent[2], captured.registerElements, row);
    });
    if (!signedKeys.valid || signedKeys.remaining) return MMS_E_FAILED;
    if (signedKeys.overridePresent) motion->info.flags |= MMS_CAMERA_MOTION_CURVE_OVERRIDE;
    motion->playbackCurveOverride |= signedKeys.fullOverridePresent;
    const auto firstNative = motion->keys.begin() + negativeCount;
    std::sort(motion->keys.begin(), firstNative, [](const auto& a, const auto& b) { return a.frame < b.frame; });
    // Identity-only recaptures and sources that own the authors never need
    // this extra pass. Ordinary sources can sample dormant overrides directly.
    if (registerElements && !withAuthors && !motion->playbackCurveOverride &&
        signedKeys.overridePresent && negativeCount > 1)
        motion->playbackCurveOverride = HasActiveCameraValues(app, motion->keys.data(), negativeCount);

    size_t slot = 0;
    for (auto it = firstNative; it != motion->keys.end(); ++it) {
        auto& row = *it;
        const auto& source = pool[slot];
        row.h = Header<MmsCameraMotionKeyV1>();
        row.frame = int32_t(source.frame);
        row.flags = MMS_MOTION_KEY_NATIVE_CONTROLS;
        if (source.selected) row.flags |= MMS_MOTION_KEY_SELECTED;
        std::copy_n(source.eye, 3, row.position);
        std::copy_n(source.target, 3, row.rotation);
        row.distance = source.distance;
        row.fovDegrees = source.fov;
        row.orthographic = source.perspective;
        std::memcpy(row.interpolation, source.interpolation, sizeof(row.interpolation));
        const int32_t parent[]{row.frame, source.parentModel, source.parentBone};
        parentDigest.Add(parent, sizeof(parent));
        CaptureMotionParent(app, source.parentModel, source.parentBone, registerElements, row);
        slot = source.next;
    }
    int64_t previous = int64_t(frame_limits::minimum) - 1;
    for (const auto& row : motion->keys) {
        if (row.frame <= previous || row.orthographic > 1 || !std::isfinite(row.distance) ||
            !std::isfinite(row.fovDegrees)) return MMS_E_FAILED;
        for (unsigned axis = 0; axis < 3; ++axis)
            if (!std::isfinite(row.position[axis]) || !std::isfinite(row.rotation[axis])) return MMS_E_FAILED;
        previous = row.frame;
    }
    motion->nativeParentDigest = parentDigest.Finish();
    if (authors) {
        ChargeBoneMotion(bytes, authors->negative.size(), sizeof(decltype(motion->authorIdentities)::value_type), limit);
        motion->authorIdentities.reserve(authors->negative.size());
        for (const auto& [frame, curve] : authors->negative) motion->authorIdentities.emplace_back(frame, curve.get());
        ChargeBoneMotion(bytes, motion->authorIdentities.capacity() - motion->authorIdentities.size(),
            sizeof(decltype(motion->authorIdentities)::value_type), limit);
        motion->playbackCurveOverride = !authors->positive.empty() || !authors->negative.empty();
        if (motion->playbackCurveOverride) {
            if (!authors->pendingParents.empty()) {
                ChargeBoneMotion(bytes, 1, sizeof(CameraAuthorParents) + 64, limit);
                for (auto& [pair, parent] : authors->pendingParents) {
                    MmsCameraMotionKeyV1 resolved{};
                    CaptureMotionParent(app, pair.first, pair.second, registerElements, resolved);
                    parent = {resolved.parentModel, resolved.parentBone, resolved.parentKind};
                }
                auto parents = std::make_shared<const CameraAuthorParents>(std::move(authors->pendingParents));
                motion->authorParents = parents;
                authors->parents = std::move(parents);
            }
            motion->sampleAuthors = [frozen = std::shared_ptr<const FrozenCameraAuthors>(std::move(authors))]
                (const CameraSamplePoint& point, MmsCameraMotionSampleV1& out) {
                return frozen->Sample(point, out);
            };
        }
    }
    data.retainedBytes = bytes;
    data.cameraMotion = std::move(motion);
    return MMS_OK;
}

MmsResult CaptureMorphMotion(MMDApp& app, const unsigned char* source, uint64_t limit,
    EvaluationData& data) {
    const auto& model = *mdl::Mdl(source);
    const auto capacity = mdl::MorphKeyCapacity(model);
    if (model.morphCount > capacity || (model.morphCount && (!model.morphs || !model.morphKeys)))
        return MMS_E_NOT_READY;
    uint64_t bytes = 0;
    ChargeBoneMotion(bytes, 1, sizeof(EvaluationData) + sizeof(MorphMotionData) + 256, limit);
    ChargeBoneMotion(bytes, model.morphCount, sizeof(MmsMorphMotionTrackV1), limit);
    auto motion = std::make_shared<MorphMotionData>();
    motion->tracks.resize(model.morphCount);
    ChargeBoneMotion(bytes, motion->tracks.capacity() - model.morphCount, sizeof(MmsMorphMotionTrackV1), limit);
    for (uint32_t i = 0; i < model.morphCount; ++i) {
        auto& track = motion->tracks[i];
        track.h = Header<MmsMorphMotionTrackV1>();
        track.morph = identities.Element(source, MMS_CHANNEL_MORPHS, i);
        if (Empty(track.morph)) return MMS_E_FAILED;
        if (model.physicsMode != 2 && !i) track.flags = MMS_MOTION_MORPH_BASE;
    }
    const auto displayCount = mdl::FacialFrameCount(model);
    for (uint32_t i = 0; model.displayFrames && i < displayCount; ++i) {
        const auto& row = model.displayFrames[i];
        const auto target = mdl::FrameTargetIndex(row);
        if (row.selected && target < model.morphCount) motion->tracks[target].flags |= MMS_MOTION_MORPH_SELECTED;
    }
    auto& info = motion->info;
    info.h = Header<MmsMorphMotionInfoV1>();
    info.playheadFrame = app.CurrentFrame();
    if (!app.CameraMode() && app.SelectedModel() == source) info.flags = MMS_MOTION_ACTIVE_MODEL;
    for (size_t lane = 0; lane < std::size(info.selectors); ++lane) {
        const auto index = model.selectedMorphs[lane];
        if (index >= 0 && uint32_t(index) < model.morphCount &&
            !(motion->tracks[index].flags & MMS_MOTION_MORPH_BASE))
            info.selectors[lane] = motion->tracks[index].morph;
    }

    struct NegativeKeys {
        std::vector<negative_frames::RegisteredMorphKey> rows;
        uint64_t bytes = 0, limit;
    } negativeKeys{{}, 0, limit - bytes};
    negative_frames::VisitRegisteredMorphKeys(app, source, &negativeKeys,
        [](void* context, const negative_frames::RegisteredMorphKey& key) {
            auto& captured = *static_cast<NegativeKeys*>(context);
            AppendMotionRecord(captured.rows, key, captured.bytes, captured.limit);
        });
    std::sort(negativeKeys.rows.begin(), negativeKeys.rows.end(), [](const auto& a, const auto& b) {
        return std::tie(a.morph, a.frame) < std::tie(b.morph, b.frame);
    });
    const auto append = [&](int32_t frame, float weight, bool selected) {
        AppendMotionRecord(motion->keys, MmsMorphMotionKeyV1{Header<MmsMorphMotionKeyV1>(),
            frame, selected ? MMS_MOTION_KEY_SELECTED : 0u, weight, 0}, bytes, limit - negativeKeys.bytes);
    };
    auto negative = negativeKeys.rows.begin();
    for (uint32_t i = 0; i < model.morphCount; ++i) {
        auto& track = motion->tracks[i];
        track.firstKey = static_cast<uint32_t>(motion->keys.size());
        if (track.flags & MMS_MOTION_MORPH_BASE) continue;
        int64_t previousNegative = INT64_MIN;
        for (; negative != negativeKeys.rows.end() && negative->morph == int(i); ++negative) {
            if (negative->frame <= previousNegative || !std::isfinite(negative->weight)) return MMS_E_FAILED;
            previousNegative = negative->frame;
            append(negative->frame, negative->weight, negative->selected);
        }
        uint32_t slot = i, previousSlot = 0, previousFrame = 0;
        for (;;) {
            const auto& native = model.morphKeys[slot];
            if (native.frame > uint32_t(frame_limits::maximum) || !std::isfinite(native.value) ||
                (slot == i ? native.frame != 0 : (native.previous != previousSlot || native.frame <= previousFrame)))
                return MMS_E_FAILED;
            append(static_cast<int32_t>(native.frame), native.value, native.allocated != 0);
            if (!native.next) break;
            if (native.next < model.morphCount || native.next >= capacity) return MMS_E_FAILED;
            previousSlot = slot;
            previousFrame = native.frame;
            slot = native.next;
        }
        track.keyCount = static_cast<uint32_t>(motion->keys.size()) - track.firstKey;
    }
    if (negative != negativeKeys.rows.end()) return MMS_E_FAILED;
    info.trackCount = model.morphCount;
    info.keyCount = static_cast<uint32_t>(motion->keys.size());
    motion->editRevision = data.hostRevision;
    motion->sceneRevision = app.SceneRevision();
    data.retainedBytes = bytes;
    data.morphMotion = std::move(motion);
    return MMS_OK;
}

MmsResult CommitMotionChange(MMDApp& app, SharedHistory& history, NativeHistoryAction label,
    std::shared_ptr<HistoryChange> change) {
    if (!change) return MMS_OK;
    std::unique_ptr<SharedHistory::NativeTransaction> transaction;
    if (auto status = history.PrepareNative(label, std::move(change), transaction)) return status;
    if (auto status = history.CommitNative(std::move(transaction))) return status;
    app.SceneModified() = 1;
    app.RecordedFrameCountByte1() = 1;
    if (history.LastPublicationRequiresPhysicsReset()) app.PhysicsResetPending() = 1;
    RequestBoundHistoryUiRefresh(&app, history.LastPublicationEffects());
    return MMS_OK;
}

MmsResult InstallProjectMeshCache(MMDApp& app, const std::filesystem::path& archive,
    const ProjectMeshCachePublication& request) {
    auto* history = NativeHistory(&app);
    if (!history) return MMS_E_NOT_READY;
    if (auto status = history->CheckNativeEdit()) return status;
    if (!OrdinaryPluginSceneEditReady(app)) return MMS_E_BUSY;
    if (app.SceneGeneration() != request.sceneGeneration || app.SceneRevision() != request.sceneRevision) {
        runtime_log::Trace("Project mesh cache candidate has an obsolete scene revision");
        return MMS_E_STALE;
    }
    auto current = [&app, generation = request.sceneGeneration, targets = request.targets]() noexcept {
        if (app.SceneGeneration() != generation) return false;
        for (const auto& target : targets) {
            if (target.slot >= (target.accessory ? 255u : unsigned(kModelSlotCount))) return false;
            const void* object = target.accessory ? static_cast<const void*>(app.AccessorySlot(target.slot)) :
                static_cast<const void*>(app.ModelSlot(target.slot));
            const auto* identity = object ? identities.Retained(object) : nullptr;
            if (!identity || !identity->present || !identity->published || !Same(identity->object, target.object) ||
                (!target.accessory && mdl::Mdl(static_cast<const unsigned char*>(object))->vertexCount != target.vertexCount)) {
                runtime_log::Trace("Project mesh cache target changed: accessory=%u slot=%u", unsigned(target.accessory), target.slot);
                return false;
            }
        }
        return true;
    };
    std::vector<mesh_bake_cache::ProjectCacheSlot> slots;
    slots.reserve(request.targets.size());
    for (const auto& target : request.targets) slots.push_back({target.slot, target.accessory});
    std::shared_ptr<HistoryChange> change;
    if (auto status = mesh_bake_cache::PrepareProjectCache(app, archive, request.cacheRevision, slots, std::move(current), change))
        return status;
    return CommitMotionChange(app, *history, kProjectMeshCacheHistoryLabel, std::move(change));
}

MmsResult SampleProjectPlaybackCache(MMDApp& app, const MmsPlaybackProjectMeshCacheRequestV1& request,
    const ProjectMeshCachePublication& publication, const std::vector<uint32_t>& models, MeshExportWriter& writer) {
    if (!OrdinaryPluginSceneEditReady(app) || alembic_export::IsExporting()) return MMS_E_BUSY;
    if (!app.Physics() || !app.Physics()->world) return MMS_E_NOT_READY;
    if (app.SceneGeneration() != publication.sceneGeneration || app.SceneRevision() != publication.sceneRevision)
        return MMS_E_STALE;
    const double rate = playback_timing::SimulationRate(app.PlaybackTiming());
    const double start = request.firstFrame * (rate / 30.0);
    const double end = request.lastFrame * (rate / 30.0);
    const double stride = rate / request.samplesPerSecond;
    const auto aligned = [](double ticks) { return std::abs(ticks - std::round(ticks)) < 1e-8; };
    if (!aligned(start) || !aligned(end) || (start != end && !aligned(stride))) return MMS_E_UNSUPPORTED;
    if (std::round(end) > request.maxSimulationTicks) return MMS_E_ARGUMENT;

    // Charge the cloned model records, rolling poses and topology, including
    // every model that can collide with a selected model in the private world.
    uint64_t bytes = sizeof(MMDAppState) + 1024 * 1024;
    for (int slot = 0; slot < kModelSlotCount; ++slot) if (const auto* raw = app.ModelSlot(slot)) {
        const auto& model = *mdl::Mdl(raw);
        const bool soft = pmx21::HasSoftBodies(raw);
        bytes += sizeof(mdl::ModelRecord) + uint64_t(model.vertexCount) * (soft ? 1536 : 384) +
            uint64_t(model.indexCount) * (soft ? 256 : 4) + uint64_t(model.boneCount) * 4096 +
            uint64_t(model.morphCount) * 1024 + uint64_t(model.boneMorphCount) * 256 +
            uint64_t(model.ikChainCount) * 4096 + uint64_t(model.materialCount) * 8192 +
            uint64_t(model.rigidCount + uint64_t(model.jointCount)) * 4096;
        if (bytes > request.maxWorkspaceBytes) return MMS_E_MEMORY;
        resource_budget::Collector authored;
        bone_curve::MeasureResources(raw, authored);
        bone_scale::MeasureResources(raw, authored);
        morph_curve::MeasureResources(raw, authored);
        if (soft) pmx21::MeasureResources(raw, authored);
        bytes = resource_budget::Collector::Sum(bytes, authored.Result().cpuBytes);
        if (bytes > request.maxWorkspaceBytes) return MMS_E_MEMORY;
    }
    if (bytes > request.maxWorkspaceBytes) return MMS_E_MEMORY;
    for (const auto& target : publication.targets) {
        if (target.slot >= kModelSlotCount) return MMS_E_STALE;
        const auto* raw = app.ModelSlot(target.slot);
        const auto* identity = raw ? identities.Retained(raw) : nullptr;
        if (!identity || !identity->present || !identity->published || !Same(identity->object, target.object) ||
            mdl::Mdl(raw)->vertexCount != target.vertexCount) return MMS_E_STALE;
    }

    const auto modelCount = 1 + *std::max_element(models.begin(), models.end());
    std::vector<std::vector<mdl::SkinnedVertexBase>> vertices(modelCount);
    EvaluationSceneFrameData frame;
    frame.meshVertexCounts.resize(modelCount);
    frame.visibility.resize(modelCount);
    frame.meshVertex = [&](uint32_t mesh, uint32_t index, MmsEvaluationMeshVertexV1& out) -> MmsResult {
        const auto& row = vertices[mesh][index];
        std::copy_n(row.position, 3, out.position);
        std::copy_n(row.normal, 3, out.normal);
        std::copy_n(row.uv, 2, out.uv);
        return MMS_OK;
    };
    MmsResult status = MMS_OK;
    std::string error;
    const bool complete = scene_sampling::VisitPlaybackModels(app, request.firstFrame, request.lastFrame,
        request.samplesPerSecond, [&](const scene_sampling::ModelSlots& slots) {
            for (size_t i = 0; i < models.size(); ++i) {
                const auto index = models[i];
                auto* raw = slots[publication.targets[i].slot];
                if (!scene_sampling::SkinPlaybackModel(raw, vertices[index])) {
                    status = MMS_E_FAILED;
                    return false;
                }
                frame.visibility[index] = mdl::Mdl(raw)->loadComplete != 0;
                frame.meshVertexCounts[index] = static_cast<uint32_t>(vertices[index].size());
            }
            status = writer.Append(frame);
            return status == MMS_OK;
        }, error);
    if (!error.empty()) runtime_log::Trace("Playback mesh sampling: %s", error.c_str());
    if (!complete) return status == MMS_OK ? MMS_E_FAILED : status;
    return MMS_OK;
}

MmsResult ValidateCapturedBoneMotion(MMDApp& app, unsigned char* model, MmsObjectRef object,
    const BoneMotionData& captured, const MmsBoneMotionReplaceV1& edit, std::vector<BoneMotionRangeTrack>& tracks) {
    const auto* identity = model ? identities.Retained(model) : nullptr;
    if (!identity || !identity->present || !identity->published || !Same(identity->object, object) ||
        app.SceneRevision() != captured.info.sceneRevision) return MMS_E_STALE;

    // Match IDs against the exact frozen source and validate the entire batch
    // before preparing any native key or history publication.
    std::map<MmsId, unsigned, IdLess> indices;
    for (unsigned i = 0; i < captured.tracks.size(); ++i) indices.emplace(captured.tracks[i].bone, i);
    const auto* rows = static_cast<const MmsBoneMotionTrackEditV1*>(edit.tracks.data);
    tracks.reserve(static_cast<size_t>(edit.tracks.count));
    uint64_t total = 0;
    for (uint64_t i = 0; i < edit.tracks.count; ++i) {
        const auto& row = rows[i];
        if ((row.keys.count && !row.keys.data) || row.keys.stride != sizeof(MmsBoneMotionKeyV1) ||
            row.keys.recordVersion != 1 || row.keys.count > MMS_MOTION_MAX_KEYS_PER_WRITE - total) return MMS_E_ARGUMENT;
        const auto bone = indices.find(row.bone);
        if (bone == indices.end()) return Empty(row.bone) ? MMS_E_ARGUMENT : MMS_E_NOT_FOUND;
        total += row.keys.count;
        tracks.push_back({bone->second, static_cast<const MmsBoneMotionKeyV1*>(row.keys.data), uint32_t(row.keys.count)});
    }

    EvaluationData current;
    constexpr uint64_t limit = 64ull * 1024 * 1024;
    if (auto status = CaptureBoneMotion(app, model, limit, current)) return status;
    if (std::memcmp(current.motion->info.registeredKeyDigest, captured.info.registeredKeyDigest,
                    sizeof(captured.info.registeredKeyDigest)) || !captured.authored ||
        current.motion->negativeAuthors!=captured.negativeAuthors ||
        !current.motion->authored->Equals(*captured.authored)) return MMS_E_STALE;
    return MMS_OK;
}

MmsResult ReplaceCapturedBoneMotion(MMDApp& app, MmsObjectRef object, const BoneMotionData& captured,
    const MmsBoneMotionReplaceV1& edit, bool signedRange, std::shared_ptr<HistoryChange>* staged) {
    const auto slot = app.SelectedModelSlot();
    auto* history = NativeHistory(&app);
    if (!history || !app.WindowLayoutReady()) return MMS_E_NOT_READY;
    if (staged) {
        if (auto status = CheckMotionEditRevision(app, captured.editRevision)) return status;
    } else {
        if (auto status = history->CheckNativeEdit()) return status;
    }
    if (!OrdinaryPluginSceneEditReady(app)) return MMS_E_BUSY;
    if (app.CameraMode() || slot >= kModelSlotCount || (!signedRange&&app.CurrentFrame() < 0)) return MMS_E_NOT_READY;
    std::vector<BoneMotionRangeTrack> tracks;
    if (auto status = ValidateCapturedBoneMotion(app, app.ModelSlot(slot), object, captured, edit, tracks)) return status;
    std::shared_ptr<HistoryChange> change;
    const auto planned=signedRange&&(edit.firstFrame<0||app.CurrentFrame()<0)?
        PlanSignedBoneMotionRange(app,*history,slot,edit.firstFrame,edit.lastFrame,tracks,change):
        PlanBoneMotionRange(app,slot,edit.firstFrame,edit.lastFrame,tracks,change);
    if(planned)return planned;
    if (staged) {
        *staged = std::move(change);
        return MMS_OK;
    }
    return CommitMotionChange(app, *history, kBoneMotionRangeHistoryLabel, std::move(change));
}

unsigned CurrentModelSlot(MMDApp& app, MmsObjectRef object) {
    unsigned slot = 0;
    for (; slot < kModelSlotCount; ++slot) {
        const auto* model = app.ModelSlot(slot);
        const auto* binding = model ? identities.Retained(model) : nullptr;
        if (binding && binding->present && binding->published && Same(binding->object, object)) break;
    }
    return slot;
}

#include "bone_curve_edit_host.inc"

MmsResult ValidateCapturedBoneRows(MMDApp& app, const std::vector<BoneMotionBatchInput>& models,
    std::vector<ModelBoneMotionRange>& ranges, bool staged) {
    std::array<bool, kModelSlotCount> seen{};
    ranges.reserve(models.size());
    for (const auto& row : models) {
        if (staged) {
            if (auto status = CheckMotionEditRevision(app, row.motion->editRevision)) return status;
        }
        const auto slot = CurrentModelSlot(app, row.object);
        if (slot == kModelSlotCount) return MMS_E_STALE;
        if (seen[slot]) return MMS_E_ARGUMENT;
        seen[slot] = true;
        auto& range = ranges.emplace_back(ModelBoneMotionRange{slot, row.range->firstFrame, row.range->lastFrame, {}});
        if (auto status = ValidateCapturedBoneMotion(app, app.ModelSlot(slot), row.object,
            *row.motion, *row.range, range.tracks)) return status;
    }
    return MMS_OK;
}

MmsResult ReplaceCapturedBoneMotionBatch(MMDApp& app, const std::vector<BoneMotionBatchInput>& models,
    std::shared_ptr<HistoryChange>* staged) {
    auto* history = NativeHistory(&app);
    if (!history || !app.WindowLayoutReady()) return MMS_E_NOT_READY;
    if (!staged) {
        if (auto status = history->CheckNativeEdit()) return status;
    }
    if (!OrdinaryPluginSceneEditReady(app)) return MMS_E_BUSY;

    std::vector<ModelBoneMotionRange> ranges;
    if (auto status = ValidateCapturedBoneRows(app, models, ranges, staged != nullptr)) return status;
    std::shared_ptr<HistoryChange> change;
    if (auto status = PlanModelBoneMotionBatch(app, *history, ranges, change)) return status;
    if (staged) {
        *staged = std::move(change);
        return MMS_OK;
    }
    return CommitMotionChange(app, *history, kBoneMotionBatchHistoryLabel, std::move(change));
}

MmsResult ValidateCapturedMorphMotion(MMDApp& app, unsigned char* model, MmsObjectRef object,
    const MorphMotionData& captured, const MmsMorphMotionReplaceV1& edit, std::vector<MorphMotionRangeTrack>& tracks) {
    const auto* identity = model ? identities.Retained(model) : nullptr;
    if (!identity || !identity->present || !identity->published || !Same(identity->object, object) ||
        app.SceneRevision() != captured.sceneRevision) return MMS_E_STALE;

    std::map<MmsId, unsigned, IdLess> indices;
    for (unsigned i = 0; i < captured.tracks.size(); ++i) indices.emplace(captured.tracks[i].morph, i);
    tracks.reserve(static_cast<size_t>(edit.tracks.count));
    const auto* rows = static_cast<const MmsMorphMotionTrackEditV1*>(edit.tracks.data);
    uint64_t total = 0;
    for (uint64_t i = 0; i < edit.tracks.count; ++i) {
        const auto& row = rows[i];
        if ((row.keys.count && !row.keys.data) || row.keys.stride != sizeof(MmsMorphMotionKeyV1) ||
            row.keys.recordVersion != 1 || row.keys.count > MMS_MOTION_MAX_KEYS_PER_WRITE - total) return MMS_E_ARGUMENT;
        const auto morph = indices.find(row.morph);
        if (morph == indices.end()) return Empty(row.morph) ? MMS_E_ARGUMENT : MMS_E_NOT_FOUND;
        total += row.keys.count;
        tracks.push_back({morph->second, static_cast<const MmsMorphMotionKeyV1*>(row.keys.data), uint32_t(row.keys.count)});
    }

    EvaluationData current;
    constexpr uint64_t limit = 64ull * 1024 * 1024;
    if (auto status = CaptureMorphMotion(app, model, limit, current)) return status;
    const auto sameTrack = [](const auto& a, const auto& b) {
        return Same(a.morph, b.morph) && a.firstKey == b.firstKey && a.keyCount == b.keyCount;
    };
    const auto sameKey = [](const auto& a, const auto& b) {
        return a.frame == b.frame && !std::memcmp(&a.weight, &b.weight, sizeof(a.weight));
    };
    if (!std::equal(captured.tracks.begin(), captured.tracks.end(), current.morphMotion->tracks.begin(),
                    current.morphMotion->tracks.end(), sameTrack) ||
        !std::equal(captured.keys.begin(), captured.keys.end(), current.morphMotion->keys.begin(),
                    current.morphMotion->keys.end(), sameKey)) return MMS_E_STALE;
    return MMS_OK;
}

MmsResult ReplaceCapturedMorphMotion(MMDApp& app, MmsObjectRef object, const MorphMotionData& captured,
    const MmsMorphMotionReplaceV1& edit, std::shared_ptr<HistoryChange>* staged) {
    auto* history = NativeHistory(&app);
    if (!history || !app.WindowLayoutReady() || app.CameraMode()) return MMS_E_NOT_READY;
    if (staged) {
        if (auto status = CheckMotionEditRevision(app, captured.editRevision)) return status;
    } else {
        if (auto status = history->CheckNativeEdit()) return status;
    }
    if (!OrdinaryPluginSceneEditReady(app)) return MMS_E_BUSY;
    const auto slot = app.SelectedModelSlot();
    auto* model = slot < kModelSlotCount ? app.ModelSlot(slot) : nullptr;
    std::vector<MorphMotionRangeTrack> tracks;
    if (auto status = ValidateCapturedMorphMotion(app, model, object, captured, edit, tracks)) return status;
    std::shared_ptr<HistoryChange> change;
    if (auto status = PlanMorphMotionRange(app, *history, slot, edit.firstFrame, edit.lastFrame, tracks, change))
        return status;
    if (staged) {
        *staged = std::move(change);
        return MMS_OK;
    }
    return CommitMotionChange(app, *history, kMorphMotionRangeHistoryLabel, std::move(change));
}

MmsResult StageCapturedMotionBatch(MMDApp& app, const std::vector<BoneMotionBatchInput>& bones,
    const std::vector<MorphMotionBatchInput>& morphs, std::shared_ptr<HistoryChange>& staged) {
    auto* history = NativeHistory(&app);
    if (!history || !app.WindowLayoutReady()) return MMS_E_NOT_READY;
    if (!OrdinaryPluginSceneEditReady(app)) return MMS_E_BUSY;
    std::vector<ModelBoneMotionRange> boneRanges;
    if (auto status = ValidateCapturedBoneRows(app, bones, boneRanges, true)) return status;
    std::vector<ModelMorphMotionRange> morphRanges;
    morphRanges.reserve(morphs.size());
    std::array<bool, kModelSlotCount> seen{};
    for (const auto& row : morphs) {
        if (auto status = CheckMotionEditRevision(app, row.motion->editRevision)) return status;
        const auto slot = CurrentModelSlot(app, row.object);
        if (slot == kModelSlotCount) return MMS_E_STALE;
        if (seen[slot]) return MMS_E_ARGUMENT;
        seen[slot] = true;
        auto& range = morphRanges.emplace_back(ModelMorphMotionRange{slot, row.range->firstFrame, row.range->lastFrame, {}});
        if (auto status = ValidateCapturedMorphMotion(app, app.ModelSlot(slot), row.object,
            *row.motion, *row.range, range.tracks)) return status;
    }
    return PlanModelBoneMotionBatch(app, *history, boneRanges, staged, morphRanges);
}

template<class Pose>
MmsResult ResolveMotionParent(MMDApp& app, const Pose& row, double& slot, double& bone) noexcept {
    if (row.parentKind == MMS_CAMERA_MOTION_PARENT_NONE) {
        if (!Empty(row.parentModel.id) || row.parentModel.generation || !Empty(row.parentBone)) return MMS_E_ARGUMENT;
        slot = -1;
        bone = 0;
        return MMS_OK;
    }
    if (row.parentKind != MMS_CAMERA_MOTION_PARENT_BONE || Empty(row.parentModel.id) ||
        !row.parentModel.generation || Empty(row.parentBone)) return MMS_E_ARGUMENT;
    for (unsigned i = 0; i < kModelSlotCount; ++i) {
        const auto* model = app.ModelSlot(i);
        const auto* identity = model ? identities.Retained(model) : nullptr;
        if (!identity || !identity->present || !identity->published || !Same(identity->object.id, row.parentModel.id)) continue;
        if (!Same(identity->object, row.parentModel)) return MMS_E_STALE;
        const auto& record = *mdl::Mdl(model);
        for (auto it = identity->elements.lower_bound(kBoneElementPrefix);
             it != identity->elements.end() && (it->first >> 32) == MMS_CHANNEL_BONES; ++it) {
            if (!Same(it->second, row.parentBone)) continue;
            const auto ordinal = uint32_t(it->first);
            if (!record.boneTable || ordinal >= record.boneCount) return MMS_E_STALE;
            slot = i;
            bone = ordinal;
            return MMS_OK;
        }
        return MMS_E_NOT_FOUND;
    }
    return identities.Known(row.parentModel.id) ? MMS_E_STALE : MMS_E_NOT_FOUND;
}

bool SameCapturedCameraKeys(const CameraMotionData& captured, const CameraMotionData& live) {
    const auto sameKey = [](const auto& a, const auto& b) {
        return a.frame == b.frame && !((a.flags ^ b.flags) & ~MMS_MOTION_KEY_SELECTED) &&
            !std::memcmp(a.position, b.position, sizeof(a.position)) &&
            !std::memcmp(a.rotation, b.rotation, sizeof(a.rotation)) &&
            !std::memcmp(&a.distance, &b.distance, sizeof(a.distance)) && a.fovDegrees == b.fovDegrees &&
            a.orthographic == b.orthographic && a.parentKind == b.parentKind &&
            Same(a.parentModel, b.parentModel) && Same(a.parentBone, b.parentBone) &&
            !std::memcmp(a.interpolation, b.interpolation, sizeof(a.interpolation));
    };
    return !((live.info.flags ^ captured.info.flags) & MMS_CAMERA_MOTION_CURVE_OVERRIDE) &&
        live.nativeParentDigest == captured.nativeParentDigest &&
        std::equal(captured.keys.begin(), captured.keys.end(), live.keys.begin(), live.keys.end(), sameKey);
}

MmsResult ReplaceCapturedCameraMotion(MMDApp& app, const CameraMotionData& captured,
    const MmsCameraMotionReplaceV1& edit) {
    auto* history = NativeHistory(&app);
    if (!history || !app.WindowLayoutReady() || !app.CameraMode()) return MMS_E_NOT_READY;
    if (auto status = history->CheckNativeEdit()) return status;
    if (!OrdinaryPluginSceneEditReady(app)) return MMS_E_BUSY;
    if (app.SceneGeneration() != captured.info.sceneGeneration || app.SceneRevision() != captured.info.sceneRevision ||
        mdl::KeyPoolIdentity(app.CameraKeys()) != captured.keyPoolIdentity) return MMS_E_STALE;

    constexpr uint32_t knownFlags = MMS_MOTION_KEY_SELECTED | MMS_MOTION_KEY_NATIVE_CONTROLS |
        MMS_CAMERA_MOTION_KEY_CURVE_OVERRIDE;
    const auto* rows = static_cast<const unsigned char*>(edit.keys.data);
    std::vector<CameraMotionRangeKey> replacement;
    replacement.reserve(static_cast<size_t>(edit.keys.count));
    int64_t previous = int64_t(edit.firstFrame) - 1;
    bool foundZero = false;
    for (size_t i = 0; i < edit.keys.count; ++i) {
        MmsCameraMotionKeyV1 row;
        std::memcpy(&row, rows + i * sizeof(row), sizeof(row));
        if (!Valid(&row) || row.frame <= previous || row.frame > edit.lastFrame || (row.flags & ~knownFlags) ||
            row.orthographic > 1 || !(row.fovDegrees >= 1 && row.fovDegrees <= 179)) return MMS_E_ARGUMENT;
        CameraMotionRangeKey key{};
        key.frame = row.frame;
        key.nativeControls = (row.flags & MMS_MOTION_KEY_NATIVE_CONTROLS) != 0;
        if (key.frame >= 0 && (!key.nativeControls || std::trunc(row.fovDegrees) != row.fovDegrees)) return MMS_E_ARGUMENT;
        static_assert(sizeof(row.interpolation) == 24, "camera interpolation layout");
        std::memcpy(key.controls.data(), row.interpolation, sizeof(row.interpolation));
        for (const auto value : key.controls)
            if (value > (key.nativeControls ? 127 : 0)) return MMS_E_ARGUMENT;
        std::copy_n(row.position, 3, key.values.begin());
        std::copy_n(row.rotation, 3, key.values.begin() + 3);
        key.values[6] = row.distance;
        key.values[7] = row.fovDegrees;
        key.values[8] = row.orthographic;
        for (size_t axis = 0; axis < 7; ++axis)
            if (!std::isfinite(key.values[axis]) || std::abs(key.values[axis]) > (std::numeric_limits<float>::max)())
                return MMS_E_ARGUMENT;
        const auto nativeDistance = static_cast<float>(row.distance);
        if (row.orthographic && (nativeDistance == 0.f || !std::isfinite(-2.f / nativeDistance)))
            return MMS_E_ARGUMENT;
        if (auto status = ResolveMotionParent(app, row, key.values[9], key.values[10])) return status;
        foundZero = foundZero || !key.frame;
        previous = key.frame;
        replacement.push_back(key);
    }
    if (edit.firstFrame <= 0 && edit.lastFrame >= 0 && !foundZero) return MMS_E_ARGUMENT;

    EvaluationData current;
    constexpr uint64_t limit = 64ull * 1024 * 1024;
    // Existing sources already registered their resolved parent IDs. A stale
    // recapture must not allocate durable IDs for newly referenced bones.
    if (auto status = CaptureCameraMotion(app, limit, current, false)) return status;
    const auto& live = *current.cameraMotion;
    if (!SameCapturedCameraKeys(captured, live)) return MMS_E_STALE;
    current.cameraMotion.reset();
    std::shared_ptr<HistoryChange> change;
    if (auto status = PlanSignedCameraMotionRange(app, *history, edit.firstFrame, edit.lastFrame, replacement, change))
        return status;
    return CommitMotionChange(app, *history, kCameraMotionRangeHistoryLabel, std::move(change));
}

MmsResult PrepareAccessoryEdit(MMDApp& app, const AccessoryMotionData& captured, SharedHistory*& history) {
    history = NativeHistory(&app);
    if (!history || !app.WindowLayoutReady() || !app.CameraMode()) return MMS_E_NOT_READY;
    if (auto status = history->CheckNativeEdit()) return status;
    if (!OrdinaryPluginSceneEditReady(app)) return MMS_E_BUSY;
    if (app.SceneGeneration() != captured.info.sceneGeneration) return MMS_E_STALE;
    if (!captured.track) return MMS_E_UNSUPPORTED;
    const auto slot = captured.track->slot;
    const auto* token = app.AccessorySlot(slot);
    const auto* identity = token ? identities.Retained(token) : nullptr;
    if (!identity || !identity->present || !identity->published || !Same(identity->object, captured.info.object) ||
        mdl::KeyPoolIdentity(app.AccessoryKeys(slot)) != captured.track->poolIdentity) return MMS_E_STALE;
    return MMS_OK;
}

MmsResult CheckAccessoryTrack(MMDApp& app, const AccessoryMotionData& captured) {
    EvaluationData current;
    current.object = captured.info.object;
    constexpr uint64_t limit = 64ull * 1024 * 1024;
    if (auto status = CaptureAccessoryMotion(app, captured.track->slot, limit, current, false)) return status;
    return captured.track->Matches(*current.accessoryMotion->track) ? MMS_OK : MMS_E_STALE;
}

MmsResult ReplaceCapturedAccessoryMotion(MMDApp& app, const AccessoryMotionData& captured,
    const MmsAccessoryMotionReplaceV1& edit) {
    SharedHistory* history = nullptr;
    if (auto status = PrepareAccessoryEdit(app, captured, history)) return status;

    std::vector<AccessoryMotionRangeKey> replacement;
    replacement.reserve(static_cast<size_t>(edit.keys.count));
    const auto* rows = static_cast<const unsigned char*>(edit.keys.data);
    int64_t previous = int64_t(edit.firstFrame) - 1;
    bool containsZero = false;
    for (size_t i = 0; i < edit.keys.count; ++i) {
        MmsAccessoryMotionKeyV1 row{};
        std::memcpy(&row, rows + i * sizeof(row), sizeof(row));
        const auto& pose = row.pose;
        if (!Valid(&row) || !Valid(&pose) || pose.reserved || pose.visible > 1 || pose.shadowEnabled > 1 ||
            row.frame <= previous || row.frame > edit.lastFrame || (row.flags & ~MMS_MOTION_KEY_SELECTED) ||
            !(pose.opacity >= 0 && pose.opacity <= 1)) return MMS_E_ARGUMENT;
        AccessoryMotionRangeKey key{};
        key.frame = row.frame;
        std::copy_n(pose.position, 3, key.values.begin());
        std::copy_n(pose.rotation, 3, key.values.begin() + 3);
        key.values[6] = pose.scale;
        key.values[7] = pose.opacity;
        key.values[8] = pose.visible;
        key.values[9] = pose.shadowEnabled;
        if (!std::all_of(key.values.begin(), key.values.begin() + 8,
                [](double value) { return std::isfinite(value); })) return MMS_E_ARGUMENT;
        if (auto status = ResolveMotionParent(app, pose, key.values[10], key.values[11])) return status;
        containsZero |= row.frame == 0;
        previous = row.frame;
        replacement.push_back(key);
    }
    if (edit.firstFrame <= 0 && edit.lastFrame >= 0 && !containsZero) return MMS_E_ARGUMENT;

    if (auto status = CheckAccessoryTrack(app, captured)) return status;
    std::shared_ptr<HistoryChange> change;
    if (auto status = PlanSignedAccessoryMotionRange(app, *history, captured.track->slot, edit.firstFrame, edit.lastFrame,
            replacement, change)) return status;
    return CommitMotionChange(app, *history, kAccessoryMotionRangeHistoryLabel, std::move(change));
}

bool SameEnvironmentTrack(const EnvironmentMotionData& captured, const EnvironmentMotionData& live, uint32_t track) {
    const auto& before = *captured.tracks;
    const auto& after = *live.tracks;
    if (before.poolIdentity[track] != after.poolIdentity[track] ||
        before.positiveAuthorStamp[track] != after.positiveAuthorStamp[track]) return false;
    const auto& oldNegative = before.negative[track];
    const auto& newNegative = after.negative[track];
    if (!std::equal(oldNegative.begin(), oldNegative.end(), newNegative.begin(), newNegative.end(),
        negative_frames::detail::SameKeyData)) return false;

    constexpr std::array valueSizes{sizeof(MmsEnvironmentLightV1), sizeof(MmsEnvironmentShadowV1),
        sizeof(MmsEnvironmentGravityV1)};
    const auto& oldKeys = captured.keys[track];
    const auto& newKeys = live.keys[track];
    // The signed raw payloads above include authoring. For native rows only
    // the active union member participates in the comparison.
    return std::equal(oldKeys.begin() + oldNegative.size(), oldKeys.end(),
        newKeys.begin() + newNegative.size(), newKeys.end(), [&](const auto& a, const auto& b) {
            return a.frame == b.frame && !std::memcmp(&a.value, &b.value, valueSizes[track]);
        });
}

bool UnpackEnvironmentKey(uint32_t track, const MmsEnvironmentValuesV1& value, EnvironmentMotionRangeKey& key) {
    switch (track) {
    case MMS_ENVIRONMENT_LIGHT:
        std::copy_n(value.light.direction, 3, key.values.begin());
        std::copy_n(value.light.color, 3, key.values.begin() + 3);
        break;
    case MMS_ENVIRONMENT_SHADOW:
        if (value.shadow.mode > 2) return false;
        key.values = {double(value.shadow.mode), value.shadow.distance};
        break;
    case MMS_ENVIRONMENT_GRAVITY:
        if (value.gravity.noiseEnabled > 1) return false;
        key.values = {value.gravity.acceleration, value.gravity.direction[0], value.gravity.direction[1],
            value.gravity.direction[2], double(value.gravity.noise), double(value.gravity.noiseEnabled)};
        break;
    }
    return std::all_of(key.values.begin(), key.values.end(), [](double value) { return std::isfinite(value); });
}

MmsResult PrepareEnvironmentEdit(MMDApp& app, const EnvironmentMotionData& captured, SharedHistory*& history) {
    history = NativeHistory(&app);
    if (!history || !app.WindowLayoutReady() || !app.CameraMode()) return MMS_E_NOT_READY;
    if (auto status = history->CheckNativeEdit()) return status;
    if (!OrdinaryPluginSceneEditReady(app)) return MMS_E_BUSY;
    if (app.SceneGeneration() != captured.info.sceneGeneration) return MMS_E_STALE;
    if (!captured.tracks) return MMS_E_UNSUPPORTED;
    return MMS_OK;
}

MmsResult CheckEnvironmentTrack(MMDApp& app, const EnvironmentMotionData& captured, uint32_t track) {
    EvaluationData current;
    constexpr uint64_t limit = 64ull * 1024 * 1024;
    if (auto status = CaptureEnvironmentMotion(app, limit, current, 1u << track)) return status;
    return SameEnvironmentTrack(captured, *current.environmentMotion, track) ? MMS_OK : MMS_E_STALE;
}

MmsResult ReplaceCapturedEnvironmentMotion(MMDApp& app, const EnvironmentMotionData& captured,
    const MmsEnvironmentMotionReplaceV1& edit) {
    SharedHistory* history = nullptr;
    if (auto status = PrepareEnvironmentEdit(app, captured, history)) return status;
    std::vector<EnvironmentMotionRangeKey> keys;
    keys.reserve(static_cast<size_t>(edit.keys.count));
    const auto* rows = static_cast<const unsigned char*>(edit.keys.data);
    int64_t previous = int64_t(edit.firstFrame) - 1;
    bool containsZero = false;
    for (size_t i = 0; i < edit.keys.count; ++i) {
        MmsEnvironmentMotionKeyV1 row;
        std::memcpy(&row, rows + i * sizeof(row), sizeof(row));
        if (!Valid(&row) || row.frame <= previous || row.frame > edit.lastFrame ||
            (row.flags & ~MMS_MOTION_KEY_SELECTED)) return MMS_E_ARGUMENT;
        EnvironmentMotionRangeKey key{};
        key.frame = row.frame;
        if (!UnpackEnvironmentKey(edit.track, row.value, key)) return MMS_E_ARGUMENT;
        containsZero = containsZero || row.frame == 0;
        previous = row.frame;
        keys.push_back(key);
    }
    if (edit.firstFrame <= 0 && edit.lastFrame >= 0 && !containsZero) return MMS_E_ARGUMENT;

    if (auto status = CheckEnvironmentTrack(app, captured, edit.track)) return status;
    std::shared_ptr<HistoryChange> change;
    if (auto status = PlanSignedEnvironmentMotionRange(app, *history, EnvironmentKinds[edit.track],
        edit.firstFrame, edit.lastFrame, keys, change)) return status;
    return CommitMotionChange(app, *history, kEnvironmentMotionRangeHistoryLabel, std::move(change));
}

template<class T> bool CurveEditSpan(const MmsSpan& span, uint64_t maximum) noexcept {
    return span.count <= maximum && (!span.count || span.data) && span.stride == sizeof(T) && span.recordVersion == 1;
}
template<class T> T CurveEditRow(const MmsSpan& span, size_t index) noexcept {
    T value{};
    std::memcpy(&value, static_cast<const unsigned char*>(span.data) + index * sizeof(T), sizeof(T));
    return value;
}

MmsResult ParseScalarCurveLanes(const MmsSpan& lanes, environment_sampling::Family family,
    int first, int last, uint64_t& remaining, negative_frames::authoring::Track& track) {
    namespace authored = negative_frames::authoring;
    namespace ac = animation_curve;

    const auto width = authored::detail::LaneCount(family);
    const bool accessory = family == authored::Family::Accessory;
    const auto scalarCount = accessory ? width - 2 : width;
    if (!CurveEditSpan<MmsEnvironmentCurveLaneV1>(lanes, scalarCount) || lanes.count != scalarCount)
        return MMS_E_ARGUMENT;
    track.family = family;
    track.lanes.resize(width);
    for (unsigned i = 0; i < scalarCount; ++i) {
        const auto lane = CurveEditRow<MmsEnvironmentCurveLaneV1>(lanes, i);
        if (!Valid(&lane) || lane.lane != i || lane.reserved || !lane.points.count ||
            !CurveEditSpan<MmsEnvironmentCurvePointV1>(lane.points, remaining)) return MMS_E_ARGUMENT;
        remaining -= lane.points.count;
        auto& target = track.lanes[i];
        target.index = i;
        target.track.discrete = authored::detail::Discrete(family, i);
        auto& keys = target.track.keys;
        keys.reserve(static_cast<size_t>(lane.points.count));
        int previous = first - 1;
        constexpr double radiansToDegrees = 180. / 3.14159265358979323846;
        const double unit = accessory && i >= 3 && i < 6 ? radiansToDegrees : 1.;
        for (size_t j = 0; j < lane.points.count; ++j) {
            const auto point = CurveEditRow<MmsEnvironmentCurvePointV1>(lane.points, j);
            const auto value = point.value * unit;
            if (!Valid(&point) || point.frame <= previous || point.frame > last ||
                point.interpolation > MMS_ENVIRONMENT_CURVE_BEZIER ||
                (target.track.discrete && (point.interpolation != MMS_ENVIRONMENT_CURVE_STEP ||
                    std::trunc(point.value) != point.value)) ||
                environment_sampling::detail::GlobalBound(family, i, value) != value ||
                !(std::abs(point.inSlope * unit) <= 1e8) || !(std::abs(point.outSlope * unit) <= 1e8))
                return MMS_E_ARGUMENT;
            ac::Key key{};
            key.frame = previous = point.frame;
            key.value = value;
            key.inSlope = point.inSlope * unit;
            key.outSlope = point.outSlope * unit;
            key.inWeight = point.inWeight;
            key.outWeight = point.outWeight;
            key.interpolation = point.interpolation == MMS_ENVIRONMENT_CURVE_STEP ? ac::Interpolation::Step :
                point.interpolation == MMS_ENVIRONMENT_CURVE_LINEAR ? ac::Interpolation::Linear : ac::Interpolation::Bezier;
            key.tangent = ac::Tangent::Free;
            keys.push_back(key);
        }
        if (keys.front().frame != first || (first < 0 && keys.back().frame != last)) return MMS_E_ARGUMENT;
    }
    return MMS_OK;
}

MmsResult ParseEnvironmentCurveEdit(const MmsEnvironmentCurveEditV1& edit, environment_sampling::Family family,
    int first, uint64_t& remaining, NegativeEnvironmentAuthorEdit& out) {
    namespace authored = negative_frames::authoring;
    out.frame = edit.frame;
    out.mode = edit.mode;
    if (edit.mode == MMS_ENVIRONMENT_CURVE_LEGACY || edit.mode == MMS_ENVIRONMENT_CURVE_NATIVE)
        return CurveEditSpan<MmsEnvironmentCurveLaneV1>(edit.lanes, 0) ? MMS_OK : MMS_E_ARGUMENT;
    if (edit.mode != MMS_ENVIRONMENT_CURVE_AUTHORED) return MMS_E_ARGUMENT;
    authored::Track track;
    if (auto status = ParseScalarCurveLanes(edit.lanes, family, first, edit.frame, remaining, track))
        return status;
    auto curves = authored::Freeze(track);
    EnvironmentValues endpoint{};
    if (!environment_sampling::detail::Authored(family, *curves, edit.frame, endpoint)) return MMS_E_ARGUMENT;
    std::copy_n(endpoint.begin(), track.lanes.size(), out.values.begin());
    out.curves = std::move(curves);
    return MMS_OK;
}

MmsResult ParseAccessoryCurveTracks(MMDApp& app, const MmsSpan& lanes, const MmsSpan& parents,
    int first, int last, uint64_t& remaining, negative_frames::authoring::Track& track) {
    namespace authored = negative_frames::authoring;
    namespace ac = animation_curve;
    if (!parents.count || !CurveEditSpan<MmsCameraCurveParentPointV1>(parents, remaining)) return MMS_E_ARGUMENT;
    remaining -= parents.count;

    if (auto status = ParseScalarCurveLanes(lanes, authored::Family::Accessory, first, last, remaining, track))
        return status;
    auto& models = track.lanes[10];
    auto& bones = track.lanes[11];
    models.index = 10;
    bones.index = 11;
    models.track.discrete = bones.track.discrete = true;
    models.track.keys.reserve(static_cast<size_t>(parents.count));
    bones.track.keys.reserve(static_cast<size_t>(parents.count));
    int previous = first - 1;
    for (size_t i = 0; i < parents.count; ++i) {
        const auto point = CurveEditRow<MmsCameraCurveParentPointV1>(parents, i);
        if (!Valid(&point) || point.frame <= previous || point.frame > last) return MMS_E_ARGUMENT;
        double slot = -1, bone = 0;
        if (auto status = ResolveMotionParent(app, point, slot, bone)) return status;
        if (bone > 1000000) return MMS_E_ARGUMENT;
        ac::Key key{};
        key.frame = previous = point.frame;
        key.interpolation = ac::Interpolation::Step;
        key.tangent = ac::Tangent::Free;
        key.value = slot;
        models.track.keys.push_back(key);
        key.value = bone;
        bones.track.keys.push_back(key);
    }
    return models.track.keys.front().frame == first && (first == 0 || previous == last) ? MMS_OK : MMS_E_ARGUMENT;
}

MmsResult ParseAccessoryCurveEdit(MMDApp& app, const MmsAccessoryCurveEditV1& edit, int first,
    uint64_t& remaining, NegativeAccessoryAuthorEdit& output) {
    namespace authored = negative_frames::authoring;
    output.frame = edit.frame;
    output.mode = edit.mode;
    if (edit.mode == MMS_ACCESSORY_CURVE_LEGACY || edit.mode == MMS_ACCESSORY_CURVE_NATIVE)
        return CurveEditSpan<MmsEnvironmentCurveLaneV1>(edit.lanes, 0) &&
            CurveEditSpan<MmsCameraCurveParentPointV1>(edit.parents, 0) ? MMS_OK : MMS_E_ARGUMENT;
    if (edit.mode != MMS_ACCESSORY_CURVE_AUTHORED) return MMS_E_ARGUMENT;
    authored::Track track;
    if (auto status = ParseAccessoryCurveTracks(app, edit.lanes, edit.parents, first, edit.frame, remaining, track))
        return status;
    auto curves = authored::Freeze(track);
    accessory_sampling::Values endpoint{};
    if (!negative_frames::sampling::detail::Authored(authored::Family::Accessory, *curves, edit.frame, endpoint))
        return MMS_E_ARGUMENT;
    std::copy_n(endpoint.begin(), output.values.size(), output.values.begin());
    output.curves = std::move(curves);
    return MMS_OK;
}

MmsResult ReplaceCapturedNegativeAccessoryCurves(MMDApp& app, const AccessoryMotionData& captured,
    const MmsAccessoryCurveReplaceV1& edit) {
    SharedHistory* history = nullptr;
    if (auto status = PrepareAccessoryEdit(app, captured, history)) return status;
    if (auto status = CheckAccessoryTrack(app, captured)) return status;
    const auto& keys = captured.track->negative;
    uint64_t remaining = MMS_ACCESSORY_CURVE_MAX_POINTS;
    int previous = frame_limits::minimum - 1;
    std::vector<NegativeAccessoryAuthorEdit> replacement;
    replacement.reserve(static_cast<size_t>(edit.edits.count));
    for (size_t i = 0; i < edit.edits.count; ++i) {
        const auto row = CurveEditRow<MmsAccessoryCurveEditV1>(edit.edits, i);
        if (!Valid(&row) || row.frame <= previous || row.frame >= 0) return MMS_E_ARGUMENT;
        previous = row.frame;
        const auto key = std::lower_bound(keys.begin(), keys.end(), row.frame,
            [](const auto& value, int frame) { return value.frame < frame; });
        if (key == keys.end() || key->frame != row.frame) return MMS_E_NOT_FOUND;
        const int first = key == keys.begin() ? key->frame : std::prev(key)->frame;
        NegativeAccessoryAuthorEdit parsed{};
        if (auto status = ParseAccessoryCurveEdit(app, row, first, remaining, parsed)) return status;
        replacement.push_back(std::move(parsed));
    }
    std::shared_ptr<HistoryChange> change;
    if (auto status = PlanSignedAccessoryAuthorEdit(app, *history, captured.track->slot, replacement, change))
        return status;
    return CommitMotionChange(app, *history, kAccessoryCurveHistoryLabel, std::move(change));
}

MmsResult ReplaceCapturedPositiveAccessoryCurves(MMDApp& app, const AccessoryMotionData& captured,
    const MmsPositiveAccessoryCurvesV1& edit) {
    SharedHistory* history = nullptr;
    if (auto status = PrepareAccessoryEdit(app, captured, history)) return status;
    if (auto status = CheckAccessoryTrack(app, captured)) return status;
    const unsigned slot = captured.track->slot;
    const auto budget = (std::min)(64ull * 1024 * 1024, uint64_t(history->MaxBytes()));
    const bool restore = edit.flags == MMS_ACCESSORY_POSITIVE_CURVE_REMOVE;
    std::vector<curve_editor::Channel> channels;
    if (restore) {
        if (!CurveEditSpan<MmsEnvironmentCurveLaneV1>(edit.lanes, 0) ||
            !CurveEditSpan<MmsCameraCurveParentPointV1>(edit.parents, 0)) return MMS_E_ARGUMENT;
        if (captured.track->authored.empty()) return MMS_OK;
        curve_host::PrepareAccessoryChannelsForEdit(app, slot, true, budget, channels);
    } else {
        negative_frames::authoring::Track track;
        uint64_t remaining = MMS_ACCESSORY_CURVE_MAX_POINTS;
        if (auto status = ParseAccessoryCurveTracks(app, edit.lanes, edit.parents, 0, frame_limits::maximum,
                remaining, track)) return status;
        curve_host::PrepareAccessoryChannelsForEdit(app, slot, false, budget, channels);
        for (size_t i = 0; i < channels.size(); ++i) channels[i].track = std::move(track.lanes[i].track);
    }
    std::shared_ptr<HistoryChange> change;
    if (auto status = PlanPositiveAccessoryCurveWrite(app, slot, channels, restore, budget, change)) return status;
    return CommitMotionChange(app, *history, kAccessoryPositiveCurveHistoryLabel, std::move(change));
}

MmsResult ReplaceCapturedAccessoryTail(MMDApp& app, const AccessoryMotionData& captured,
    const MmsAccessoryTailEditV1& edit) {
    SharedHistory* history = nullptr;
    if (auto status = PrepareAccessoryEdit(app, captured, history)) return status;
    if (auto status = CheckAccessoryTrack(app, captured)) return status;
    const int first = captured.tail.firstFrame;
    negative_frames::authoring::CurvesPtr curves;
    if (edit.mode == MMS_ACCESSORY_CURVE_AUTHORED) {
        if (!first) return MMS_E_NOT_FOUND;
        negative_frames::authoring::Track track;
        uint64_t remaining = MMS_ACCESSORY_CURVE_MAX_POINTS;
        if (auto status = ParseAccessoryCurveTracks(app, edit.lanes, edit.parents, first, 0, remaining, track))
            return status;
        curves = negative_frames::authoring::Freeze(track);
    } else {
        if (!CurveEditSpan<MmsEnvironmentCurveLaneV1>(edit.lanes, 0) ||
            !CurveEditSpan<MmsCameraCurveParentPointV1>(edit.parents, 0)) return MMS_E_ARGUMENT;
        if (!first && edit.mode == MMS_ACCESSORY_CURVE_NATIVE) return MMS_E_NOT_FOUND;
    }
    std::shared_ptr<HistoryChange> change;
    if (auto status = PlanSignedAccessoryTailEdit(app, *history, captured.track->slot,
        first, edit.mode, std::move(curves), change)) return status;
    return CommitMotionChange(app, *history, kAccessoryTailCurveHistoryLabel, std::move(change));
}

MmsResult ReplaceCapturedNegativeEnvironmentCurves(MMDApp& app, const EnvironmentMotionData& captured,
    const MmsEnvironmentCurveReplaceV1& edit) {
    SharedHistory* history = nullptr;
    if (auto status = PrepareEnvironmentEdit(app, captured, history)) return status;
    if (auto status = CheckEnvironmentTrack(app, captured, edit.track)) return status;
    const auto& keys = captured.tracks->negative[edit.track];
    uint64_t remaining = MMS_ENVIRONMENT_CURVE_MAX_POINTS;
    int previous = frame_limits::minimum - 1;
    std::vector<NegativeEnvironmentAuthorEdit> replacement;
    replacement.reserve(static_cast<size_t>(edit.edits.count));
    for (size_t i = 0; i < edit.edits.count; ++i) {
        const auto row = CurveEditRow<MmsEnvironmentCurveEditV1>(edit.edits, i);
        if (!Valid(&row) || row.frame <= previous || row.frame >= 0) return MMS_E_ARGUMENT;
        previous = row.frame;
        const auto found = std::lower_bound(keys.begin(), keys.end(), row.frame,
            [](const auto& key, int32_t frame) { return key.frame < frame; });
        if (found == keys.end() || found->frame != row.frame) return MMS_E_NOT_FOUND;
        const auto first = found == keys.begin() ? row.frame : std::prev(found)->frame;
        NegativeEnvironmentAuthorEdit parsed{};
        if (auto status = ParseEnvironmentCurveEdit(row, EnvironmentFamilies[edit.track], first, remaining, parsed))
            return status;
        replacement.push_back(std::move(parsed));
    }
    std::shared_ptr<HistoryChange> change;
    if (auto status = PlanSignedEnvironmentAuthorEdit(app, *history, EnvironmentKinds[edit.track], replacement, change))
        return status;
    return CommitMotionChange(app, *history, kEnvironmentMotionRangeHistoryLabel, std::move(change));
}

MmsResult ReplaceCapturedPositiveEnvironmentCurves(MMDApp& app, const EnvironmentMotionData& captured,
    const MmsPositiveEnvironmentCurvesV1& edit) {
    SharedHistory* history = nullptr;
    if (auto status = PrepareEnvironmentEdit(app, captured, history)) return status;
    if (auto status = CheckEnvironmentTrack(app, captured, edit.track)) return status;
    const auto kind = EnvironmentKinds[edit.track];
    const auto budget = (std::min)(64ull * 1024 * 1024, uint64_t(history->MaxBytes()));
    const bool restore = edit.flags == MMS_ENVIRONMENT_CURVE_REMOVE;
    std::vector<curve_editor::Channel> channels;
    if (restore) {
        if (!CurveEditSpan<MmsEnvironmentCurveLaneV1>(edit.lanes, 0)) return MMS_E_ARGUMENT;
        if (captured.tracks->positive[edit.track].empty()) return MMS_OK;
        curve_host::PrepareEnvironmentChannelsForEdit(app, kind, true, budget, channels);
    } else {
        negative_frames::authoring::Track track;
        uint64_t remaining = MMS_ENVIRONMENT_CURVE_MAX_POINTS;
        if (auto status = ParseScalarCurveLanes(edit.lanes, EnvironmentFamilies[edit.track],
            0, frame_limits::maximum, remaining, track)) return status;
        curve_host::PrepareEnvironmentChannelsForEdit(app, kind, false, budget, channels);
        for (size_t i = 0; i < channels.size(); ++i) channels[i].track = std::move(track.lanes[i].track);
    }
    std::shared_ptr<HistoryChange> change;
    if (auto status = PlanPositiveEnvironmentCurveWrite(app, kind, channels, restore, budget, change)) return status;
    return CommitMotionChange(app, *history, kEnvironmentMotionRangeHistoryLabel, std::move(change));
}

MmsResult ReplaceCapturedEnvironmentTail(MMDApp& app, const EnvironmentMotionData& captured,
    const MmsEnvironmentTailEditV1& edit) {
    SharedHistory* history = nullptr;
    if (auto status = PrepareEnvironmentEdit(app, captured, history)) return status;
    if (auto status = CheckEnvironmentTrack(app, captured, edit.track)) return status;
    const int first = captured.tails[edit.track].firstFrame;
    negative_frames::authoring::CurvesPtr curves;
    if (edit.mode == MMS_ENVIRONMENT_CURVE_AUTHORED) {
        if (!first) return MMS_E_NOT_FOUND;
        negative_frames::authoring::Track track;
        uint64_t remaining = MMS_ENVIRONMENT_CURVE_MAX_POINTS;
        if (auto status = ParseScalarCurveLanes(edit.lanes, EnvironmentFamilies[edit.track],
            first, 0, remaining, track)) return status;
        curves = negative_frames::authoring::Freeze(track);
    } else {
        if (!CurveEditSpan<MmsEnvironmentCurveLaneV1>(edit.lanes, 0)) return MMS_E_ARGUMENT;
        if (!first && edit.mode == MMS_ENVIRONMENT_CURVE_NATIVE) return MMS_E_NOT_FOUND;
    }
    std::shared_ptr<HistoryChange> change;
    if (auto status = PlanSignedEnvironmentTailEdit(app, *history, EnvironmentKinds[edit.track],
        first, edit.mode, std::move(curves), change)) return status;
    return CommitMotionChange(app, *history, kEnvironmentMotionRangeHistoryLabel, std::move(change));
}

using camera_distance::ValidOrthoDistances;
using camera_distance::ValidOrthoDistanceSegment;

bool ValidOrthoCameraTrack(const camera_author::Track& track, int first, int last) {
    const auto& mode = track.lanes[MMS_CAMERA_CURVE_ORTHOGRAPHIC].track;
    const auto& distance = track.lanes[MMS_CAMERA_CURVE_DISTANCE].track;
    const auto& d = distance.keys;
    for (int from = first; from < last;) {
        const auto next = std::upper_bound(mode.keys.begin(),mode.keys.end(),from,
            [](int frame,const auto& key) {return frame<key.frame;});
        const auto& current = next == mode.keys.begin() ? mode.keys.front() : *std::prev(next);
        const auto to = next == mode.keys.end() ? last : (std::min)(last,next->frame);
        if (current.value) {
            int cursor = from;
            while (cursor < to) {
                const auto hi = std::upper_bound(d.begin(),d.end(),cursor,
                    [](int frame,const auto& key) {return frame<key.frame;});
                if (hi == d.begin() || hi == d.end()) {
                    const auto& key = hi == d.begin() ? d.front() : d.back();
                    if (!ValidOrthoDistances(key.value,key.value)) return false;
                    cursor = hi == d.begin() ? (std::min)(to,hi->frame) : to;
                } else {
                    const auto edge = (std::min)(to,hi->frame);
                    if (!ValidOrthoDistanceSegment(*std::prev(hi),*hi,cursor,edge)) return false;
                    cursor = edge;
                }
            }
        }
        from = to;
    }
    const double endpoint = d.back().value;
    return !mode.keys.back().value || ValidOrthoDistances(endpoint,endpoint);
}

MmsResult ParseCameraCurveTracks(MMDApp& app, const MmsSpan& lanes, const MmsSpan& parents,
    bool positive, int32_t destination, uint64_t& remaining, camera_author::Track& track, int& end) {
    namespace ac = animation_curve;
    if (!CurveEditSpan<MmsCameraCurveLaneV1>(lanes, 9) || lanes.count != 9 ||
        !CurveEditSpan<MmsCameraCurveParentPointV1>(parents, remaining) || !parents.count) return MMS_E_ARGUMENT;
    remaining -= parents.count;
    const auto minimum = positive ? 0 : frame_limits::minimum;
    const auto maximum = positive ? frame_limits::maximum : destination;
    end = 0;
    track.family = camera_author::Family::Camera;
    track.lanes.resize(11);
    constexpr double radiansToDegrees = 180. / 3.14159265358979323846;
    for (uint32_t i = 0; i < 9; ++i) {
        const auto lane = CurveEditRow<MmsCameraCurveLaneV1>(lanes, i);
        if (!Valid(&lane) || lane.lane != i || lane.reserved || !lane.points.count ||
            !CurveEditSpan<MmsCameraCurvePointV1>(lane.points, remaining)) return MMS_E_ARGUMENT;
        remaining -= lane.points.count;
        auto& out = track.lanes[i];
        out.index = i;
        out.track.discrete = i == MMS_CAMERA_CURVE_ORTHOGRAPHIC;
        out.track.keys.reserve(static_cast<size_t>(lane.points.count));
        int32_t previous = minimum - 1;
        for (size_t j = 0; j < lane.points.count; ++j) {
            const auto p = CurveEditRow<MmsCameraCurvePointV1>(lane.points, j);
            if (!Valid(&p) || p.frame <= previous || p.frame > maximum || p.interpolation > MMS_CAMERA_CURVE_BEZIER ||
                (out.track.discrete && (p.interpolation != MMS_CAMERA_CURVE_STEP || (p.value != 0 && p.value != 1))))
                return MMS_E_ARGUMENT;
            const auto unit = i >= MMS_CAMERA_CURVE_RX && i <= MMS_CAMERA_CURVE_RZ ? radiansToDegrees : 1.;
            ac::Key key{};
            key.frame = previous = p.frame;
            key.value = p.value * unit; key.inSlope = p.inSlope * unit; key.outSlope = p.outSlope * unit;
            key.inWeight = p.inWeight; key.outWeight = p.outWeight;
            key.interpolation = p.interpolation == MMS_CAMERA_CURVE_STEP ? ac::Interpolation::Step :
                p.interpolation == MMS_CAMERA_CURVE_LINEAR ? ac::Interpolation::Linear : ac::Interpolation::Bezier;
            key.tangent = ac::Tangent::Free;
            if (!(key.value >= -1e8 && key.value <= 1e8) || !(std::abs(key.inSlope) <= 1e8) ||
                !(std::abs(key.outSlope) <= 1e8) || (i == MMS_CAMERA_CURVE_FOV && !(key.value >= 1 && key.value <= 179)))
                return MMS_E_ARGUMENT;
            out.track.keys.push_back(key);
        }
        if (positive ? out.track.keys.front().frame != 0 : previous != destination) return MMS_E_ARGUMENT;
        end = (std::max)(end, previous);
    }
    auto& models = track.lanes[9];
    auto& bones = track.lanes[10];
    models.index = 9; bones.index = 10;
    models.track.discrete = bones.track.discrete = true;
    models.track.keys.reserve(static_cast<size_t>(parents.count));
    bones.track.keys.reserve(static_cast<size_t>(parents.count));
    int32_t previous = minimum - 1;
    for (size_t j = 0; j < parents.count; ++j) {
        const auto p = CurveEditRow<MmsCameraCurveParentPointV1>(parents, j);
        if (!Valid(&p) || p.frame <= previous || p.frame > maximum) return MMS_E_ARGUMENT;
        MmsCameraMotionKeyV1 binding{};
        binding.parentKind = p.parentKind; binding.parentModel = p.parentModel; binding.parentBone = p.parentBone;
        ac::Key key{};
        key.frame = previous = p.frame;
        key.interpolation = ac::Interpolation::Step;
        key.tangent = ac::Tangent::Free;
        double slot = -1, bone = 0;
        if (auto status = ResolveMotionParent(app, binding, slot, bone)) return status;
        if (bone > 1000000) return MMS_E_ARGUMENT;
        key.value = slot; models.track.keys.push_back(key);
        key.value = bone; bones.track.keys.push_back(key);
    }
    if (positive ? models.track.keys.front().frame != 0 : previous != destination) return MMS_E_ARGUMENT;
    end = (std::max)(end, previous);
    return MMS_OK;
}

MmsResult ParseCameraCurveEdit(MMDApp& app, const MmsCameraCurveEditV1& input, int first, uint64_t& remaining,
    NegativeCameraAuthorEdit& output) {
    output.frame = input.frame;
    if (input.flags == MMS_CAMERA_CURVE_REMOVE)
        return CurveEditSpan<MmsCameraCurveLaneV1>(input.lanes,0) &&
            CurveEditSpan<MmsCameraCurveParentPointV1>(input.parents,0) ? MMS_OK : MMS_E_ARGUMENT;
    if (input.flags) return MMS_E_ARGUMENT;
    camera_author::Track track;
    int end = 0;
    if (auto status = ParseCameraCurveTracks(app,input.lanes,input.parents,false,input.frame,remaining,track,end))
        return status;
    auto curves = camera_author::Freeze(track);
    if (!ValidOrthoCameraTrack(curves->Data(),first,input.frame)) return MMS_E_ARGUMENT;
    negative_frames::sampling::Values endpoint{};
    if (!negative_frames::sampling::detail::Authored(camera_author::Family::Camera, *curves, input.frame, endpoint))
        return MMS_E_ARGUMENT;
    const auto distance = float(endpoint[6]);
    if (endpoint[8] != 0 && (distance == 0.f || !std::isfinite(-2.f / distance))) return MMS_E_ARGUMENT;
    std::copy_n(endpoint.begin(), output.values.size(), output.values.begin());
    output.curves = std::move(curves);
    return MMS_OK;
}

MmsResult ValidateCameraAuthorEditSource(MMDApp& app, const CameraMotionData& captured, SharedHistory*& history) {
    history = NativeHistory(&app);
    if (!history || !app.WindowLayoutReady() || !app.CameraMode()) return MMS_E_NOT_READY;
    if (auto status = history->CheckNativeEdit()) return status;
    if (!OrdinaryPluginSceneEditReady(app)) return MMS_E_BUSY;
    if (app.SceneGeneration() != captured.info.sceneGeneration || app.SceneRevision() != captured.info.sceneRevision ||
        mdl::KeyPoolIdentity(app.CameraKeys()) != captured.keyPoolIdentity ||
        curve_host::CameraAuthoringStamp(app) != captured.positiveAuthorStamp) return MMS_E_STALE;
    // Prove the registration and author identity separately; selection alone
    // is not a content edit. Source ownership keeps the old author addresses
    // valid even if a curve is concurrently retired before this call.
    EvaluationData current;
    if (auto status = CaptureCameraMotion(app, 64ull * 1024 * 1024, current, false)) return status;
    if (!SameCapturedCameraKeys(captured, *current.cameraMotion)) return MMS_E_STALE;
    current.cameraMotion.reset();
    struct Authors {
        const CameraMotionData& captured;
        size_t found = 0;
        bool matches = true;
    } comparison{captured};
    negative_frames::VisitRegisteredCameraKeys(app, &comparison, [](void* context, const auto& key) {
        if (!key.curves) return;
        auto& check = *static_cast<Authors*>(context);
        const auto& items = check.captured.authorIdentities;
        const auto it = std::lower_bound(items.begin(), items.end(), key.frame,
            [](const auto& item, int32_t frame) { return item.first < frame; });
        check.matches &= it != items.end() && it->first == key.frame && it->second == key.curves.get();
        ++check.found;
    });
    if (!comparison.matches || comparison.found != captured.authorIdentities.size()) return MMS_E_STALE;
    if (captured.authorParents) {
        // A hidden parent point need not appear in any registered row. Check
        // those captured bindings as well, without creating durable element
        // IDs during a rejected edit.
        for (const auto& [indices, saved] : *captured.authorParents) {
            MmsCameraMotionKeyV1 live{};
            CaptureMotionParent(app, indices.first, indices.second, false, live);
            if (live.parentKind != saved.kind || !Same(live.parentModel, saved.model) ||
                !Same(live.parentBone, saved.bone)) return MMS_E_STALE;
        }
    }
    return MMS_OK;
}

MmsResult ReplaceCapturedNegativeCameraCurves(MMDApp& app, const CameraMotionData& captured,
    const MmsCameraCurveReplaceV1& edit) {
    SharedHistory* history = nullptr;
    if (auto status = ValidateCameraAuthorEditSource(app,captured,history)) return status;
    uint64_t remaining = MMS_CAMERA_CURVE_MAX_POINTS;
    int32_t previous = frame_limits::minimum - 1;
    std::vector<NegativeCameraAuthorEdit> replacement;
    replacement.reserve(static_cast<size_t>(edit.edits.count));
    for (size_t index = 0; index < edit.edits.count; ++index) {
        const auto row = CurveEditRow<MmsCameraCurveEditV1>(edit.edits, index);
        if (!Valid(&row) || row.frame <= previous || row.frame >= 0) return MMS_E_ARGUMENT;
        previous = row.frame;
        const auto it = std::lower_bound(captured.keys.begin(),captured.keys.end(),row.frame,
            [](const auto& key,int32_t frame) {return key.frame<frame;});
        if (it == captured.keys.end() || it->frame != row.frame) return MMS_E_NOT_FOUND;
        const auto first = it == captured.keys.begin() ? row.frame : std::prev(it)->frame;
        NegativeCameraAuthorEdit parsed{};
        if (auto status = ParseCameraCurveEdit(app, row, first, remaining, parsed)) return status;
        replacement.push_back(std::move(parsed));
    }
    std::shared_ptr<HistoryChange> change;
    if (auto status = PlanSignedCameraAuthorEdit(app, *history, replacement, change)) return status;
    return CommitMotionChange(app, *history, kCameraCurveHistoryLabel, std::move(change));
}

MmsResult ReplaceCapturedPositiveCameraCurves(MMDApp& app, const CameraMotionData& captured,
    const MmsPositiveCameraCurvesV1& edit) {
    SharedHistory* history = nullptr;
    if (auto status = ValidateCameraAuthorEditSource(app,captured,history)) return status;
    const bool restore = edit.flags == MMS_CAMERA_CURVE_REMOVE;
    const auto budget = (std::min)(64ull * 1024 * 1024, uint64_t(history->MaxBytes()));
    std::vector<curve_editor::Channel> channels;
    if (restore) {
        if (!CurveEditSpan<MmsCameraCurveLaneV1>(edit.lanes,0) ||
            !CurveEditSpan<MmsCameraCurveParentPointV1>(edit.parents,0)) return MMS_E_ARGUMENT;
        if (!curve_host::HasCameraPlaybackOverride(&app)) return MMS_OK;
        curve_host::PrepareCameraChannelsForEdit(app,true,budget,channels);
    } else {
        camera_author::Track track;
        uint64_t remaining = MMS_CAMERA_CURVE_MAX_POINTS;
        int end = 0;
        if (auto status = ParseCameraCurveTracks(app,edit.lanes,edit.parents,true,0,remaining,track,end))
            return status;
        std::string error;
        for (const auto& lane : track.lanes)
            if (!animation_curve::Validate(lane.track,error)) return MMS_E_ARGUMENT;
        if (!ValidOrthoCameraTrack(track,0,end)) return MMS_E_ARGUMENT;
        curve_host::PrepareCameraChannelsForEdit(app,false,budget,channels);
        for (size_t i = 0; i < channels.size(); ++i) channels[i].track = std::move(track.lanes[i].track);
    }
    std::shared_ptr<HistoryChange> change;
    if (auto status = PlanPositiveCameraCurveWrite(app,channels,restore,budget,change)) return status;
    return CommitMotionChange(app,*history,kPositiveCameraCurveHistoryLabel,std::move(change));
}
#endif
bool opaqueIdentity = false;

struct BindCounts {
    int models = 0, accessories = 0;

    explicit BindCounts(const MMDApp& app) noexcept {
        for (int slot = 0; slot < kModelSlotCount; ++slot) models += app.ModelSlot(slot) != nullptr;
        for (int slot = 0; slot < 255; ++slot) accessories += app.AccessorySlot(slot) != nullptr;
    }
    BindCounts() = default;
    int Rank(uint32_t kind, int order, int split) const noexcept {
        return kind == MMS_OBJECT_MODEL ? order + (std::min)(split, accessories) :
            order + 1 + (order < split ? 0 : models);
    }
};

struct BindSources {
    const void *vertices = nullptr, *indices = nullptr, *bones = nullptr, *materials = nullptr;
    const void *morphs = nullptr, *rigids = nullptr;
    uint32_t vertexCount = 0, indexCount = 0, boneCount = 0, materialCount = 0;
    uint32_t morphCount = 0, rigidCount = 0;
    static constexpr uint64_t rigidUsers = MMS_CHANNEL_RIGIDS | MMS_CHANNEL_SHAPES | MMS_CHANNEL_JOINTS | MMS_CHANNEL_MORPHS;
    int rank = 0;
    bool visible = false;
    uint64_t textures = 0;

    void Read(const MMDApp& app, const void* token, uint32_t kind, uint64_t channels, BindCounts counts) noexcept {
        const int split = app.state.accessoryRenderSplitOrder;
        if (kind == MMS_OBJECT_MODEL) {
            const auto& m = *mdl::Mdl(static_cast<const unsigned char*>(token));
            visible = m.loadComplete != 0;
            rank = counts.Rank(kind, m.comboSelIndex, split);
            if (channels & MMS_CHANNEL_BONES) {
                bones = m.boneTable;
                boneCount = m.boneCount;
            }
            if (channels & MMS_CHANNEL_MORPHS) {
                morphs = m.morphs;
                morphCount = m.morphCount;
            }
            // Impulse definitions reference rigid IDs even when the caller
            // requested only morphs. Poll table identity without walking rows.
            if (channels & rigidUsers) {
                rigids = m.rigidTable;
                rigidCount = m.rigidCount;
            }
            if (channels & MMS_CHANNEL_MESH) {
                vertices = m.physicsMode == 2 ? static_cast<const void*>(m.pmxVertices) : m.rawVertices;
                indices = m.indices;
                vertexCount = m.vertexCount;
                indexCount = m.indexCount;
            }
            // Triangle material IDs also depend on the material table.
            if (channels & (MMS_CHANNEL_MATERIALS | MMS_CHANNEL_MESH)) {
                materials = m.materials;
                materialCount = m.materialCount;
            }
        } else {
            const auto& a = *static_cast<const mdl::AccessoryRecord*>(token);
            visible = a.visible != 0;
            rank = counts.Rank(kind, a.order, split);
            if (channels & MMS_CHANNEL_MESH) vertices = a.mesh;
            if (channels & (MMS_CHANNEL_MATERIALS | MMS_CHANNEL_MESH)) {
                materials = a.materials;
                materialCount = a.materialCount;
            }
        }
        if (channels & MMS_CHANNEL_TEXTURES)
            textures = texture_lookup_detail::generation.load(std::memory_order_relaxed);
    }

    uint64_t Changes(const BindSources& now) const noexcept {
        uint64_t mask = 0;
        if (visible != now.visible || rank != now.rank) mask |= MMS_CHANNEL_DRAW_ORDER;
        if (bones != now.bones || boneCount != now.boneCount) mask |= MMS_CHANNEL_BONES | MMS_CHANNEL_BINDING;
        if (morphs != now.morphs || morphCount != now.morphCount) mask |= MMS_CHANNEL_MORPHS;
        if (rigids != now.rigids || rigidCount != now.rigidCount) mask |= rigidUsers;
        if (vertices != now.vertices || vertexCount != now.vertexCount || indices != now.indices || indexCount != now.indexCount)
            mask |= MMS_CHANNEL_MESH | MMS_CHANNEL_BINDING;
        if (materials != now.materials || materialCount != now.materialCount)
            mask |= MMS_CHANNEL_MATERIALS | MMS_CHANNEL_TEXTURES | MMS_CHANNEL_MESH;
        if (textures != now.textures) mask |= MMS_CHANNEL_TEXTURES;
        return mask;
    }
};

struct BindDetails {
    std::vector<unsigned char> metadata;
    std::shared_ptr<const std::vector<unsigned char>> bones;
    GeometryDigests channels;
};
// Each published slot borrows a map node and a stable identity entry.
// Forget/replace/reset retire the slot before either node can be reused.
struct BindObservation {
    const void* token = nullptr;
    const SceneIdentity::Entry* identity = nullptr;
    MmsObjectRef object{};
    size_t index = 0;
    MmsSceneRevisionsV1 stamps{Header<MmsSceneRevisionsV1>()};
    BindSources sources;
    std::shared_ptr<const BindDetails> details;
};
struct BindBaseline {
    const MMDApp* app = nullptr;
    uint64_t generation = 0;
    BindCounts counts;
    std::map<const void*, BindObservation> objects;
    std::vector<BindObservation*> slots;
    static size_t Index(uint32_t kind, uint32_t slot) noexcept {
        return (kind == MMS_OBJECT_MODEL ? 0u : kModelSlotCount) + slot;
    }
    void Forget(const void* token) noexcept {
        const auto found = objects.find(token);
        if (found == objects.end()) return;
        slots[found->second.index] = nullptr;
        objects.erase(found);
    }
    void Clear() noexcept {
        slots.clear();
        objects.clear(); app = nullptr;
    }
};
BindBaseline bindBaseline;

struct BindPublication final : SceneData::Publication {
    BindBaseline next;
    uint64_t version = revision;

    explicit BindPublication(const MMDApp& app) {
        next.app = &app;
        next.generation = app.SceneGeneration();
        next.counts = BindCounts(app);
        next.slots.resize(kModelSlotCount + 255u);
    }

    // Only the scalar draw state is common to every capture. Unselected
    // rows share the previous immutable details without copying any arrays.
    BindObservation* Stage(const void* token, uint32_t kind, uint32_t slot, const SceneIdentity::Entry& entry) {
        auto [it, added] = next.objects.try_emplace(token);
        if (!added) return nullptr;
        auto& row = it->second;
        const auto index = BindBaseline::Index(kind, slot);
        const auto old = bindBaseline.objects.find(token);
        if (old != bindBaseline.objects.end() && Same(old->second.object, entry.object) &&
            bindBaseline.app == next.app && bindBaseline.generation == next.generation) {
            row = old->second;
        } else {
            row.token = token;
            row.identity = &entry;
            row.object = entry.object;
            row.stamps.structureRevision = row.stamps.meshRevision = row.stamps.materialRevision = revision + 1;
            row.stamps.poseRevision = 1;
        }
        const auto previousRank = row.sources.rank;
        const auto previousVisibility = row.sources.visible;
        row.sources.Read(*next.app, token, kind, MMS_CHANNEL_DRAW_ORDER, next.counts);
        if (row.index != index || row.sources.rank != previousRank || row.sources.visible != previousVisibility) {
            row.stamps.structureRevision = revision + 1;
            row.stamps.dirtyChannels |= row.stamps.observedChannels & MMS_CHANNEL_DRAW_ORDER;
        }
        row.stamps.observedChannels |= MMS_CHANNEL_DRAW_ORDER;
        row.index = index;
        next.slots[index] = &row;
        if (row.stamps.structureRevision == revision + 1) version = revision + 1;
        return &row;
    }

    void Observe(BindObservation& row, MmsObjectV1& object, std::shared_ptr<BindDetails> details) {
        auto& s = row.stamps;
        auto& current = details->channels;
        uint64_t observed = MMS_CHANNEL_DRAW_ORDER;
        if (details->bones) observed |= MMS_CHANNEL_BONES;
        for (const auto& entry : current) observed |= entry.first;
        const auto changed = revision + 1;
        if (row.details) {
            const auto& old = *row.details;
            if (old.metadata != details->metadata ||
                (old.bones && details->bones && *old.bones != *details->bones))
                s.structureRevision = changed;
            if (!details->bones) details->bones = old.bones;
            for (const auto& [key, digest] : old.channels) {
                const auto [at, inserted] = current.try_emplace(key, digest);
                if (inserted || at->second == digest) continue;
                if (key == bindTopologyDigest) s.topologyRevision = s.meshRevision = changed;
                else if (key == MMS_CHANNEL_MESH) s.vertexRevision = s.meshRevision = changed;
                else if (key == MMS_CHANNEL_BINDING) s.bindingRevision = s.meshRevision = changed;
                else if (key == MMS_CHANNEL_TEXTURES) s.textureRevision = s.materialRevision = changed;
                else if (key == MMS_CHANNEL_MATERIALS) s.materialRevision = changed;
                else s.structureRevision = changed;
            }
        }
        // First observation establishes the detail key without invalidating
        // unrelated clients. Partial reads never acknowledge omitted channels.
        if ((observed & MMS_CHANNEL_MESH) && !s.vertexRevision) s.vertexRevision = s.topologyRevision = s.meshRevision;
        if ((observed & MMS_CHANNEL_BINDING) && !s.bindingRevision) s.bindingRevision = s.meshRevision;
        if ((observed & MMS_CHANNEL_TEXTURES) && !s.textureRevision) s.textureRevision = s.materialRevision;
        // Several channels share native storage. Preserve outstanding users of
        // a replaced table before the partial read adopts its new address.
        auto latest = row.sources;
        latest.Read(*next.app, row.token, object.kind, observed, next.counts);
        s.dirtyChannels |= row.sources.Changes(latest) & s.observedChannels;
        s.observedChannels |= observed;
        s.dirtyChannels &= ~observed;
        row.sources = latest;
        row.details = std::move(details);
        if (s.structureRevision == changed || s.meshRevision == changed || s.materialRevision == changed) version = changed;
        object.structureRevision = s.structureRevision;
        object.meshRevision = s.meshRevision;
        object.materialRevision = s.materialRevision;
        object.poseRevision = s.poseRevision;
    }
    void Commit() noexcept override {
        if (version != revision) {
            for (const auto& [token, row] : next.objects) {
                if (row.stamps.vertexRevision == version || row.stamps.bindingRevision == version)
                    ++row.identity->skinBindingRevision;
            }
        }
        revision = version;
        bindBaseline.app = next.app;
        bindBaseline.generation = next.generation;
        bindBaseline.counts = next.counts;
        bindBaseline.objects.swap(next.objects);
        bindBaseline.slots = std::move(next.slots);
        next.objects.clear();
    }
};
void Identity(float* matrix) { std::fill(matrix, matrix + 16, 0.f); matrix[0] = matrix[5] = matrix[10] = matrix[15] = 1; }
template<class T> void Append(std::vector<unsigned char>& bytes, const T& value) {
    static_assert(std::is_trivially_copyable<T>::value, "identity scalar");
    const auto* first = reinterpret_cast<const unsigned char*>(&value); bytes.insert(bytes.end(), first, first + sizeof(value));
}
void Append(std::vector<unsigned char>& bytes, MmsString text) {
    Append(bytes, text.bytes); bytes.insert(bytes.end(), text.data, text.data + text.bytes);
}
struct Reader {
    const std::vector<uint8_t>& bytes; size_t offset = 0;
    template<class T> T Get() {
        if (bytes.size() - offset < sizeof(T)) throw std::invalid_argument("truncated identity record");
        T value; std::memcpy(&value, bytes.data() + offset, sizeof(value)); offset += sizeof(value); return value;
    }
};
const void* Token(const MMDApp& app, uint32_t kind, uint32_t slot) {
    if (slot >= (kind == MMS_OBJECT_MODEL ? kModelSlotCount : 255u) || (kind != MMS_OBJECT_MODEL && kind != MMS_OBJECT_ACCESSORY)) throw std::invalid_argument("identity object slot");
    return kind == MMS_OBJECT_MODEL ? static_cast<const void*>(app.ModelSlot(slot)) : app.AccessorySlot(slot);
}
MmsResult QueryBindRevisions(MMDApp* app, MmsObjectRef object, uint32_t kind, uint32_t slot,
                             MmsSceneRevisionsV1& out) noexcept {
    if (!app || app->sceneRecoveryPending || app->SceneMutationInProgress() || !app->WindowLayoutReady())
        return MMS_E_NOT_READY;
    if (kind == MMS_OBJECT_MODEL && slot >= kModelSlotCount) return MMS_E_ARGUMENT;
    const auto* token = Token(*app, kind, slot);
    if (!token) return MMS_E_STALE;
    if (bindBaseline.app != app || bindBaseline.generation != app->SceneGeneration()) return MMS_E_NOT_READY;
    const auto* row = bindBaseline.slots[BindBaseline::Index(kind, slot)];
    if (!row) return MMS_E_NOT_READY;
    if (row->token != token || !Same(row->object, object) || !row->identity ||
        !row->identity->published || !row->identity->present || !Same(row->identity->object, object))
        return MMS_E_STALE;
    auto result = row->stamps;
    BindSources current;
    current.Read(*app, token, kind, result.observedChannels, bindBaseline.counts);
    result.dirtyChannels |= row->sources.Changes(current) & result.observedChannels;
    out = result;
    return MMS_OK;
}
void EnsureBones(const void* token, uint32_t kind) {
    identities.Get(token);
    if (kind == MMS_OBJECT_MODEL) {
        const auto* model = mdl::Mdl(static_cast<const unsigned char*>(token));
        for (uint32_t i = 0; i < model->boneCount; ++i) identities.Element(token, MMS_CHANNEL_BONES, i);
    }
}
MmsResult CaptureBindBones(const void* token, const mdl::ModelRecord& model, SceneData& data,
                           std::vector<MmsBoneV1>& bones, std::vector<unsigned char>& fingerprint) {
    if (model.boneCount && !model.boneTable) return MMS_E_NOT_READY;
    bones.resize(model.boneCount);
    fingerprint.reserve(size_t(model.boneCount) * 112);
    // Resolve each identity once, including parents stored after their children.
    for (uint32_t i = 0; i < model.boneCount; ++i)
        bones[i].id = bones[i].sourceId = identities.Element(token, MMS_CHANNEL_BONES, i);
    for (uint32_t i = 0; i < model.boneCount; ++i) {
        const auto& source = model.boneTable[i]; auto& bone = bones[i]; bone.h = Header<MmsBoneV1>();
        bone.name = data.Keep(Utf8(text_encoding::BoneName(source, false))); bone.flags = source.flags;
        for (auto* matrix : {bone.local, bone.world, bone.bindWorld, bone.inverseBindWorld}) Identity(matrix);
        const bool parent = source.parent >= 0 && uint32_t(source.parent) < model.boneCount;
        if (parent) bone.parentId = bones[source.parent].id;
        for (unsigned axis = 0; axis < 3; ++axis) {
            bone.world[12 + axis] = bone.bindWorld[12 + axis] = source.position[axis];
            bone.inverseBindWorld[12 + axis] = -source.position[axis];
            bone.local[12 + axis] = source.position[axis] - (parent ? model.boneTable[source.parent].position[axis] : 0);
        }
        Append(fingerprint, bone.id); Append(fingerprint, bone.parentId); Append(fingerprint, bone.name);
        Append(fingerprint, bone.flags); Append(fingerprint, bone.bindWorld);
    }
    return MMS_OK;
}
MmsResult Capture(MMDApp* app, const MmsSceneQueryV1& query, std::shared_ptr<const SceneData>& out) {
    if (!app || app->SceneMutationInProgress() || !app->WindowLayoutReady()) return MMS_E_NOT_READY;
    // Each additional stage is published separately after its actual pipeline
    // boundary is captured. Bind data never substitutes for an evaluated pose.
    constexpr auto supported = bindGeometryChannels | bindDefinitionChannels | MMS_CHANNEL_BONES | MMS_CHANNEL_DRAW_ORDER;
    if (query.stage != MMS_STAGE_BIND || (query.channels & ~supported)) return MMS_E_UNSUPPORTED;
    auto data = std::make_shared<SceneData>();
    data->sceneGeneration = app->SceneGeneration();
    data->time = Normalize({app->CurrentFrame(), 30}); data->supported = supported;
    if (!(query.flags & MMS_SCENE_CURRENT_TIME)) {
        const auto requestedTime = Normalize(query.time);
        if (requestedTime.numerator != data->time.numerator || requestedTime.denominator != data->time.denominator) return MMS_E_NOT_READY;
    }
    std::map<MmsId, uint64_t, IdLess> selected;
    for (size_t i = 0; i < query.objects.count; ++i) {
        MmsObjectRef ref;
        std::memcpy(&ref, static_cast<const unsigned char*>(query.objects.data) + i * query.objects.stride, sizeof(ref));
        if (Empty(ref.id) || !ref.generation || !selected.emplace(ref.id, ref.generation).second)
            return MMS_E_ARGUMENT;
    }
    auto pending = std::make_unique<BindPublication>(*app);
    const auto counts = pending->next.counts;
    const auto size = size_t(counts.models + counts.accessories);
    data->objects.reserve(selected.empty() ? size : (std::min)(size, selected.size()));
    for (uint32_t kind : {MMS_OBJECT_MODEL, MMS_OBJECT_ACCESSORY}) {
        const uint32_t slots = kind == MMS_OBJECT_MODEL ? kModelSlotCount : 255;
        for (uint32_t slot = 0; slot < slots; ++slot) {
            const void* token = Token(*app, kind, slot);
            if (!token) continue;
            const auto& identity = identities.Get(token);
            auto* row = pending->Stage(token, kind, slot, identity);
            if (!row) return MMS_E_NOT_READY; // The same native object cannot occupy two slots.
            if (!selected.empty()) {
                const auto match = selected.find(identity.object.id);
                if (match == selected.end() || match->second != identity.object.generation) continue;
            }

            auto details = std::make_shared<BindDetails>();
            auto& record = data->objects.emplace_back();
            auto& object = record.object;
            object.h = Header<MmsObjectV1>();
            object.object = identity.object;
            object.kind = kind;
            object.visible = row->sources.visible;
            Identity(object.world);
            if (kind == MMS_OBJECT_MODEL) {
                const auto& model = *mdl::Mdl(static_cast<const unsigned char*>(token));
                object.name = data->Keep(Utf8(text_encoding::ModelName(model, false)));
                object.sourcePath = data->Keep(Utf8(model.path));
            } else {
                const auto& accessory = *static_cast<const mdl::AccessoryRecord*>(token);
                object.sourcePath = data->Keep(Utf8(accessory.sourcePath));
                if (!std::memchr(accessory.name, 0, sizeof accessory.name)) return MMS_E_NOT_READY;
                const auto label = accessory.name[0] ? text_encoding::Display(accessory.name) : fs::path(accessory.sourcePath).stem().native();
                if (accessory.name[0] && label.empty()) return MMS_E_NOT_READY;
                object.name = data->Keep(Utf8(label));
            }
            Append(details->metadata, object.name);
            Append(details->metadata, object.sourcePath);
            if (query.channels & (MMS_CHANNEL_BONES | MMS_CHANNEL_BINDING)) {
                auto bytes = std::make_shared<std::vector<unsigned char>>();
                std::vector<MmsBoneV1> bones;
                if (kind == MMS_OBJECT_MODEL) {
                    const auto& model = *mdl::Mdl(static_cast<const unsigned char*>(token));
                    if (auto r = CaptureBindBones(token, model, *data, bones, *bytes)) return r;
                }
                details->bones = std::move(bytes);
                record.values.emplace(MMS_CHANNEL_BONES, data->Keep(std::move(bones)));
            }
            if (query.channels & MMS_CHANNEL_DRAW_ORDER) {
                record.values.emplace(MMS_CHANNEL_DRAW_ORDER,
                    data->Keep(std::vector<MmsDrawOrderV1>{{Header<MmsDrawOrderV1>(), row->sources.rank, slot}}));
            }
            if (auto r = CaptureBindGeometry(identities, *data, record, token, kind, query.channels,
                                             details->channels, app->Renderer())) return r;
            if (auto r = CaptureBindDefinitions(identities, *data, record, token, kind, query.channels,
                                                details->channels)) return r;
            pending->Observe(*row, object, std::move(details));
        }
    }
    if (pending->next.objects.size() != bindBaseline.objects.size()) pending->version = revision + 1;
    data->revision = data->structure = pending->version;
    data->pose = 1;
#if !MMD_ORIGINAL_PROFILE
    // Transactions begin against the published history revision. Per-object
    // structural and mesh revisions still track the bind-geometry fingerprint.
    if (auto result = ReadEditRevision(app, data->revision)) return result;
#endif
    data->publication = std::move(pending);
    out = std::move(data); return MMS_OK;
}
#if !MMD_ORIGINAL_PROFILE
void ChargeSceneEvaluation(uint64_t& bytes, uint64_t count, uint64_t stride, uint64_t limit) {
    if (bytes > limit || (stride && count > (limit - bytes) / stride))
        throw std::length_error("scene evaluation host budget");
    bytes += count * stride;
}
bool SameSceneIdentity(const BoneSceneIdentity& internal, const MmsObjectRef& object) noexcept {
    return internal.lo == object.id.lo && internal.hi == object.id.hi &&
        internal.generation == object.generation;
}
MmsResult ReadFrozenImpulse(const BoneEvaluationFrame* frame, uint32_t index,
                            MmsEvaluationImpulseV1* out, uint32_t* count) {
    if (!frame) return MMS_E_NOT_FOUND;
    if (count) {
        *count = frame->ImpulseCount();
        return MMS_OK;
    }
    pmx21::ImpulseApplication command{};
    if (!frame->ImpulseAt(index, command)) return MMS_E_NOT_FOUND;
    MmsEvaluationImpulseV1 value{};
    value.h = Header<MmsEvaluationImpulseV1>();
    value.rigidIndex = static_cast<uint32_t>(command.entry.rigid);
    if (command.entry.local) value.flags |= MMS_EVALUATION_IMPULSE_LOCAL;
    if (command.entry.ResetsMotion()) value.flags |= MMS_EVALUATION_IMPULSE_RESET;
    value.weight = command.weight;
    std::copy_n(command.entry.velocity, 3, value.linearImpulse);
    std::copy_n(command.entry.torque, 3, value.angularImpulse);
    *out = value;
    return MMS_OK;
}

bool ReadFrozenPhysicsDisabled(const BoneEvaluationFrame* frame, uint32_t bone, bool& disabled) {
    BoneEvaluationPose pose;
    if (!frame || !frame->BoneAt(bone, pose)) return false;
    disabled = pose.physicsDisabled;
    return true;
}

MmsResult ReadFrozenBakedBoneKey(const BoneEvaluationFrame* frame, uint32_t bone,
                                MmsBoneMotionKeyV1& out) {
    BonePhysicsBakePose pose;
    if (!frame || !frame->PhysicsBakePoseAt(bone, pose)) return MMS_E_NOT_FOUND;
    const auto finite = [](const auto& channels) {
        return std::all_of(channels.begin(), channels.end(), [](float value) { return std::isfinite(value); });
    };
    if (!finite(pose.position) || !finite(pose.rotation) || !finite(pose.scale.v)) return MMS_E_FAILED;
    double norm = 0;
    for (const auto term : pose.rotation) norm += double(term) * term;
    if (norm < 1e-12 || norm > 1e12) return MMS_E_FAILED;
    MmsBoneMotionKeyV1 key{};
    key.h = Header<MmsBoneMotionKeyV1>();
    key.flags = MMS_MOTION_KEY_NATIVE_CONTROLS | MMS_MOTION_KEY_PHYSICS_KNOWN | MMS_MOTION_KEY_PHYSICS_DISABLED;
    std::copy(pose.position.begin(), pose.position.end(), key.position);
    std::copy(pose.rotation.begin(), pose.rotation.end(), key.rotation);
    std::copy(pose.scale.v.begin(), pose.scale.v.end(), key.scale);
    const auto linear = bone_scale::LinearCurve();
    for (int point = 0; point < 4; ++point)
        std::fill_n(key.interpolation + point * 4, 4, linear[point]);
    std::copy(linear.begin(), linear.end(), key.scaleInterpolation);
    out = key;
    return MMS_OK;
}

MmsResult CaptureEvaluationScene(MMDApp* app, uint64_t limit,
    std::shared_ptr<const EvaluationSceneSourceData>& out, bool signedScene = false) {
    if (!app || app->SceneMutationInProgress() || !app->WindowLayoutReady()) return MMS_E_NOT_READY;
    uint64_t hostRevision = 0;
    if (auto status = ReadEvaluationRevision(app, hostRevision)) return status;
    // Includes source closure/control blocks and the private math context's
    // object, implementation and DLL lease bookkeeping. The shared OS DLL
    // image itself is not a per-source allocation or part of retained storage.
    constexpr uint64_t sourceOverhead = sizeof(EvaluationSceneSourceData) + 1024;
    uint64_t bytes = 0;
    ChargeSceneEvaluation(bytes, 1, sourceOverhead, limit);
    uint64_t identityBytes = sizeof(EvaluationSceneModels) + 256;
    ChargeSceneEvaluation(bytes, 1, identityBytes, limit);
    uint64_t morphDefinitionMinimum = 0;
    uint32_t count = 0;
    // Preflight all public metadata before allocating model or bone vectors.
    // Slot scans include invisible models and future-only dependency targets.
    for (uint32_t slot = 0; slot < kModelSlotCount; ++slot) {
        const auto* raw = app->ModelSlot(slot); if (!raw) continue;
        const auto* known = identities.Retained(raw);
        if (known && (!known->present || !known->published)) return MMS_E_STALE;
        const auto& model = *mdl::Mdl(raw);
        if (model.boneCount && !model.boneTable) return MMS_E_NOT_READY;
        if (model.morphCount > INT32_MAX || (model.morphCount && !model.morphs)) return MMS_E_STALE;
        ChargeSceneEvaluation(bytes, 1, sizeof(EvaluationSceneModelData), limit);
        ChargeSceneEvaluation(bytes, model.boneCount, sizeof(MmsId), limit);
        // Check a retained-data lower bound before scanning headers. The
        // actual snapshot later owns and charges these records, so this
        // temporary bound must not also enter the wrapper's retained bytes.
        ChargeSceneEvaluation(morphDefinitionMinimum, model.morphCount, sizeof(MorphDefinition), limit - bytes);
        for (uint32_t morph = 0; morph < model.morphCount; ++morph) {
            const auto& definition = model.morphs[morph];
            const bool pmx = model.physicsMode == 2;
            if ((pmx && definition.type > 10) || definition.impulseEntries ||
                (definition.impulse2Entries && (!pmx || definition.type != 10))) return MMS_E_UNSUPPORTED;
        }
        ++count;
    }
    auto models = std::make_shared<EvaluationSceneModels>();
    models->resize(count);
    ChargeSceneEvaluation(bytes, models->capacity() - count, sizeof(EvaluationSceneModelData), limit);
    // The input list is temporary, bounded by the host's fixed slot table;
    // neither it nor its live pointers enter a published source or callback.
    std::array<BoneSceneModelInput, kModelSlotCount> inputs{};
    uint32_t index = 0;
    for (uint32_t slot = 0; slot < kModelSlotCount; ++slot) {
        const auto* raw = app->ModelSlot(slot); if (!raw) continue;
        const auto& model = *mdl::Mdl(raw);
        auto& record = (*models)[index];
        record.object = identities.Get(raw).object;
        record.slot = slot;
        record.bones.resize(model.boneCount);
        ChargeSceneEvaluation(bytes, record.bones.capacity() - model.boneCount, sizeof(MmsId), limit);
        for (uint32_t bone = 0; bone < model.boneCount; ++bone)
            record.bones[bone] = identities.Element(raw, MMS_CHANNEL_BONES, bone);
        inputs[index++] = {slot, {record.object.id.lo, record.object.id.hi, record.object.generation}, raw,
            signedScene ? app : nullptr};
    }
    // Everything charged so far except the source wrapper belongs to the
    // immutable identity map. Frames pay this full amount independently.
    identityBytes = bytes - sourceOverhead;
    auto math = BoneTransformContext::Create();
    if (!math) return MMS_E_NOT_READY;
    std::shared_ptr<const BoneSceneSource> source;
    try {
        source = BoneSceneSource::Capture(inputs.data(), count, limit - bytes);
    } catch (const std::invalid_argument&) {
        // The plugin supplies only budgets; invalid frozen model definitions
        // or parent targets describe stale host data, not malformed arguments.
        return MMS_E_STALE;
    }
    if (!source || source->ModelCount() != count) return MMS_E_FAILED;
    ChargeSceneEvaluation(bytes, 1, source->RetainedBytes(), limit);
    for (uint32_t i = 0; i < count; ++i) {
        BoneSceneModelInfo info{};
        if (!source->ModelAt(i, info) || info.slot != inputs[i].slot ||
            !SameSceneIdentity(info.identity, (*models)[i].object) ||
            info.boneCount != (*models)[i].bones.size()) return MMS_E_FAILED;
    }
    auto data = std::make_shared<EvaluationSceneSourceData>();
    data->models = std::move(models);
    data->hostRevision = hostRevision;
    data->sceneGeneration = app->SceneGeneration();
    data->sceneRevision = app->SceneRevision();
    data->retainedBytes = bytes;
    auto evaluate = [source = std::move(source), math = std::move(math),
        models = data->models, identityBytes](const EvaluationTime& time, uint64_t frameLimit,
        uint64_t workspaceLimit, std::shared_ptr<const EvaluationSceneFrameData>& result,
        const std::vector<BoneScenePhysicsSeed>* physics) -> MmsResult {
        // Candidate frame metadata and shared identity storage stay covered
        // while the internal evaluator uses the remainder of the reservation.
        // Nested solver scratch remains subject to its documented limitations.
        uint64_t wrapperBytes = 0;
        const auto bound = (std::min)(frameLimit, workspaceLimit);
        ChargeSceneEvaluation(wrapperBytes, 1, sizeof(EvaluationSceneFrameData) + 512, bound);
        ChargeSceneEvaluation(wrapperBytes, 1, identityBytes, bound);
        ChargeSceneEvaluation(wrapperBytes, models->size(), sizeof(uint8_t), bound);
        auto candidate = std::make_shared<EvaluationSceneFrameData>();
        candidate->models = models;
        candidate->visibility.resize(models->size());
        ChargeSceneEvaluation(wrapperBytes, candidate->visibility.capacity() - models->size(), sizeof(uint8_t), bound);
        std::shared_ptr<const BoneSceneFrame> frame = source->EvaluateAt(time, *math,
            frameLimit - wrapperBytes, workspaceLimit - wrapperBytes, physics);
        if (!frame || frame->ModelCount() != models->size() || frame->Frame() != time.Frame()) return MMS_E_FAILED;
        uint64_t frameBytes = wrapperBytes;
        ChargeSceneEvaluation(frameBytes, 1, frame->RetainedBytes(), frameLimit);
        for (uint32_t model = 0; model < frame->ModelCount(); ++model) {
            BoneSceneModelInfo info{}, captured{}; const auto* child = frame->ModelFrame(model);
            if (!source->ModelAt(model, captured) || !frame->ModelAt(model, info) || info.slot != captured.slot ||
                !SameSceneIdentity(info.identity, (*models)[model].object) ||
                info.boneCount != (*models)[model].bones.size() || !child ||
                child->BoneCount() != info.boneCount || child->Frame() != time.Frame()) return MMS_E_FAILED;
            candidate->visibility[model] = child->Visibility();
        }
        candidate->retainedBytes = frameBytes;
        // This closure deliberately retains only the independent frame, never
        // the source, its accounting Payload, the math context or live host.
        candidate->readImpulse = [frame](uint32_t model, uint32_t index, MmsEvaluationImpulseV1* out, uint32_t* count) {
            return ReadFrozenImpulse(frame->ModelFrame(model), index, out, count);
        };
        candidate->physicsDisabled = [frame](uint32_t model, uint32_t bone, bool& disabled) {
            return ReadFrozenPhysicsDisabled(frame->ModelFrame(model), bone, disabled);
        };
        if (physics) candidate->readBakedBoneKey = [frame](uint32_t model, uint32_t bone, MmsBoneMotionKeyV1& out) {
            return ReadFrozenBakedBoneKey(frame->ModelFrame(model), bone, out);
        };
        candidate->sample = [frame = std::move(frame)](uint32_t model, uint32_t bone,
            MmsEvaluationScenePoseV1& out) -> MmsResult {
            const auto* child = frame->ModelFrame(model);
            BoneEvaluationPose pose;
            if (!child || !child->BoneAt(bone, pose)) return MMS_E_NOT_FOUND;
            MmsEvaluationScenePoseV1 value{}; value.h = Header<MmsEvaluationScenePoseV1>();
            std::copy(pose.rigid.begin(), pose.rigid.end(), value.rigid);
            std::copy(pose.scaled.begin(), pose.scaled.end(), value.scaled);
            std::copy(pose.attachment[0].begin(), pose.attachment[0].end(), value.attachmentBefore);
            std::copy(pose.attachment[1].begin(), pose.attachment[1].end(), value.attachmentAfter);
            std::copy(pose.jointPosition.begin(), pose.jointPosition.end(), value.jointPosition);
            // The store fills the public bone ID from the same frozen map.
            out = value; return MMS_OK;
        };
        result = std::move(candidate); return MMS_OK;
    };
    data->evaluate = [evaluate](const EvaluationTime& time, uint64_t frameLimit, uint64_t workspaceLimit,
        std::shared_ptr<const EvaluationSceneFrameData>& result) {
        return evaluate(time, frameLimit, workspaceLimit, result, nullptr);
    };
    data->evaluatePhysics = std::move(evaluate);
    out = std::move(data); return MMS_OK;
}
// Both binding and evaluated records use the same public layout. Internal
// additional UVs are already group-first, and disabled groups are zero.
template<class Vertex>
MmsEvaluationMeshVertexV1 PublicMeshVertex(const Vertex& input) {
    MmsEvaluationMeshVertexV1 value{};
    value.h = Header<MmsEvaluationMeshVertexV1>();
    std::copy(input.position.begin(), input.position.end(), value.position);
    std::copy(input.normal.begin(), input.normal.end(), value.normal);
    std::copy(input.uv.begin(), input.uv.end(), value.uv);
    for (uint32_t group = 0; group < 4; ++group)
        std::copy(input.additionalUv[group].begin(), input.additionalUv[group].end(),
                  value.additionalUv + group * 4);
    return value;
}

MmsResult CaptureEvaluationMeshScene(MMDApp* app, uint64_t limit,
    std::shared_ptr<const EvaluationSceneSourceData>& out, bool includeMaterials = false, bool includeReferences = false,
    bool signedScene = false) {
    if (!app || app->SceneMutationInProgress() || !app->WindowLayoutReady()) return MMS_E_NOT_READY;
    uint64_t hostRevision = 0;
    if (auto status = ReadEvaluationRevision(app, hostRevision)) return status;
    // Includes source closure/control blocks and the private math context's
    // object, implementation and DLL lease bookkeeping. The shared OS DLL
    // image itself is not a per-source allocation or part of retained storage.
    constexpr uint64_t sourceOverhead = sizeof(EvaluationSceneSourceData) + 1024;
    uint64_t bytes = 0;
    ChargeSceneEvaluation(bytes, 1, sourceOverhead, limit);
    uint64_t identityBytes = sizeof(EvaluationSceneModels) + 256;
    ChargeSceneEvaluation(bytes, 1, identityBytes, limit);
    // A separate immutable material identity map is allocated only for the
    // explicit 1.6 source. Frames charge their own full share of this map.
    if (includeMaterials)
        ChargeSceneEvaluation(bytes, 1, sizeof(EvaluationMaterialIds) + 256, limit);
    uint64_t morphDefinitionMinimum = 0;
    uint32_t count = 0;
    // Preflight all public metadata before allocating model or bone vectors.
    // Slot scans include invisible models and future-only dependency targets.
    for (uint32_t slot = 0; slot < kModelSlotCount; ++slot) {
        const auto* raw = app->ModelSlot(slot); if (!raw) continue;
        const auto* known = identities.Retained(raw);
        if (known && (!known->present || !known->published)) return MMS_E_STALE;
        const auto& model = *mdl::Mdl(raw);
        if (model.boneCount && !model.boneTable) return MMS_E_NOT_READY;
        if (model.morphCount > INT32_MAX || (model.morphCount && !model.morphs)) return MMS_E_STALE;
        ChargeSceneEvaluation(bytes, 1, sizeof(EvaluationSceneModelData), limit);
        ChargeSceneEvaluation(bytes, model.boneCount, sizeof(MmsId), limit);
        if (includeMaterials) {
            ChargeSceneEvaluation(bytes, 1, sizeof(std::vector<MmsId>), limit);
            ChargeSceneEvaluation(bytes, model.materialCount, sizeof(MmsId), limit);
        }
        // Check a retained-data lower bound before scanning headers. The
        // actual snapshot later owns and charges these records, so this
        // temporary bound must not also enter the wrapper's retained bytes.
        ChargeSceneEvaluation(morphDefinitionMinimum, model.morphCount, sizeof(MorphDefinition), limit - bytes);
        for (uint32_t morph = 0; morph < model.morphCount; ++morph) {
            const auto& definition = model.morphs[morph];
            const bool pmx = model.physicsMode == 2;
            if ((pmx && definition.type > 10) || definition.impulseEntries ||
                (definition.impulse2Entries && (!pmx || definition.type != 10))) return MMS_E_UNSUPPORTED;
        }
        ++count;
    }
    auto models = std::make_shared<EvaluationSceneModels>();
    models->resize(count);
    ChargeSceneEvaluation(bytes, models->capacity() - count, sizeof(EvaluationSceneModelData), limit);
    std::shared_ptr<EvaluationMaterialIds> materialIds;
    if (includeMaterials) {
        materialIds = std::make_shared<EvaluationMaterialIds>();
        materialIds->resize(count);
        ChargeSceneEvaluation(bytes, materialIds->capacity() - count, sizeof(std::vector<MmsId>), limit);
    }
    // The input list is temporary, bounded by the host's fixed slot table;
    // neither it nor its live pointers enter a published source or callback.
    std::array<BoneSceneModelInput, kModelSlotCount> inputs{};
    uint32_t index = 0;
    for (uint32_t slot = 0; slot < kModelSlotCount; ++slot) {
        const auto* raw = app->ModelSlot(slot); if (!raw) continue;
        const auto& model = *mdl::Mdl(raw);
        auto& record = (*models)[index];
        record.object = identities.Get(raw).object;
        record.slot = slot;
        record.bones.resize(model.boneCount);
        ChargeSceneEvaluation(bytes, record.bones.capacity() - model.boneCount, sizeof(MmsId), limit);
        for (uint32_t bone = 0; bone < model.boneCount; ++bone)
            record.bones[bone] = identities.Element(raw, MMS_CHANNEL_BONES, bone);
        if (materialIds) {
            auto& ids = (*materialIds)[index];
            ids.resize(model.materialCount);
            ChargeSceneEvaluation(bytes, ids.capacity() - model.materialCount, sizeof(MmsId), limit);
            for (uint32_t material = 0; material < model.materialCount; ++material)
                ids[material] = identities.Element(raw, MMS_CHANNEL_MATERIALS, material);
        }
        inputs[index++] = {slot, {record.object.id.lo, record.object.id.hi, record.object.generation}, raw,
            signedScene ? app : nullptr};
    }
    // Everything charged so far except the source wrapper belongs to the
    // immutable identity map. Frames pay this full amount independently.
    identityBytes = bytes - sourceOverhead;
    auto math = BoneTransformContext::Create();
    if (!math) return MMS_E_NOT_READY;
    std::shared_ptr<const MeshSceneSource> source;
    try {
        source = includeReferences ? MeshSceneSource::CaptureWithMaterialReferences(inputs.data(), count, limit - bytes)
                 : includeMaterials ? MeshSceneSource::CaptureWithMaterials(inputs.data(), count, limit - bytes)
                                  : MeshSceneSource::Capture(inputs.data(), count, limit - bytes);
    } catch (const MeshDefinitionUnsupported&) {
        return MMS_E_UNSUPPORTED;
    } catch (const std::invalid_argument&) {
        // The plugin supplies only budgets; invalid frozen model definitions
        // or parent targets describe stale host data, not malformed arguments.
        return MMS_E_STALE;
    }
    if (!source || source->ModelCount() != count || source->HasMaterials() != includeMaterials || source->HasMaterialReferences()!=includeReferences) return MMS_E_FAILED;
    ChargeSceneEvaluation(bytes, 1, source->RetainedBytes(), limit);
    for (uint32_t i = 0; i < count; ++i) {
        BoneSceneModelInfo info{};
        if (!source->ModelAt(i, info) || info.slot != inputs[i].slot ||
            !SameSceneIdentity(info.identity, (*models)[i].object) ||
            info.boneCount != (*models)[i].bones.size()) return MMS_E_FAILED;
        if (materialIds && (!source->MeshAt(i) || source->MeshAt(i)->MaterialCount() != (*materialIds)[i].size())) return MMS_E_FAILED;
    }
    auto data = std::make_shared<EvaluationSceneSourceData>();
    data->models = std::move(models);
    data->hostRevision = hostRevision;
    data->sceneGeneration = app->SceneGeneration();
    data->sceneRevision = app->SceneRevision();
    data->retainedBytes = bytes;
    data->materialIds = std::move(materialIds);
    if (includeReferences) {
        static_assert(sizeof(wchar_t)==sizeof(uint16_t), "Windows UTF-16 code units");
        data->references=[source](uint32_t model,uint32_t index,MmsEvaluationMaterialReferencesV1& out)->MmsResult {
            MeshSceneMaterialReferences ref{};if(!source->MaterialReferencesAt(model,index,ref))return MMS_E_NOT_FOUND;
            MmsEvaluationMaterialReferencesV1 value{};
            std::copy(ref.texturePath.begin(),ref.texturePath.end(),value.texturePath);
            std::copy(ref.spherePath.begin(),ref.spherePath.end(),value.spherePath);
            std::copy(ref.toonPath.begin(),ref.toonPath.end(),value.toonPath);
            value.flags=ref.physicsMode==2 ? MMS_EVALUATION_MATERIAL_FORMAT_PMX : MMS_EVALUATION_MATERIAL_FORMAT_PMD;
            value.toonReference=ref.toonReference;value.sphereMode=ref.sphereMode;value.materialFlags=ref.flags;
            out=value;return MMS_OK;
        };
        data->toonTable=[source](uint32_t model,MmsEvaluationToonTableV1& out)->MmsResult {
            MeshSceneToonTableReferences ref{};if(!source->ToonTableReferencesAt(model,ref))return MMS_E_NOT_FOUND;
            MmsEvaluationToonTableV1 value{};
            std::copy(ref.modelDirectory.begin(),ref.modelDirectory.end(),value.modelDirectory);
            for(size_t i=0;i<ref.fileNames.size();++i)std::memcpy(value.fileNames[i],ref.fileNames[i].data(),ref.fileNames[i].size());
            out=value;return MMS_OK;
        };
    }
    // Each topology callback owns only this frozen source. No live model,
    // host pointer, math context or evaluated frame is retained here.
    data->meshInfo = [source, models = data->models](uint32_t model,
        MmsEvaluationMeshInfoV1& out) -> MmsResult {
        const auto* mesh = source->MeshAt(model);
        if (!mesh || model >= models->size()) return MMS_E_NOT_FOUND;
        MmsEvaluationMeshInfoV1 value{}; value.h = Header<MmsEvaluationMeshInfoV1>();
        value.object = (*models)[model].object;
        value.vertexCount = mesh->VertexCount(); value.indexCount = mesh->IndexCount();
        value.materialCount = mesh->MaterialCount(); value.additionalUvCount = mesh->AdditionalUvCount();
        value.flags = MMS_EVALUATION_MESH_TOPOLOGY | MMS_EVALUATION_MESH_CPU_VERTICES;
        out = value; return MMS_OK;
    };
    data->meshIndex = [source](uint32_t model, uint32_t index, uint32_t& out) -> MmsResult {
        const auto* mesh = source->MeshAt(model);
        uint32_t value = 0;
        if (!mesh || !mesh->IndexAt(index, value)) return MMS_E_NOT_FOUND;
        out = value; return MMS_OK;
    };
    data->meshMaterial = [source](uint32_t model, uint32_t index,
        MmsEvaluationMeshMaterialV1& out) -> MmsResult {
        const auto* mesh = source->MeshAt(model); MeshDefinitionMaterial material;
        if (!mesh || !mesh->MaterialAt(index, material)) return MMS_E_NOT_FOUND;
        MmsEvaluationMeshMaterialV1 value{}; value.h = Header<MmsEvaluationMeshMaterialV1>();
        value.firstIndex = material.firstIndex; value.indexCount = material.indexCount;
        out = value; return MMS_OK;
    };
    data->meshBindVertex = [source](uint32_t model, uint32_t index,
        MmsEvaluationMeshVertexV1& out) -> MmsResult {
        const auto* mesh = source->MeshAt(model); MeshDefinitionVertex vertex;
        if (!mesh || !mesh->VertexAt(index, vertex)) return MMS_E_NOT_FOUND;
        out = PublicMeshVertex(vertex); return MMS_OK;
    };
    auto evaluate = [source = std::move(source), math = std::move(math),
        models = data->models, materialIds = data->materialIds, identityBytes](const EvaluationTime& time, uint64_t frameLimit,
        uint64_t workspaceLimit, std::shared_ptr<const EvaluationSceneFrameData>& result,
        const std::vector<BoneScenePhysicsSeed>* physics) -> MmsResult {
        // Candidate frame metadata and shared identity storage stay covered
        // while the internal evaluator uses the remainder of the reservation.
        // Nested solver scratch remains subject to its documented limitations.
        uint64_t wrapperBytes = 0;
        const auto bound = (std::min)(frameLimit, workspaceLimit);
        ChargeSceneEvaluation(wrapperBytes, 1, sizeof(EvaluationSceneFrameData) + 512, bound);
        ChargeSceneEvaluation(wrapperBytes, 1, identityBytes, bound);
        ChargeSceneEvaluation(wrapperBytes, models->size(), sizeof(uint8_t), bound);
        auto candidate = std::make_shared<EvaluationSceneFrameData>();
        candidate->models = models;
        candidate->materialIds = materialIds;
        candidate->visibility.resize(models->size());
        ChargeSceneEvaluation(wrapperBytes, candidate->visibility.capacity() - models->size(), sizeof(uint8_t), bound);
        ChargeSceneEvaluation(wrapperBytes, models->size(), sizeof(uint32_t), bound);
        candidate->meshVertexCounts.resize(models->size());
        ChargeSceneEvaluation(wrapperBytes, candidate->meshVertexCounts.capacity() - models->size(),
                              sizeof(uint32_t), bound);
        ChargeSceneEvaluation(wrapperBytes, models->size(), sizeof(uint32_t), bound);
        candidate->meshAdditionalUvCounts.resize(models->size());
        ChargeSceneEvaluation(wrapperBytes, candidate->meshAdditionalUvCounts.capacity() - models->size(), sizeof(uint32_t), bound);
        std::shared_ptr<const MeshSceneFrame> frame = source->EvaluateAt(time, *math,
            frameLimit - wrapperBytes, workspaceLimit - wrapperBytes, physics);
        if (!frame || frame->ModelCount() != models->size() || frame->HasMaterials() != bool(materialIds) ||
            frame->Time().Frame() != time.Frame() || frame->Time().DiscreteFrame() != time.DiscreteFrame()) return MMS_E_FAILED;
        uint64_t frameBytes = wrapperBytes;
        ChargeSceneEvaluation(frameBytes, 1, frame->RetainedBytes(), frameLimit);
        for (uint32_t model = 0; model < frame->ModelCount(); ++model) {
            BoneSceneModelInfo info{}, captured{}; const auto* child = frame->Bones().ModelFrame(model);
            const auto* mesh = frame->ModelFrame(model);
            const auto* bind = source->MeshAt(model);
            if (!source->ModelAt(model, captured) || !frame->Bones().ModelAt(model, info) || info.slot != captured.slot ||
                !SameSceneIdentity(info.identity, (*models)[model].object) ||
                info.boneCount != (*models)[model].bones.size() || !child ||
                child->BoneCount() != info.boneCount || child->Frame() != time.Frame() ||
                !mesh || !bind || mesh->VertexCount() != bind->VertexCount() ||
                mesh->AdditionalUvCount() != bind->AdditionalUvCount()) return MMS_E_FAILED;
            if (materialIds && frame->MaterialCount(model) != (*materialIds)[model].size()) return MMS_E_FAILED;
            candidate->visibility[model] = child->Visibility();
            candidate->meshVertexCounts[model] = mesh->VertexCount();
            candidate->meshAdditionalUvCounts[model] = mesh->AdditionalUvCount();
        }
        candidate->retainedBytes = frameBytes;
        // This closure deliberately retains only the independent frame, never
        // the source, its accounting Payload, the math context or live host.
        candidate->readImpulse = [frame](uint32_t model, uint32_t index, MmsEvaluationImpulseV1* out, uint32_t* count) {
            return ReadFrozenImpulse(frame->Bones().ModelFrame(model), index, out, count);
        };
        candidate->physicsDisabled = [frame](uint32_t model, uint32_t bone, bool& disabled) {
            return ReadFrozenPhysicsDisabled(frame->Bones().ModelFrame(model), bone, disabled);
        };
        if (physics) candidate->readBakedBoneKey = [frame](uint32_t model, uint32_t bone, MmsBoneMotionKeyV1& out) {
            return ReadFrozenBakedBoneKey(frame->Bones().ModelFrame(model), bone, out);
        };
        candidate->sample = [frame](uint32_t model, uint32_t bone,
            MmsEvaluationScenePoseV1& out) -> MmsResult {
            const auto* child = frame->Bones().ModelFrame(model);
            BoneEvaluationPose pose;
            if (!child || !child->BoneAt(bone, pose)) return MMS_E_NOT_FOUND;
            MmsEvaluationScenePoseV1 value{}; value.h = Header<MmsEvaluationScenePoseV1>();
            std::copy(pose.rigid.begin(), pose.rigid.end(), value.rigid);
            std::copy(pose.scaled.begin(), pose.scaled.end(), value.scaled);
            std::copy(pose.attachment[0].begin(), pose.attachment[0].end(), value.attachmentBefore);
            std::copy(pose.attachment[1].begin(), pose.attachment[1].end(), value.attachmentAfter);
            std::copy(pose.jointPosition.begin(), pose.jointPosition.end(), value.jointPosition);
            // The store fills the public bone ID from the same frozen map.
            out = value; return MMS_OK;
        };
        candidate->meshVertex = [frame](uint32_t model, uint32_t index,
            MmsEvaluationMeshVertexV1& out) -> MmsResult {
            const auto* mesh = frame->ModelFrame(model); MeshEvaluationVertex vertex;
            if (!mesh || !mesh->VertexAt(index, vertex)) return MMS_E_NOT_FOUND;
            out = PublicMeshVertex(vertex); return MMS_OK;
        };
        if (materialIds) {
            candidate->material = [frame = std::move(frame)](uint32_t model, uint32_t index,
                MmsEvaluationMaterialV1& out) -> MmsResult {
                if (model >= frame->ModelCount() || index >= frame->MaterialCount(model)) return MMS_E_NOT_FOUND;
                MeshSceneMaterial material{};
                // The internal getter distinguishes valid bounds before
                // testing finiteness. Nonfinite material data is not missing.
                if (!frame->MaterialAt(model, index, material)) return MMS_E_FAILED;
                MmsEvaluationMaterialV1 value{}; value.h = Header<MmsEvaluationMaterialV1>();
                value.flags = material.physicsMode == 2 ? MMS_EVALUATION_MATERIAL_FORMAT_PMX : MMS_EVALUATION_MATERIAL_FORMAT_PMD;
                std::copy(material.nativeDiffuse.begin(), material.nativeDiffuse.end(), value.nativeDiffuse);
                std::copy(material.diffuseMirrorAndAlpha.begin(), material.diffuseMirrorAndAlpha.end(), value.diffuseMirrorAndAlpha);
                std::copy(material.specular.begin(), material.specular.end(), value.specular);
                std::copy(material.ambient.begin(), material.ambient.end(), value.ambient);
                value.specularPower = material.specularPower;
                std::copy(material.edgeColor.begin(), material.edgeColor.end(), value.edgeColor);
                value.edgeSize = material.edgeSize;
                std::copy(material.textureAdd.begin(), material.textureAdd.end(), value.textureAdd);
                std::copy(material.textureMultiply.begin(), material.textureMultiply.end(), value.textureMultiply);
                std::copy(material.sphereAdd.begin(), material.sphereAdd.end(), value.sphereAdd);
                std::copy(material.sphereMultiply.begin(), material.sphereMultiply.end(), value.sphereMultiply);
                std::copy(material.toonAdd.begin(), material.toonAdd.end(), value.toonAdd);
                std::copy(material.toonMultiply.begin(), material.toonMultiply.end(), value.toonMultiply);
                out = value; return MMS_OK;
            };
        }
        result = std::move(candidate); return MMS_OK;
    };
    data->evaluate = [evaluate](const EvaluationTime& time, uint64_t frameLimit, uint64_t workspaceLimit,
        std::shared_ptr<const EvaluationSceneFrameData>& result) {
        return evaluate(time, frameLimit, workspaceLimit, result, nullptr);
    };
    data->evaluatePhysics = std::move(evaluate);
    out = std::move(data); return MMS_OK;
}
#endif
}
std::shared_ptr<SceneStore> CreateSceneStore(MMDApp* app) {
    const auto live = std::make_shared<SceneLiveIndex>(app,
        [](const void* token) { return identities.Get(token).object; },
        [](const void* token, uint32_t bone) { return identities.Element(token, MMS_CHANNEL_BONES, bone); },
        [](const void* token, uint32_t channel, uint32_t index) { return identities.Element(token, channel, index); });
    SceneLiveAccess access{
        [live](MmsSceneObjectListV1& out) { return live->Describe(out); },
        [live](uint64_t revision, uint32_t kind, uint32_t first, uint32_t count, MmsSceneLiveObjectV1* out) {
            return live->Read(revision, kind, first, count, out);
        },
        [live](MmsObjectRef object, MmsSceneAttachmentV1& out) { return live->Attachment(object, out); },
        [live](const MmsSceneNameQueryV1& query, MmsSceneNameInfoV1& out, std::string& text) {
            return live->Name(query, out, text);
        },
        [live](MmsObjectRef object, std::string& text) { return live->SourcePath(object, text); },
        [app](MmsObjectRef object, uint32_t kind, uint32_t slot, MmsSceneRevisionsV1& out) {
            return QueryBindRevisions(app, object, kind, slot, out);
        }};
#if !MMD_ORIGINAL_PROFILE
    access.timeline = [app](MmsTimelineViewV1& out, std::vector<MmsTimelineKeyV1>* keys) {
        return CaptureTimelineView(app, out, keys);
    };
    access.modelTracks = [app](MmsModelTracksV1& out, std::vector<MmsModelTrackV1>* tracks,
                                std::vector<MmsModelTimelineKeyV1>* keys) -> MmsResult {
        if (auto r = CaptureModelTracks(app, out, tracks, keys)) return r;
        out.object = identities.Get(app->ModelSlot(out.view.modelSlot)).object;
        return MMS_OK;
    };
    access.modelTrackLabels = [app](const MmsModelTrackLabelsV1& query, uint32_t& groups,
                                    std::vector<MmsModelTrackLabelV1>& labels, std::string& text) -> MmsResult {
        if (!app) return MMS_E_NOT_READY;
        if (app->SceneMutationInProgress() || app->sceneRecoveryPending || bake::UiLocked()) return MMS_E_BUSY;
        const auto slot = app->SelectedModelSlot();
        const auto model = !app->CameraMode() && slot < kModelSlotCount ? app->ModelSlot(slot) : nullptr;
        if (!model || !Same(query.object, identities.Get(model).object)) return MMS_E_STALE;
        return CaptureModelTrackLabels(app, *mdl::Mdl(model), query, groups, labels, text);
    };
    access.accessoryTracks = [app](MmsAccessoryTracksV1& out, MmsAccessoryTrackV1* tracks) -> MmsResult {
        if (!app) return MMS_E_NOT_READY;
        if (app->SceneMutationInProgress() || app->sceneRecoveryPending || bake::UiLocked()) return MMS_E_BUSY;
        timeline_rows::detail::AccessoryOrder list;
        list.Capture(*app);
        out.count = list.count;
        out.listScroll = list.Clamp(app->DisplayObjectListScrollPosition());
        out.selectedSlot = UINT32_MAX;
        for (unsigned i = 0; i < out.count; ++i) {
            const unsigned slot = list.slots[i];
            if (slot == app->state.selectedObjectSlot) out.selectedSlot = slot;
            if (!tracks) continue;
            const auto* item = app->AccessorySlot(slot);
            const auto* keys = app->AccessoryKeys(slot);
            const auto cursor = app->AccessoryTrackCursor(slot);
            const bool active = app->AccessoryTrackActive(slot) != 0;
            if (!keys || (active && cursor >= mdl::KeyPoolCapacity(keys))) return MMS_E_STALE;
            const auto flags = (item->rowSelected ? MMS_TIMELINE_ACCESSORY_SELECTED : 0u) |
                               (active ? MMS_TIMELINE_ACCESSORY_ACTIVE : 0u);
            tracks[i] = {identities.Get(item).object, slot, item->order, cursor, flags};
        }
        return MMS_OK;
    };
#endif
    return std::make_shared<SceneStore>([app](const auto& query, auto& out) { return Capture(app, query, out); },
        [](MmsId id) { return identities.Known(id); },
        [app](uint64_t generation, const MmsTextureV1& texture, const MmsRenderImageApiV1& images, MmsHandle* out) {
            if (!app || app->SceneMutationInProgress() || !app->WindowLayoutReady()) return MMS_E_NOT_READY;
            if (generation != app->SceneGeneration()) return MMS_E_STALE;
            return CopySceneTextureImage(app->Renderer(), texture, images, out);
        }, [app](MmsSceneEditorFlagsV1& flags) {
            if (!app || app->SceneMutationInProgress() || !app->WindowLayoutReady() || app->sceneRecoveryPending)
                return MMS_E_NOT_READY;
            const auto& s = app->state;
            const auto set = [&](uint64_t bit, bool enabled) {
                flags.known |= bit;
                if (enabled) flags.enabled |= bit;
            };
            set(MMS_SCENE_EDITOR_GROUND_SHADOW, s.groundShadowEnabled != 0);
            set(MMS_SCENE_EDITOR_CHARACTER_TRANSPARENCY, s.characterTransparentMode != 0);
            set(MMS_SCENE_EDITOR_CAMERA_LIGHT_TRACKING, s.followCameraEnabled != 0);
            set(MMS_SCENE_EDITOR_PLAY_FROM_CURRENT_FRAME, s.playbackStartsAtCurrentFrame != 0);
            set(MMS_SCENE_EDITOR_GROUND_SHADOW_TRANSPARENCY, s.projectedShadowBlendEnabled != 0);
            set(MMS_SCENE_EDITOR_SELF_SHADOW, s.selfShadowEnabled != 0);
            set(MMS_SCENE_EDITOR_BLACK_BACKGROUND, s.blackBackgroundEnabled != 0);
            set(MMS_SCENE_EDITOR_CHARACTER_HIDDEN, s.modelNonDisplayMode != 0);
            set(MMS_SCENE_EDITOR_WAV_ON_FRAME_MOVE, s.wavPlaysOnFrameMove != 0);
            set(MMS_SCENE_EDITOR_FLOOR_VISIBLE, s.floorVisible != 0);
            set(MMS_SCENE_EDITOR_WIREFRAME, s.wireframeRenderingEnabled != 0);
            return MMS_OK;
        }, std::move(access));
}
#if !MMD_ORIGINAL_PROFILE
MmsResult CapturePhysicsProject(MMDApp* app, uint32_t maxBodies, uint32_t maxJoints,
    physics_simulation::ProjectCapture& out) {
    if (!app || !app->WindowLayoutReady() || app->SceneMutationInProgress() || app->sceneRecoveryPending ||
        !app->Physics() || !app->Physics()->world) return MMS_E_NOT_READY;
    if (auto* history = BoundNativePoseHistory(app))
        if (const auto status = history->CheckNativeNavigation()) return status;

    physics_simulation::ProjectCapture data;
    std::vector<const btRigidBody*> native;
    const auto captured = physics_backend::CaptureRigidWorld(*app->Physics()->world, data.bodies, data.states,
        data.joints, native, maxBodies, maxJoints);
    if (captured != MMS_OK) return captured;
    data.bindings.resize(native.size());
    std::map<const btRigidBody*, size_t> indices;
    for (size_t i = 0; i < native.size(); ++i) {
        if (!indices.try_emplace(native[i], i).second) return MMS_E_FAILED;
        data.bindings[i] = {Header<MmsPhysicsSimulationBindingV1>(), {}, data.bodies[i].id, UINT32_MAX, -1};
    }
    for (int slot = 0; slot < kModelSlotCount; ++slot) {
        const auto* raw = app->ModelSlot(slot);
        if (!raw) continue;
        const auto& model = *mdl::Mdl(raw);
        if (model.rigidCount && !model.rigidTable) return MMS_E_STALE;
        MmsObjectRef object{};
        for (uint32_t index = 0; index < model.rigidCount; ++index) {
            const auto& rigid = model.rigidTable[index];
            if (!rigid.body) continue;
            const auto found = indices.find(static_cast<const btRigidBody*>(rigid.body));
            if (found == indices.end()) return MMS_E_STALE;
            auto& binding = data.bindings[found->second];
            if (binding.rigidIndex != UINT32_MAX) return MMS_E_FAILED;
            if (!object.generation) {
                const auto* identity = identities.Retained(raw);
                if (identity && (!identity->present || !identity->published)) return MMS_E_STALE;
                object = identities.Get(raw).object;
            }
            binding.model = object;
            binding.rigidIndex = index;
            binding.boneIndex = rigid.boneIndex >= 0 && static_cast<uint32_t>(rigid.boneIndex) < model.boneCount
                ? rigid.boneIndex : -1;
            if (rigid.mode == 0 && binding.boneIndex >= 0 &&
                data.bodies[found->second].motion == MMS_PHYSICS_MOTION_KINEMATIC) {
                if (!model.boneTable) return MMS_E_STALE;
                physics_simulation::KinematicAttachment follow{object,
                    static_cast<uint32_t>(binding.boneIndex), binding.bodyId};
                BuildRigidFollowBase(follow.rest.data(), rigid, model.boneTable[binding.boneIndex].position);
                data.kinematics.push_back(follow);
            }
            if ((rigid.mode == 1 || rigid.mode == 2) && binding.boneIndex >= 0 &&
                data.bodies[found->second].motion == MMS_PHYSICS_MOTION_DYNAMIC) {
                physics_simulation::DynamicAttachment feedback{object, static_cast<uint32_t>(binding.boneIndex),
                    index, static_cast<uint32_t>(found->second), rigid.mode};
                std::copy_n(rigid.invTransform, 16, feedback.inverseBind.begin());
                data.dynamics.push_back(feedback);
            }
        }
    }
    data.info = {Header<MmsPhysicsSimulationProjectV1>(), app->SceneGeneration(), app->SceneRevision(),
        static_cast<uint32_t>(data.bodies.size()), static_cast<uint32_t>(data.joints.size())};
    out = std::move(data);
    return MMS_OK;
}
#endif

std::shared_ptr<EvaluationStore> CreateEvaluationStore(MMDApp* app) {
#if MMD_ORIGINAL_PROFILE
    return {};
#else
    return std::make_shared<EvaluationStore>([app](const MmsEvaluationSourceQueryV1& query,
        uint32_t channels, uint64_t limit, std::shared_ptr<const EvaluationData>& out) -> MmsResult {
        if (!app || app->SceneMutationInProgress() || !app->WindowLayoutReady()) return MMS_E_NOT_READY;
        uint64_t hostRevision = 0;
        if (auto status = ReadEvaluationRevision(app, hostRevision)) return status;
        if (channels == kEvaluationCameraMotion || channels == kEvaluationEnvironmentMotion) {
            if (app->sceneRecoveryPending) return MMS_E_NOT_READY;
            auto data = std::make_shared<EvaluationData>();
            data->hostRevision = hostRevision;
            data->channels = channels;
            const auto result = channels == kEvaluationCameraMotion
                ? CaptureCameraMotion(*app, limit, *data, true, query.flags == kCaptureCameraSampling)
                : CaptureEnvironmentMotion(*app, limit, *data);
            if (result != MMS_OK) return result;
            out = std::move(data);
            return MMS_OK;
        }
        const bool accessory = channels == kEvaluationAccessoryMotion;
        if (accessory && app->sceneRecoveryPending) return MMS_E_NOT_READY;
        const bool currentModel = (channels == kEvaluationBoneMotion || channels == kEvaluationMorphMotion) &&
            Empty(query.object.id);
        const unsigned char* source = nullptr;
        uint32_t sourceSlot = 0;
        if (currentModel) {
            if (app->CameraMode() || app->SelectedModelSlot() >= kModelSlotCount) return MMS_E_NOT_FOUND;
            source = app->SelectedModel();
            if (!source) return MMS_E_NOT_FOUND;
        } else {
            for (uint32_t kind : {MMS_OBJECT_MODEL, MMS_OBJECT_ACCESSORY}) for (uint32_t slot = 0; slot < (kind == MMS_OBJECT_MODEL ? kModelSlotCount : 255u); ++slot) {
                const auto* token = Token(*app, kind, slot); if (!token) continue;
                const auto* entry = identities.Retained(token);
                if (!entry || !entry->present || !entry->published || !Same(entry->object.id, query.object.id)) continue;
                if (!Same(entry->object, query.object)) return MMS_E_STALE;
                if ((kind == MMS_OBJECT_ACCESSORY) != accessory) return MMS_E_UNSUPPORTED;
                source = static_cast<const unsigned char*>(token);
                sourceSlot = slot;
            }
        }
        if (!source) return identities.Known(query.object.id) ? MMS_E_STALE : MMS_E_NOT_FOUND;
        if (accessory) {
            auto data = std::make_shared<EvaluationData>();
            data->object = query.object;
            data->hostRevision = hostRevision;
            data->channels = channels;
            const auto status = CaptureAccessoryMotion(*app, sourceSlot, limit, *data);
            if (status != MMS_OK) return status;
            if (query.flags == kCaptureAccessoryMesh) {
                const auto* record = app->AccessorySlot(sourceSlot);
                if (!record) return MMS_E_STALE;
                if (auto mesh = CaptureAccessoryGeometry(*app, *record, limit, *data)) return mesh;
                data->accessoryMeshSlot = sourceSlot;
            }
            out = std::move(data);
            return MMS_OK;
        }
        const auto& model = *mdl::Mdl(source);
        const bool bones = (channels & MMS_EVALUATION_CAP_BONE_CHANNELS) != 0;
        const bool morphs = (channels & MMS_EVALUATION_CAP_MORPH_WEIGHTS) != 0;
        if (bones && model.boneCount && !model.boneTable) return MMS_E_NOT_READY;
        if (morphs && model.morphCount && !model.morphs) return MMS_E_NOT_READY;
        // The callback closure and shared ownership blocks receive conservative
        // allowances. The store separately charges its payload and ID index.
        uint64_t bytes = sizeof(EvaluationData) + 256;
        if (bytes > limit) return MMS_E_MEMORY;
        auto data = std::make_shared<EvaluationData>();
        data->object = currentModel ? identities.Get(source).object : query.object;
        data->hostRevision = hostRevision; data->channels = channels;
        if (channels == kEvaluationBoneMotion) {
            if (const auto result = CaptureBoneMotion(*app, source, limit, *data); result != MMS_OK) return result;
            out = std::move(data);
            return MMS_OK;
        }
        if (channels == kEvaluationMorphMotion) {
            if (const auto result = CaptureMorphMotion(*app, source, limit, *data); result != MMS_OK) return result;
            out = std::move(data);
            return MMS_OK;
        }
        if (bones) {
            if (model.boneCount > (limit - bytes) / sizeof(MmsEvaluationBoneV1)) return MMS_E_MEMORY;
            data->bones.resize(model.boneCount);
            if (data->bones.capacity() > (limit - bytes) / sizeof(MmsEvaluationBoneV1)) return MMS_E_MEMORY;
            bytes += data->bones.capacity() * sizeof(MmsEvaluationBoneV1);
        }
        if (morphs) {
            if (model.morphCount > (limit - bytes) / sizeof(MmsEvaluationMorphV1)) return MMS_E_MEMORY;
            data->morphs.resize(model.morphCount);
            if (data->morphs.capacity() > (limit - bytes) / sizeof(MmsEvaluationMorphV1)) return MMS_E_MEMORY;
            bytes += data->morphs.capacity() * sizeof(MmsEvaluationMorphV1);
        }
        if (bones) {
            std::shared_ptr<BoneMotionSnapshot> motion;
            data->boneSceneRevision = app->SceneRevision();
            try { motion = BoneMotionSnapshot::Capture(source, limit - bytes); }
            catch (const std::length_error&) { return MMS_E_MEMORY; }
            if (motion->RetainedBytes() > limit - bytes) return MMS_E_MEMORY;
            bytes += motion->RetainedBytes();
            for (unsigned i = 0; i < model.boneCount; ++i) {
                const auto& bone = model.boneTable[i]; auto& target = data->bones[i];
                target.h = Header<MmsEvaluationBoneV1>();
                target.id = identities.Element(source, MMS_CHANNEL_BONES, i);
                if (bone.slotIndex >= 0) target.flags |= MMS_EVALUATION_BONE_EXTERNAL_PARENT;
                if (unsigned(bone.type) > unsigned(mdl::BoneType::Effector) && bone.type != mdl::BoneType::FixedAxis)
                    target.flags |= MMS_EVALUATION_BONE_DERIVED;
                if (!target.flags) target.flags = MMS_EVALUATION_BONE_LOCAL;
            }
            data->boneCurves = [motion](uint32_t bone, bool& quaternion) {
                return motion->FindCurves(int(bone), quaternion);
            };
            data->sample = [motion = std::move(motion)](uint32_t bone, double frame, MmsBoneChannelsV1& out) {
                BoneMotionSample sample;
                switch (motion->SampleChannels(int(bone), frame, sample)) {
                case BoneMotionStatus::InvalidBone: return MMS_E_NOT_FOUND;
                case BoneMotionStatus::InvalidTime: return MMS_E_ARGUMENT;
                case BoneMotionStatus::ExternalParent:
                case BoneMotionStatus::UnsupportedBone: return MMS_E_UNSUPPORTED;
                case BoneMotionStatus::InvalidSample: return MMS_E_FAILED;
                case BoneMotionStatus::Ok: break;
                }
                MmsBoneChannelsV1 value{}; value.h = Header<MmsBoneChannelsV1>();
                std::copy(sample.position.begin(), sample.position.end(), value.position);
                std::copy(sample.rotation.begin(), sample.rotation.end(), value.rotation);
                std::copy(sample.scale.v.begin(), sample.scale.v.end(), value.scale);
                value.flags = sample.physicsDisabled ? MMS_EVALUATION_PHYSICS_DISABLED : 0;
                out = value; return MMS_OK;
            };
        }
        if (morphs) {
            std::shared_ptr<morph_curve::SamplingState> motion = morph_curve::SamplingState::Capture(source, limit - bytes);
            if (motion->RetainedBytes() > limit - bytes) return MMS_E_MEMORY;
            bytes += motion->RetainedBytes();
            for (unsigned i = 0; i < model.morphCount; ++i) {
                const auto& morph = model.morphs[i]; auto& target = data->morphs[i];
                target.h = Header<MmsEvaluationMorphV1>();
                target.id = identities.Element(source, MMS_CHANNEL_MORPHS, i);
                target.kind = model.physicsMode == 2 ? morph.type : MMS_MORPH_VERTEX;
                target.flags = uint32_t(morph.panel) << MMS_MORPH_PANEL_SHIFT;
                if (model.physicsMode != 2 && !i) target.flags |= MMS_MORPH_BASE;
            }
            data->sampleMorph = [motion = std::move(motion)](uint32_t morph, double frame, MmsMorphWeightV1& out) {
                float weight = 0;
                if (!motion->Sample(int(morph), frame, weight)) return MMS_E_FAILED;
                out = {Header<MmsMorphWeightV1>(), weight, 0}; return MMS_OK;
            };
        }
        if (channels & MMS_EVALUATION_CAP_DISPLAY) {
            std::shared_ptr<DisplayMotionSnapshot> motion = DisplayMotionSnapshot::Capture(source, limit - bytes);
            if (motion->RetainedBytes() > limit - bytes) return MMS_E_MEMORY;
            bytes += motion->RetainedBytes();
            const auto charge = [&](uint64_t count, uint64_t stride) {
                if (count > (limit - bytes) / stride) throw std::length_error("display evaluation source budget");
                bytes += count * stride;
            };
            charge(motion->IkCount(), sizeof(MmsEvaluationIkV1));
            charge(motion->SelectorCount(), sizeof(MmsEvaluationSelectorV1));
            data->ik.resize(motion->IkCount()); data->selectors.resize(motion->SelectorCount());
            charge(data->ik.capacity() - data->ik.size(), sizeof(MmsEvaluationIkV1));
            charge(data->selectors.capacity() - data->selectors.size(), sizeof(MmsEvaluationSelectorV1));
            for (uint32_t i = 0; i < motion->IkCount(); ++i) {
                int32_t bone = -1;
                if (!motion->IkBone(i, bone)) return MMS_E_FAILED;
                data->ik[i] = {Header<MmsEvaluationIkV1>(), identities.Element(source, MMS_CHANNEL_BONES, uint32_t(bone))};
            }
            for (uint32_t i = 0; i < motion->SelectorCount(); ++i) {
                int32_t bone = -1;
                if (!motion->SelectorBone(i, bone)) return MMS_E_FAILED;
                auto& target = data->selectors[i]; target.h = Header<MmsEvaluationSelectorV1>();
                if (bone == -1) target.flags = MMS_EVALUATION_SELECTOR_GLOBAL;
                else target.bone = identities.Element(source, MMS_CHANNEL_BONES, uint32_t(bone));
            }
            struct Target { MmsObjectRef object; MmsId bone; };
            using Targets = std::map<std::pair<int32_t, int32_t>, Target>;
            // Map tree nodes, its sentinel and the shared ownership/closures
            // are conservatively charged into the same source, not a new lease.
            constexpr auto nodeBytes = sizeof(Targets::value_type) + 4 * sizeof(void*);
            charge(1, sizeof(Targets) + nodeBytes + 256);
            auto targets = std::make_shared<Targets>();
            for (uint32_t key = 0; key < motion->KeyCount(); ++key) {
                uint32_t frame = 0;
                if (!motion->KeyFrame(key, frame)) return MMS_E_FAILED;
                for (uint32_t i = 0; i < motion->SelectorCount(); ++i) {
                    DisplaySelectorSample parent;
                    if (motion->SampleSelector(int(i), frame, parent) != DisplayMotionStatus::Ok) return MMS_E_FAILED;
                    // Disabled references (-1) and native ground (-2) are
                    // parent states, not target references. Both still retain
                    // the original window; only other negative slots are stale.
                    if (parent.modelIndex == -1 || parent.modelIndex == -2) continue;
                    const auto pair = std::make_pair(parent.modelIndex, parent.boneIndex);
                    if (targets->find(pair) != targets->end()) continue;
                    if (parent.modelIndex < 0 || parent.modelIndex >= kModelSlotCount || parent.boneIndex < 0) return MMS_E_STALE;
                    const auto* targetModel = app->ModelSlot(parent.modelIndex);
                    if (!targetModel) return MMS_E_STALE;
                    const auto* identity = identities.Retained(targetModel);
                    if (!identity || !identity->present || !identity->published) return MMS_E_STALE;
                    const auto& targetRecord = *mdl::Mdl(targetModel);
                    if (!targetRecord.boneTable || uint32_t(parent.boneIndex) >= targetRecord.boneCount) return MMS_E_STALE;
                    charge(1, nodeBytes);
                    const Target target{identity->object, identities.Element(targetModel, MMS_CHANNEL_BONES, uint32_t(parent.boneIndex))};
                    targets->emplace(pair, target);
                }
            }
            data->sampleVisibility = [motion](double frame, MmsDisplayStateV1& out) {
                uint8_t visible = 0;
                if (motion->SampleVisibility(frame, visible) != DisplayMotionStatus::Ok) return MMS_E_FAILED;
                out = {Header<MmsDisplayStateV1>(), visible, 0}; return MMS_OK;
            };
            data->sampleIk = [motion](uint32_t index, double frame, MmsIkStateV1& out) {
                uint8_t enabled = 0;
                if (motion->SampleIk(int(index), frame, enabled) != DisplayMotionStatus::Ok) return MMS_E_FAILED;
                out = {Header<MmsIkStateV1>(), enabled, 0}; return MMS_OK;
            };
            data->sampleParentState = [motion, targets = std::shared_ptr<const Targets>(std::move(targets))]
                (uint32_t index, double frame, MmsParentStateV1& out) {
                DisplaySelectorSample parent;
                if (motion->SampleSelector(int(index), frame, parent) != DisplayMotionStatus::Ok) return MMS_E_FAILED;
                MmsParentStateV1 value{}; value.h = Header<MmsParentStateV1>();
                value.windowStart = parent.windowStart; value.windowEnd = parent.windowEnd;
                // Kind comes from the captured slot; target identities only
                // exist for MODEL and always come from the frozen capture.
                switch (parent.modelIndex) {
                case -1: value.kind = MMS_EVALUATION_PARENT_INHERIT; break;
                case -2: value.kind = MMS_EVALUATION_PARENT_GROUND; break;
                default: {
                    // Capture checked every reachable key, so an unvalidated
                    // negative slot is malformed rather than another state.
                    if (parent.modelIndex < 0) return MMS_E_STALE;
                    const auto found = targets->find({parent.modelIndex, parent.boneIndex});
                    if (found == targets->end()) return MMS_E_FAILED;
                    value.target = found->second.object; value.bone = found->second.bone;
                    value.kind = MMS_EVALUATION_PARENT_MODEL;
                    break;
                }
                }
                out = value; return MMS_OK;
            };
        }
        data->retainedBytes = bytes;
        out = std::move(data); return MMS_OK;
    }, MMS_EVALUATION_CAP_BONE_CHANNELS | MMS_EVALUATION_CAP_MORPH_WEIGHTS | MMS_EVALUATION_CAP_DISPLAY |
        kEvaluationBoneMotion | kEvaluationMorphMotion | kEvaluationCameraMotion | kEvaluationEnvironmentMotion |
        kEvaluationAccessoryMotion,
    [app](const MmsEvaluationSceneQueryV1&, uint64_t limit,
        std::shared_ptr<const EvaluationSceneSourceData>& out) {
        return CaptureEvaluationScene(app, limit, out);
    }, [app](const MmsEvaluationSceneQueryV1&, uint64_t limit,
        std::shared_ptr<const EvaluationSceneSourceData>& out) {
        return CaptureEvaluationMeshScene(app, limit, out);
    }, [app](const MmsEvaluationSceneQueryV1&, uint64_t limit,
        std::shared_ptr<const EvaluationSceneSourceData>& out) {
        return CaptureEvaluationMeshScene(app, limit, out, true);
    }, [app](const MmsEvaluationSceneQueryV1&, uint64_t limit,
        std::shared_ptr<const EvaluationSceneSourceData>& out) {
        return CaptureEvaluationMeshScene(app, limit, out, true, true);
    }, [app](MmsObjectRef object, const BoneMotionData& captured, const MmsBoneMotionReplaceV1& edit,
        bool signedRange, std::shared_ptr<HistoryChange>* staged) {
        return app ? ReplaceCapturedBoneMotion(*app, object, captured, edit, signedRange, staged) : MMS_E_NOT_READY;
    }, [app](MmsObjectRef object, const MorphMotionData& captured, const MmsMorphMotionReplaceV1& edit,
        std::shared_ptr<HistoryChange>* staged) {
        return app ? ReplaceCapturedMorphMotion(*app, object, captured, edit, staged) : MMS_E_NOT_READY;
    }, [app](const CameraMotionData& captured, const MmsCameraMotionReplaceV1& edit) {
        return app ? ReplaceCapturedCameraMotion(*app, captured, edit) : MMS_E_NOT_READY;
    }, [app](const CameraMotionData& captured, const MmsCameraCurveReplaceV1& edit) {
        return app ? ReplaceCapturedNegativeCameraCurves(*app, captured, edit) : MMS_E_NOT_READY;
    }, [app](const CameraMotionData& captured, const MmsPositiveCameraCurvesV1& edit) {
        return app ? ReplaceCapturedPositiveCameraCurves(*app, captured, edit) : MMS_E_NOT_READY;
    }, [app](uint32_t kind, uint64_t limit, std::shared_ptr<const EvaluationSceneSourceData>& out) {
        if (kind == MMS_EVALUATION_SIGNED_SCENE_SKELETON) return CaptureEvaluationScene(app, limit, out, true);
        return CaptureEvaluationMeshScene(app, limit, out, kind >= MMS_EVALUATION_SIGNED_SCENE_MATERIALS,
            kind == MMS_EVALUATION_SIGNED_SCENE_REFERENCES, true);
    }, [app](const EnvironmentMotionData& captured, const MmsEnvironmentMotionReplaceV1& edit) {
        return app ? ReplaceCapturedEnvironmentMotion(*app, captured, edit) : MMS_E_NOT_READY;
    }, [app](const EnvironmentMotionData& captured, const MmsEnvironmentCurveReplaceV1& edit) {
        return app ? ReplaceCapturedNegativeEnvironmentCurves(*app, captured, edit) : MMS_E_NOT_READY;
    }, [app](const EnvironmentMotionData& captured, const MmsPositiveEnvironmentCurvesV1& edit) {
        return app ? ReplaceCapturedPositiveEnvironmentCurves(*app, captured, edit) : MMS_E_NOT_READY;
    }, [app](const EnvironmentMotionData& captured, const MmsEnvironmentTailEditV1& edit) {
        return app ? ReplaceCapturedEnvironmentTail(*app, captured, edit) : MMS_E_NOT_READY;
    }, [app](const AccessoryMotionData& captured, const MmsAccessoryMotionReplaceV1& edit) {
        return app ? ReplaceCapturedAccessoryMotion(*app, captured, edit) : MMS_E_NOT_READY;
    }, [app](const AccessoryMotionData& captured, const MmsAccessoryCurveReplaceV1& edit) {
        return app ? ReplaceCapturedNegativeAccessoryCurves(*app, captured, edit) : MMS_E_NOT_READY;
    }, [app](const AccessoryMotionData& captured, const MmsPositiveAccessoryCurvesV1& edit) {
        return app ? ReplaceCapturedPositiveAccessoryCurves(*app, captured, edit) : MMS_E_NOT_READY;
    }, [app](const AccessoryMotionData& captured, const MmsAccessoryTailEditV1& edit) {
        return app ? ReplaceCapturedAccessoryTail(*app, captured, edit) : MMS_E_NOT_READY;
    }, [app](const std::vector<BoneMotionBatchInput>& models, std::shared_ptr<HistoryChange>* staged) {
        return app ? ReplaceCapturedBoneMotionBatch(*app, models, staged) : MMS_E_NOT_READY;
    }, &CreateAlembicWriter, &CreateProjectMeshCacheWriter, &mesh_bake_cache::Revision,
       [app](const std::filesystem::path& archive, const ProjectMeshCachePublication& request) {
           return app ? InstallProjectMeshCache(*app, archive, request) : MMS_E_NOT_READY;
       }, true, &CreateAccessoryProjectCacheWriter,
       [app](const MmsPlaybackProjectMeshCacheRequestV1& request, const ProjectMeshCachePublication& publication,
             const std::vector<uint32_t>& models, MeshExportWriter& writer) {
           return app ? SampleProjectPlaybackCache(*app, request, publication, models, writer) : MMS_E_NOT_READY;
       }, [app](const std::vector<BoneMotionBatchInput>& bones, const std::vector<MorphMotionBatchInput>& morphs,
                std::shared_ptr<HistoryChange>& staged) {
           return app ? StageCapturedMotionBatch(*app, bones, morphs, staged) : MMS_E_NOT_READY;
       }, [app](const EvaluationData& source, uint32_t bone, const MmsBoneCurveHandleV1& request,
                MmsBoneCurvePreviewV1& preview, std::shared_ptr<HistoryChange>* staged) {
           return app ? EditCapturedBoneCurve(*app, source, bone, request, preview, staged) : MMS_E_NOT_READY;
       });
#endif
}
void RefreshSceneBindCounts(const MMDApp& app) noexcept {
    if (bindBaseline.app == &app) bindBaseline.counts = BindCounts(app);
}
uint64_t ReadSkinBindingRevision(const void* token, MmsObjectRef expected, uint64_t& value) noexcept {
    const auto* entry = identities.Retained(token);
    // Geometry preparation runs before a range gets its first identity.
    // Only an existing entry can carry an invalidation at that point.
    if (!entry || !entry->published || !entry->present ||
        (expected.generation && !Same(entry->object, expected))) return 0;
    value = entry->skinBindingRevision;
    return entry->object.generation;
}
void InvalidateSceneBind(const void* token, uint64_t channels) noexcept {
    if (channels & (MMS_CHANNEL_MESH | MMS_CHANNEL_BINDING)) {
        if (const auto* entry = identities.Retained(token)) ++entry->skinBindingRevision;
    }
    const auto found = bindBaseline.objects.find(token);
    if (found == bindBaseline.objects.end()) return;
    auto& s = found->second.stamps;
    // Preserve snapshot revision semantics: multiple writes before the next
    // successful observation coalesce, and a failed capture cannot clear them.
    s.dirtyChannels |= channels & s.observedChannels;
}
void ForgetSceneObject(const void* token) {
    const auto* entry = identities.Retained(token);
    const bool visible = (entry && entry->present) || bindBaseline.objects.count(token) != 0;
    bindBaseline.Forget(token);
    identities.Forget(token);
    if (visible && !build_profile::original) ++revision;
}
MmsObjectRef SceneObjectIdentity(const void* token) { return identities.Get(token).object; }
#if !MMD_ORIGINAL_PROFILE
#include "local_pose_host.inc"
void RememberBoneFocus(const void* model, int index) noexcept {
    if (index < 0) return;
    // Selection changes can precede the first published scene lease.
    try { identities.Get(model).focusedBone = index; }
    catch (...) {} // An unavailable identity must never redirect focus.
}
int LastBoneFocus(const void* model) noexcept {
    const auto* entry = identities.Retained(model);
    return entry && entry->present && entry->published ? entry->focusedBone : -1;
}
MmsResult MeasureSceneObjectIdentityPreparation(const void* token,std::uint64_t& bytes) noexcept {
    return identities.MeasureGetPreparation(token,bytes);
}
#endif
bool FindSceneObjectIdentity(const void* token, MmsObjectRef& out) noexcept {
    const auto* entry = identities.Retained(token);
    if (!entry || !entry->present || !entry->published) return false;
    out = entry->object;
    return true;
}
bool FindSceneElementIdentity(const void* token, uint32_t channel, uint32_t index, MmsId& out) noexcept {
    if (!channel || (channel & (channel - 1))) return false;
    const auto* entry = identities.Retained(token);
    if (!entry || !entry->present || !entry->published) return false;
    const auto it = entry->elements.find((uint64_t(channel) << 32) | index);
    if (it == entry->elements.end() || Empty(it->second)) return false;
    out = it->second;
    return true;
}
bool FindSceneElementIndex(const void* token, uint32_t channel, MmsId element, uint32_t& sourceIndex) noexcept {
    if (!channel || (channel & (channel - 1)) || Empty(element)) return false;
    const auto* entry = identities.Retained(token);
    if (!entry || !entry->present || !entry->published) return false;
    bool found = false;
    uint32_t candidate = 0;
    for (auto it = entry->elements.lower_bound(uint64_t(channel) << 32);
         it != entry->elements.end() && (it->first >> 32) == channel; ++it) {
        if (!Same(it->second, element)) continue;
        if (found) return false;
        candidate = uint32_t(it->first); found = true;
    }
    if (!found) return false;
    sourceIndex = candidate;
    return true;
}
MmsObjectRef CreateAbsentSceneObject(const void* token) { return identities.CreateAbsent(token).object; }
bool SceneObjectPresent(const void* token, MmsId id) noexcept {
    const auto* entry = identities.Retained(token);
    return entry && entry->present && Same(entry->object.id, id);
}
std::unique_ptr<PreparedHistoryChange> PrepareObjectPresence(const void* token, MmsId id, bool present) {
    const auto* entry = identities.Retained(token);
    if (!entry || !Same(entry->object.id, id)) throw std::invalid_argument("retained scene identity");
    struct Candidate final : PreparedHistoryChange {
        SceneIdentity::Presence presence;
        explicit Candidate(SceneIdentity::Presence value) : presence(std::move(value)) {}
        bool IsCurrent() const noexcept override { return presence.IsCurrent(); }
        void Publish() noexcept override { presence.Publish(); }
    };
    return std::make_unique<Candidate>(identities.PreparePresence(token, present));
}
void ResetSceneIdentity() { bindBaseline.Clear(); identities.Clear(); opaqueIdentity = false; ++revision; }
void SaveSceneIdentity(const MMDApp& app, pmm_extension::Document& document) {
    if (build_profile::original || opaqueIdentity) return;
    std::vector<uint8_t> bytes;
    Append(bytes, uint32_t(1)); const size_t countOffset = bytes.size(); Append(bytes, uint32_t(0)); uint32_t count = 0;
    for (uint32_t kind : {MMS_OBJECT_MODEL, MMS_OBJECT_ACCESSORY}) for (uint32_t slot = 0; slot < (kind == MMS_OBJECT_MODEL ? kModelSlotCount : 255u); ++slot) {
        const auto* token = Token(app, kind, slot); if (!token) continue;
        EnsureBones(token, kind); const auto& entry = identities.Get(token);
        Append(bytes, kind); Append(bytes, slot); Append(bytes, entry.object.id.lo); Append(bytes, entry.object.id.hi);
        Append(bytes, uint32_t(entry.elements.size()));
        for (const auto& element : entry.elements) { Append(bytes, element.first); Append(bytes, element.second.lo); Append(bytes, element.second.hi); }
        ++count;
    }
    std::memcpy(bytes.data() + countOffset, &count, sizeof(count)); pmm_extension::Set(document, identityKey, std::move(bytes));
}
void LoadSceneIdentity(MMDApp& app, const pmm_extension::Document& document,
                       const std::vector<int>& adaptedModelSlots) {
    if (build_profile::original) return;
    const auto* record = pmm_extension::Find(document, identityKey); if (!record) return;
    auto result = Boundary([&]() -> MmsResult {
        Reader reader{record->value}; if (reader.Get<uint32_t>() != 1) return MMS_E_VERSION;
        const auto count = reader.Get<uint32_t>(); if (count > 510) return MMS_E_ARGUMENT;
        std::vector<SceneIdentity::Restore> restored; std::set<uint64_t> slots; std::set<MmsId, IdLess> ids;
        for (uint32_t i = 0; i < count; ++i) {
            const auto kind = reader.Get<uint32_t>(), slot = reader.Get<uint32_t>();
            const auto* token = Token(app, kind, slot);
            if (!slots.insert(uint64_t(kind) << 32 | slot).second) return MMS_E_ARGUMENT;
            SceneIdentity::Entry entry;
            entry.object.id = {reader.Get<uint64_t>(), reader.Get<uint64_t>()};
            if (Empty(entry.object.id) || !ids.insert(entry.object.id).second) return MMS_E_ARGUMENT;
            const auto elements = reader.Get<uint32_t>();
            // Bound by the already decoded record, not a fixed vertex limit.
            // Dense imported meshes must not save identities we cannot reopen.
            if (elements > (record->value.size() - reader.offset) / 24) return MMS_E_ARGUMENT;
            for (uint32_t n = 0; n < elements; ++n) {
                auto key = reader.Get<uint64_t>(); MmsId id{reader.Get<uint64_t>(), reader.Get<uint64_t>()};
                if (Empty(id) || !ids.insert(id).second || !entry.elements.emplace(key, id).second) return MMS_E_ARGUMENT;
            }
            const bool adapted = kind == MMS_OBJECT_MODEL &&
                std::find(adaptedModelSlots.begin(), adaptedModelSlots.end(), static_cast<int>(slot)) != adaptedModelSlots.end();
            if (token) restored.push_back({token, std::move(entry), !adapted});
        }
        if (reader.offset != record->value.size()) return MMS_E_ARGUMENT;
        identities.Replace(restored); bindBaseline.Clear(); ++revision; return MMS_OK;
    });
    // A transient allocation failure cannot leave a valid old positional
    // record beside the adapted standard model. Saving that opaque record
    // would make it applicable again on the next (now matching) reopen.
    if (result == MMS_E_MEMORY && !adaptedModelSlots.empty()) throw std::bad_alloc();
    if (result) { opaqueIdentity = true; runtime_log::Write("PLUGIN_ABI identity record retained without applying: %d", result); }
}
}
