#include "evaluation_store.hpp"
#include <mms/bone_motion_curve.h>
#include "../animation/negative_key_sampling.hpp"
#if !MMD_ORIGINAL_PROFILE
#include "physics_simulation.hpp"
#endif
#include "accessory_world_matrix.hpp"
#include "mikumikustudio/frame_limits.hpp"
#include "mikumikustudio/evaluation_time.hpp"
#include "mikumikustudio/recording_output_path.hpp"
#include "../animation/native_camera_sampling.hpp"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace mikumikustudio::plugins {
namespace {
constexpr uint64_t kMaxSourceBytes = 64ull * 1024 * 1024;
constexpr uint64_t kMaxClientBytes = 128ull * 1024 * 1024;
constexpr uint64_t kMaxTotalBytes = 256ull * 1024 * 1024;
constexpr uint32_t kMaxHandlesPerClient = 128;
constexpr uint32_t kMaxTotalHandles = 1024;
constexpr uint32_t kMaxSources = 128;
constexpr uint64_t kMaxWorkspaceBytes = 128ull * 1024 * 1024;
constexpr uint64_t kMaxClientWorkspaceBytes = 256ull * 1024 * 1024;
constexpr uint64_t kMaxTotalWorkspaceBytes = 512ull * 1024 * 1024;
constexpr uint32_t kMaxMeshBatch = 4096;
constexpr uint32_t kMaxExportSamples = 100000;
constexpr uint64_t kMaxExportWorkspaceBytes = 64ull * 1024 * 1024;
constexpr size_t kMaxExportJobs = 64;
constexpr uint32_t kSampleChannels = MMS_EVALUATION_CAP_BONE_CHANNELS |
    MMS_EVALUATION_CAP_MORPH_WEIGHTS | MMS_EVALUATION_CAP_DISPLAY;
// Handles start above the 62-bit mark so small integers from other services
// cannot alias a source. Reaching the 63-bit bound is exhaustion, not memory
// pressure, because the sequence itself cannot allocate another handle.
constexpr uint64_t kHandleLimit = 0x7fffffffffffffffull;
// The shared display sampler dispatches on these internal kinds; they never
// appear in a public record.
constexpr uint32_t kDisplayVisibility = 0, kDisplayIk = 1, kDisplayParent = 2;
// The 1.3 parent sampler extends the same shared display path; it is a second
// kind so both public versions validate against one canonical record.
constexpr uint32_t kDisplayParentState = 3;

using Index = std::map<MmsId, uint32_t, IdLess>;
// The supported MSVC tree allocates a separate sentinel node and holds its link
// fields outside value_type. One extra node plus four pointer-sized slots is a
// conservative allowance for each actual entry.
constexpr uint64_t kIndexNodeBytes = sizeof(Index::value_type) + 4 * sizeof(void*);

// Cross-DLL calls may only receive MmsResult. Own and host exceptions stop here;
// length_error is a normal budget rejection in the host capture helper.
template<class F> MmsResult Gateway(F&& f) noexcept {
    try { return f(); }
    catch (const std::bad_alloc&) { return MMS_E_MEMORY; }
    catch (const std::length_error&) { return MMS_E_MEMORY; }
    catch (const std::invalid_argument&) { return MMS_E_ARGUMENT; }
    catch (...) { return MMS_E_FAILED; }
}

// Saturating arithmetic is not enough here: an unrepresentable retained size is
// a budget failure, not a large budget.
bool AddBytes(uint64_t& total, uint64_t count, uint64_t stride) noexcept {
    if (stride && count > (UINT64_MAX - total) / stride) return false;
    total += count * stride;
    return true;
}
bool ValidMeshInfo(const MmsEvaluationMeshInfoV1& info, const MmsObjectRef& object) noexcept {
    constexpr uint32_t flags = MMS_EVALUATION_MESH_TOPOLOGY | MMS_EVALUATION_MESH_CPU_VERTICES;
    return Same(info.object.id, object.id) && info.object.generation == object.generation &&
        info.flags == flags && !info.reserved && info.additionalUvCount <= 4 && info.indexCount % 3 == 0;
}

// Account the immutable identity map independently for every scene source and
// frame. It can outlive either payload, so sharing it never discounts a charge.
MmsResult SceneModelBytes(const EvaluationSceneModels& models, uint64_t& bytes) noexcept {
    if (models.size() > UINT32_MAX) return MMS_E_ARGUMENT;
    if (!AddBytes(bytes, 1, sizeof(EvaluationSceneModels)) ||
        !AddBytes(bytes, models.capacity(), sizeof(EvaluationSceneModelData))) return MMS_E_MEMORY;
    for (const auto& model : models) {
        if (model.bones.size() > UINT32_MAX) return MMS_E_ARGUMENT;
        if (!AddBytes(bytes, model.bones.capacity(), sizeof(MmsId))) return MMS_E_MEMORY;
    }
    return MMS_OK;
}
MmsResult SceneMaterialBytes(const EvaluationMaterialIds& materials, uint64_t& bytes) noexcept {
    if (materials.size()>UINT32_MAX || !AddBytes(bytes,1,sizeof(EvaluationMaterialIds)) ||
        !AddBytes(bytes,materials.capacity(),sizeof(std::vector<MmsId>))) return MMS_E_MEMORY;
    for (const auto& ids:materials)
        if (ids.size()>UINT32_MAX || !AddBytes(bytes,ids.capacity(),sizeof(MmsId))) return MMS_E_MEMORY;
    return MMS_OK;
}
MmsResult ValidateMaterialIds(const EvaluationSceneModels& models, const EvaluationMaterialIds& materials, uint64_t limit) {
    if (models.size()!=materials.size()) return MMS_E_FAILED;
    uint64_t count=models.size();
    for (size_t i=0;i<models.size();++i) {
        if (!AddBytes(count,models[i].bones.size(),1) || !AddBytes(count,materials[i].size(),1)) return MMS_E_MEMORY;
    }
    uint64_t bytes=sizeof(std::vector<MmsId>);
    if (!AddBytes(bytes,count,sizeof(MmsId)) || bytes>limit || count>SIZE_MAX) return MMS_E_MEMORY;
    std::vector<MmsId> ids;ids.reserve(static_cast<size_t>(count));
    bytes=sizeof(ids);if (!AddBytes(bytes,ids.capacity(),sizeof(MmsId)) || bytes>limit) return MMS_E_MEMORY;
    for (size_t i=0;i<models.size();++i) {
        ids.push_back(models[i].object.id);
        ids.insert(ids.end(),models[i].bones.begin(),models[i].bones.end());
        for (const auto& id:materials[i]) {if (Empty(id)) return MMS_E_FAILED;ids.push_back(id);}
    }
    std::sort(ids.begin(),ids.end(),IdLess{});
    for(size_t i=1;i<ids.size();++i) if(Same(ids[i-1],ids[i])) return MMS_E_FAILED;
    return MMS_OK;
}

MmsResult ValidateSceneModels(const EvaluationSceneModels& models, uint64_t scratchLimit) {
    // The existing identity registry assigns all object and element IDs in one
    // namespace. Validate that namespace with one bounded temporary array,
    // rather than allocating an unchecked tree for every model.
    uint64_t count = models.size();
    for (const auto& model : models)
        if (!AddBytes(count, model.bones.size(), 1)) return MMS_E_MEMORY;
    uint64_t bytes = sizeof(std::vector<MmsId>);
    if (!AddBytes(bytes, count, sizeof(MmsId)) || bytes > scratchLimit || count > SIZE_MAX) return MMS_E_MEMORY;
    std::vector<MmsId> identities;
    identities.reserve(static_cast<size_t>(count));
    bytes = sizeof(identities);
    if (!AddBytes(bytes, identities.capacity(), sizeof(MmsId)) || bytes > scratchLimit) return MMS_E_MEMORY;
    for (const auto& model : models) {
        if (Empty(model.object.id) || !model.object.generation) return MMS_E_ARGUMENT;
        identities.push_back(model.object.id);
        for (const auto& bone : model.bones) {
            if (Empty(bone)) return MMS_E_ARGUMENT;
            identities.push_back(bone);
        }
    }
    std::sort(identities.begin(), identities.end(), IdLess{});
    for (size_t index = 1; index < identities.size(); ++index)
        if (Same(identities[index - 1], identities[index])) return MMS_E_ARGUMENT;
    return MMS_OK;
}

// LOCAL excludes the external-parent and derived markers, and every non-local
// record must say why it cannot supply a local channel.
bool ValidBoneFlags(uint32_t flags) noexcept {
    constexpr uint32_t excluded = MMS_EVALUATION_BONE_EXTERNAL_PARENT | MMS_EVALUATION_BONE_DERIVED;
    constexpr uint32_t known = MMS_EVALUATION_BONE_LOCAL | excluded;
    if (flags & ~known) return false;
    if ((flags & MMS_EVALUATION_BONE_LOCAL) && (flags & excluded)) return false;
    return (flags & known) != 0;
}
// Compare nonnegative rational values without overflowing either cross product.
bool RatioGreater(uint64_t a, uint64_t b, uint64_t c, uint64_t d) noexcept {
    bool reverse = false;
    for (;;) {
        const auto aq = a / b, cq = c / d;
        if (aq != cq) return reverse ? aq < cq : aq > cq;
        const auto ar = a % b, cr = c % d;
        if (!ar || !cr) return reverse ? ar < cr : ar > cr;
        a = b; b = ar; c = d; d = cr; reverse = !reverse;
    }
}
// Morph records expose a registered weight kind plus BASE and panel flags.
bool ValidMorphFlags(uint32_t flags) noexcept {
    constexpr uint32_t known = MMS_MORPH_BASE | MMS_MORPH_PANEL_MASK;
    if (flags & ~known) return false;
    return ((flags & MMS_MORPH_PANEL_MASK) >> MMS_MORPH_PANEL_SHIFT) <= 4;
}
// Bone and morph samples share one frozen rational-second contract: exact
// comparison before conversion, normalization of equivalent fractions and no
// clamping. False means MMS_E_ARGUMENT.
bool FrameTime(MmsTime time, double& frame) noexcept {
    if (!time.denominator || time.numerator < 0) return false;
    if (RatioGreater(uint64_t(time.numerator), time.denominator, uint64_t(frame_limits::maximum), 30)) return false;
    time = Normalize(time);
    frame = static_cast<double>(time.numerator) * 30.0 / static_cast<double>(time.denominator);
    return std::isfinite(frame) && frame <= static_cast<double>(frame_limits::maximum);
}

bool ValidEnvironment(const MmsEnvironmentLightV1& light) noexcept {
    for (float value : light.direction) if (!std::isfinite(value)) return false;
    for (float value : light.color) if (!std::isfinite(value)) return false;
    return true;
}
bool ValidEnvironment(const MmsEnvironmentShadowV1& shadow) noexcept {
    return shadow.mode <= 2 && std::isfinite(shadow.distance);
}
bool ValidAccessoryPose(const MmsAccessoryMotionPoseV1& pose) noexcept {
    if (!Valid(&pose) || pose.reserved || pose.visible > 1 || pose.shadowEnabled > 1 ||
        !std::isfinite(pose.scale) || !std::isfinite(pose.opacity)) return false;
    for (float value : pose.position) if (!std::isfinite(value)) return false;
    for (float value : pose.rotation) if (!std::isfinite(value)) return false;
    if (pose.parentKind == MMS_ACCESSORY_MOTION_PARENT_BONE)
        return !Empty(pose.parentModel.id) && pose.parentModel.generation && !Empty(pose.parentBone);
    return pose.parentKind <= MMS_ACCESSORY_MOTION_PARENT_UNRESOLVED &&
        Empty(pose.parentModel.id) && !pose.parentModel.generation && Empty(pose.parentBone);
}
bool FindTransformBone(const EvaluationSceneModels& models, MmsObjectRef object, MmsId id,
    uint32_t& modelIndex, uint32_t& boneIndex) {
    const auto model = std::find_if(models.begin(), models.end(),
        [&](const auto& item) { return Same(item.object, object); });
    if (model == models.end()) return false;
    const auto bone = std::find_if(model->bones.begin(), model->bones.end(), [&](MmsId item) { return Same(item, id); });
    if (bone == model->bones.end()) return false;
    modelIndex = static_cast<uint32_t>(model - models.begin());
    boneIndex = static_cast<uint32_t>(bone - model->bones.begin());
    return true;
}
bool ValidEnvironment(const MmsEnvironmentGravityV1& gravity) noexcept {
    for (float value : gravity.direction) if (!std::isfinite(value)) return false;
    return gravity.noiseEnabled <= 1 && std::isfinite(gravity.acceleration);
}

using CameraBasis = std::array<std::array<double, 3>, 3>;
CameraBasis MultiplyCameraBasis(const CameraBasis& left, const CameraBasis& right) noexcept {
    CameraBasis result{};
    for (unsigned row = 0; row < 3; ++row)
        for (unsigned column = 0; column < 3; ++column)
            for (unsigned axis = 0; axis < 3; ++axis)
                result[row][column] += left[row][axis] * right[axis][column];
    return result;
}

MmsResult BuildCameraTransform(MmsCameraTransformV1& value, const MmsEvaluationScenePoseV1* parent) noexcept {
    const auto& camera = value.local;
    const auto sx = std::sin(camera.rotationRadians[0]), cx = std::cos(camera.rotationRadians[0]);
    const auto sy = std::sin(camera.rotationRadians[1]), cy = std::cos(camera.rotationRadians[1]);
    const auto sz = std::sin(camera.rotationRadians[2]), cz = std::cos(camera.rotationRadians[2]);
    const CameraBasis yaw{{{cy, 0, -sy}, {0, 1, 0}, {sy, 0, cy}}};
    const CameraBasis pitch{{{1, 0, 0}, {0, cx, sx}, {0, -sx, cx}}};
    const CameraBasis roll{{{cz, sz, 0}, {-sz, cz, 0}, {0, 0, 1}}};
    auto basis = MultiplyCameraBasis(MultiplyCameraBasis(yaw, pitch), roll);
    std::array<double, 3> pivot{camera.position[0], camera.position[1], camera.position[2]};
    std::array<double, 3> eye{0, 0, camera.distance};
    if (parent) {
        CameraBasis attachment{};
        for (unsigned row = 0; row < 3; ++row) {
            pivot[row] = parent->jointPosition[row];
            eye[row] = camera.position[row];
            for (unsigned column = 0; column < 3; ++column)
                attachment[row][column] = parent->scaled[column * 4 + row];
        }
        basis = MultiplyCameraBasis(attachment, basis);
    }

    // The renderer transposes the attachment basis. Its display scale can
    // make the resulting view nonorthogonal, so invert the actual basis.
    CameraBasis inverse{};
    for (unsigned row = 0; row < 3; ++row)
        for (unsigned column = 0; column < 3; ++column) {
            const unsigned a = (column + 1) % 3, b = (column + 2) % 3;
            const unsigned c = (row + 1) % 3, d = (row + 2) % 3;
            inverse[row][column] = basis[a][c] * basis[b][d] - basis[a][d] * basis[b][c];
        }
    double determinant = 0;
    for (unsigned axis = 0; axis < 3; ++axis) determinant += basis[0][axis] * inverse[axis][0];
    if (!std::isfinite(determinant)) return MMS_E_FAILED;
    double scale = 1;
    for (const auto& row : basis)
        scale *= (std::max)({std::abs(row[0]), std::abs(row[1]), std::abs(row[2])});
    if (std::abs(determinant) <= 8 * std::numeric_limits<double>::epsilon() * scale)
        return MMS_E_UNSUPPORTED;
    for (unsigned row = 0; row < 3; ++row)
        for (unsigned column = 0; column < 3; ++column) {
            inverse[row][column] /= determinant;
            value.worldToView[row * 4 + column] = basis[row][column];
            value.viewToWorld[row * 4 + column] = inverse[row][column];
        }
    for (unsigned column = 0; column < 3; ++column) {
        value.worldToView[12 + column] = -eye[column];
        value.viewToWorld[12 + column] = pivot[column];
        for (unsigned axis = 0; axis < 3; ++axis) {
            value.worldToView[12 + column] -= pivot[axis] * basis[axis][column];
            value.viewToWorld[12 + column] += eye[axis] * inverse[axis][column];
        }
    }
    value.worldToView[15] = value.viewToWorld[15] = 1;
    for (double component : value.worldToView) if (!std::isfinite(component)) return MMS_E_FAILED;
    for (double component : value.viewToWorld) if (!std::isfinite(component)) return MMS_E_FAILED;
    value.h = Header<MmsCameraTransformV1>();
    return MMS_OK;
}
// Display records are keyed on discrete integer frames, so a rational time
// selects the key at its floor. Converting through double first can round a
// value strictly below the next key up to it, so the floor stays in integer
// arithmetic. The bound is the one FrameTime applies; it runs before the
// division because it also proves whole*30 cannot leave the frame range.
bool DisplayFrame(MmsTime time, double& frame) noexcept {
    EvaluationTime resolved;
    if (!EvaluationTime::FromSeconds(time.numerator, time.denominator, resolved)) return false;
    frame = static_cast<double>(resolved.DiscreteFrame());
    return true;
}
struct SignedCameraTime {
    int32_t floor;
    uint64_t remainder, denominator;
};
bool ResolveCameraTime(MmsTime time, SignedCameraTime& out) noexcept {
    if (!time.denominator) return false;
    const bool negative = time.numerator < 0;
    // Unsigned subtraction also handles INT64_MIN.
    const auto absolute = negative ? uint64_t(0) - uint64_t(time.numerator) : uint64_t(time.numerator);
    const auto divisor = time.denominator;
    const auto whole = absolute / divisor, part = absolute % divisor;
    constexpr uint64_t maximum = frame_limits::maximum;
    if (whole > maximum / 30) return false;
    auto frames = whole * 30;
    uint64_t remainder = 0;
    for (unsigned i = 0; i < 30; ++i) {
        if (part >= divisor - remainder) {
            remainder -= divisor - part;
            ++frames;
        } else remainder += part;
    }
    if (frames > maximum || (frames == maximum && remainder)) return false;
    const auto floor = negative ? -int32_t(frames) - int32_t(remainder != 0) : int32_t(frames);
    if (negative && remainder) remainder = divisor - remainder;
    const auto reduction = std::gcd(remainder, divisor);
    out = {floor, remainder / reduction, divisor / reduction};
    return true;
}
MmsResult SampleCameraKeys(const CameraMotionData& records, SignedCameraTime time, MmsCameraMotionSampleV1& out) {
    if (records.playbackCurveOverride && !records.sampleAuthors) return MMS_E_UNSUPPORTED;
    const auto& keys = records.keys;
    if (keys.empty()) return MMS_E_FAILED;
    const auto upper = std::upper_bound(keys.begin(), keys.end(), time.floor,
        [](int32_t frame, const auto& row) { return frame < row.frame; });
    const auto& left = upper == keys.begin() ? keys.front() : *std::prev(upper);
    const bool interval = upper != keys.begin() && upper != keys.end() && (time.floor != left.frame || time.remainder);
    const CameraSamplePoint point{left, interval ? *upper : left, time.floor, time.remainder, time.denominator};
    if (records.sampleAuthors) {
        MmsCameraMotionSampleV1 authored{};
        const auto status = records.sampleAuthors(point, authored);
        if (status != MMS_E_NOT_FOUND) {
            if (status == MMS_OK) {
                authored.h = Header<MmsCameraMotionSampleV1>();
                out = authored;
            }
            return status;
        }
    }
    return point.SampleRegistered(out);
}
} // namespace

double CameraSamplePoint::Frame() const noexcept {
    const double base = floor;
    return (std::min)(base + double(remainder) / double(denominator), std::nextafter(base + 1.0, base));
}

MmsResult CameraSamplePoint::SampleRegistered(MmsCameraMotionSampleV1& out) const noexcept {
    MmsCameraMotionSampleV1 result{};
    result.h = Header<MmsCameraMotionSampleV1>();
    result.orthographic = left.orthographic;
    result.parentKind = left.parentKind;
    result.parentModel = left.parentModel;
    result.parentBone = left.parentBone;
    const auto channelValue = [](double value) {
        constexpr double bound = (std::numeric_limits<float>::max)();
        return value >= -bound && value <= bound ? double(float(value)) :
            (std::numeric_limits<double>::quiet_NaN)();
    };
    // The host's evaluated local pose uses float channels; key reads retain
    // the original registration precision.
    for (unsigned axis = 0; axis < 3; ++axis) {
        result.position[axis] = channelValue(left.position[axis]);
        result.rotationRadians[axis] = channelValue(left.rotation[axis]);
    }
    result.distance = channelValue(left.distance);
    result.fovDegrees = channelValue(left.fovDegrees);
    if (left.frame != right.frame) {
        // Frame zero is an endpoint of the negative track, not an incoming
        // native control row. Adjacent original/native keys hold the left pose.
        const bool native = right.frame != 0 && (right.flags & MMS_MOTION_KEY_NATIVE_CONTROLS);
        const auto span = int64_t(right.frame) - left.frame;
        if (!native || span > 1) {
            const double t = (double(int64_t(floor) - left.frame) +
                double(remainder) / double(denominator)) / double(span);
            double fraction[6]{};
            for (unsigned lane = 0; lane < 6; ++lane) {
                fraction[lane] = t;
                if (!native) continue;
                std::array<double, 4> controls{};
                for (unsigned point = 0; point < 4; ++point) {
                    const auto v = right.interpolation[point][lane];
                    // Old positive PMM data can carry high bits. The native
                    // player interprets those control bytes as signed.
                    controls[point] = v > 127 ? int(v) - 256 : int(v);
                }
                fraction[lane] = native_camera_sampling::CurveTime(controls, float(t));
            }
            const auto lerp = [&](double a, double b, unsigned lane) {
                return channelValue(a + fraction[lane] * (b - a));
            };
            for (unsigned axis = 0; axis < 3; ++axis) {
                result.position[axis] = lerp(left.position[axis], right.position[axis], axis);
                result.rotationRadians[axis] = lerp(left.rotation[axis], right.rotation[axis], 3);
            }
            result.distance = lerp(left.distance, right.distance, 4);
            result.fovDegrees = lerp(left.fovDegrees, right.fovDegrees, 5);
        }
    }
    for (unsigned axis = 0; axis < 3; ++axis)
        if (!std::isfinite(result.position[axis]) || !std::isfinite(result.rotationRadians[axis])) return MMS_E_FAILED;
    if (!std::isfinite(result.distance) || !std::isfinite(result.fovDegrees)) return MMS_E_FAILED;
    out = result;
    return MMS_OK;
}

namespace {
// Produce one canonical parent state from whichever host sampler is present.
// The store's newer callback already reports kind and leaves identities empty
// outside MODEL. The legacy callback only knows active/inactive, and its
// flags/reserved and identity rules are validated before translation.
MmsResult CanonicalParent(const EvaluationData& data, uint32_t index, double frame,
    MmsParentStateV1& out) {
    if (!data.sampleParentState) {
        if (!data.sampleParent) return MMS_E_FAILED;
        MmsParentSelectionV1 legacy{};
        const MmsResult sampled = data.sampleParent(index, frame, legacy);
        if (sampled != MMS_OK) return sampled;
        if ((legacy.flags & ~MMS_EVALUATION_PARENT_ACTIVE) || legacy.reserved) return MMS_E_FAILED;
        const bool active = (legacy.flags & MMS_EVALUATION_PARENT_ACTIVE) != 0;
        if (active) {
            if (Empty(legacy.target.id) || !legacy.target.generation || Empty(legacy.bone)) return MMS_E_FAILED;
        } else if (!Empty(legacy.target.id) || legacy.target.generation || !Empty(legacy.bone)) {
            return MMS_E_FAILED;
        }
        MmsParentStateV1 value{};
        value.target = legacy.target;
        value.bone = legacy.bone;
        value.windowStart = legacy.windowStart;
        value.windowEnd = legacy.windowEnd;
        value.kind = active ? MMS_EVALUATION_PARENT_MODEL : MMS_EVALUATION_PARENT_INHERIT;
        out = value;
        return MMS_OK;
    }
    MmsParentStateV1 produced{};
    const MmsResult sampled = data.sampleParentState(index, frame, produced);
    if (sampled != MMS_OK) return sampled;
    out = produced;
    return MMS_OK;
}
// Canonical fields are checked once for both public versions. Windows keep
// their frozen boundaries and containment rule; only MODEL carries identities.
bool ValidParentState(const MmsParentStateV1& state, double frame) noexcept {
    const uint32_t maximum = static_cast<uint32_t>(frame_limits::maximum);
    // The window is frozen metadata: a zero end is unbounded, a bounded end
    // is exclusive, and both ends must contain the sampled frame.
    if (state.windowStart > maximum || state.windowEnd > maximum) return false;
    if (state.windowEnd && state.windowEnd <= state.windowStart) return false;
    if (frame < static_cast<double>(state.windowStart)) return false;
    if (state.windowEnd && !(frame < static_cast<double>(state.windowEnd))) return false;
    if (state.kind > MMS_EVALUATION_PARENT_GROUND || state.reserved) return false;
    if (state.kind == MMS_EVALUATION_PARENT_MODEL) {
        return !Empty(state.target.id) && state.target.generation && !Empty(state.bone);
    }
    // INHERIT and GROUND are states without target identities, not absent
    // targets disguised as MODEL records.
    return Empty(state.target.id) && !state.target.generation && Empty(state.bone);
}
}

// Store-owned half of a source. The host's EvaluationData is immutable and
// already includes its own snapshot and channel capacity in retainedBytes;
// this payload adds one ID index per captured channel and the shared table
// nodes that resolve those IDs.
struct EvaluationStore::Payload {
    enum class Kind { Channels, SceneSource, SceneFrame, AccessoryMeshFrame };
    Kind kind = Kind::Channels;
    std::shared_ptr<const EvaluationData> data;
    std::shared_ptr<const EvaluationSceneSourceData> sceneSource;
    std::shared_ptr<const EvaluationSceneFrameData> sceneFrame;
    std::shared_ptr<const AccessoryMeshFrameData> accessoryFrame;
    Index index, morphIndex;
    MmsObjectRef object{};
    uint64_t bytes = 0, captureId = 0, hostRevision = 0;
    uint32_t boneCount = 0, morphCount = 0, ikCount = 0, selectorCount = 0, flags = 0;
    uint64_t frameId = 0;
    uint64_t sceneGeneration = 0, sceneRevision = 0;
    MmsTime time{};
    bool signedScene = false;
};

#include "evaluation_samples.inc"

struct EvaluationStore::MeshJob {
    Client* owner = nullptr;
    MmsHandle id = 0;
    MmsAlembicExportV1 request{};
    recording_output_path::Selection destination;
    std::vector<uint32_t> models;
    std::vector<MmsHandle> leases;
    bool accessoryCache = false;
    std::shared_ptr<const ProjectMeshCachePublication> cacheData;
    std::shared_ptr<MeshExportWriter> cacheWriter;
    bool installingCache = false, installedCache = false;
#if !MMD_ORIGINAL_PROFILE
    std::unique_ptr<physics_simulation::Store::MeshSimulation> simulation;
#endif
    MmsMeshExportJobInfoV1 info{Header<MmsMeshExportJobInfoV1>(), MMS_MESH_EXPORT_QUEUED, 0, 0, 0, MMS_E_BUSY, 0};
};

EvaluationStore::EvaluationStore(Capture capture) : capture_(std::move(capture)) {}
EvaluationStore::EvaluationStore(CaptureChannels captureChannels, uint32_t supportedChannels, CaptureScene scene,
    CaptureScene meshScene, CaptureScene materialScene, CaptureScene referenceScene, ReplaceBoneMotion replaceMotion,
    ReplaceMorphMotion replaceMorphMotion, ReplaceCameraMotion replaceCameraMotion, ReplaceCameraCurves replaceCameraCurves,
    ReplacePositiveCameraCurves replacePositiveCameraCurves, CaptureSignedScene signedScene,
    ReplaceEnvironmentMotion replaceEnvironmentMotion, ReplaceEnvironmentCurves replaceEnvironmentCurves,
    ReplacePositiveEnvironmentCurves replacePositiveEnvironmentCurves, ReplaceEnvironmentTail replaceEnvironmentTail,
    ReplaceAccessoryMotion replaceAccessoryMotion, ReplaceAccessoryCurves replaceAccessoryCurves,
    ReplacePositiveAccessoryCurves replacePositiveAccessoryCurves, ReplaceAccessoryTail replaceAccessoryTail,
    ReplaceBoneMotionBatch replaceBoneMotionBatch, OpenAlembic openAlembic, OpenAlembic openProjectCache,
    CacheRevision cacheRevision, PublishProjectCache publishProjectCache, bool accessoryMesh,
    OpenAccessoryCache openAccessoryCache, SamplePlaybackCache samplePlaybackCache, StageMotionBatch stageMotionBatch,
    BoneCurveEditor boneCurveEditor)
    : captureChannels_(std::move(captureChannels)), captureScene_(std::move(scene)),
      captureMeshScene_(std::move(meshScene)), captureMaterialScene_(std::move(materialScene)),
      captureReferenceScene_(std::move(referenceScene)), captureSignedScene_(std::move(signedScene)),
      replaceMotion_(std::move(replaceMotion)),
      replaceMorphMotion_(std::move(replaceMorphMotion)), replaceCameraMotion_(std::move(replaceCameraMotion)),
      replaceCameraCurves_(std::move(replaceCameraCurves)), replacePositiveCameraCurves_(std::move(replacePositiveCameraCurves)),
      replaceEnvironmentMotion_(std::move(replaceEnvironmentMotion)),
      replaceEnvironmentCurves_(std::move(replaceEnvironmentCurves)),
      replacePositiveEnvironmentCurves_(std::move(replacePositiveEnvironmentCurves)),
      replaceEnvironmentTail_(std::move(replaceEnvironmentTail)),
      replaceAccessoryMotion_(std::move(replaceAccessoryMotion)),
      replaceAccessoryCurves_(std::move(replaceAccessoryCurves)),
      replacePositiveAccessoryCurves_(std::move(replacePositiveAccessoryCurves)),
      replaceAccessoryTail_(std::move(replaceAccessoryTail)),
      replaceBoneMotionBatch_(std::move(replaceBoneMotionBatch)), stageMotionBatch_(std::move(stageMotionBatch)),
      boneCurveEditor_(std::move(boneCurveEditor)),
      openAlembic_(openAlembic), openProjectCache_(openProjectCache), openAccessoryCache_(openAccessoryCache),
      samplePlaybackCache_(std::move(samplePlaybackCache)),
      cacheRevision_(cacheRevision),
      publishProjectCache_(std::move(publishProjectCache)),
      accessoryMesh_(accessoryMesh),
      supportedChannels_(supportedChannels) {
    constexpr uint32_t known = kSampleChannels | kEvaluationBoneMotion | kEvaluationMorphMotion |
        kEvaluationCameraMotion | kEvaluationEnvironmentMotion | kEvaluationAccessoryMotion;
    if (!supportedChannels_ || (supportedChannels_ & ~known)) throw std::invalid_argument("invalid supported channels");
}
EvaluationStore::~EvaluationStore() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        meshStopping_ = true;
        sampleStopping_ = true;
    }
    meshWake_.notify_all();
    sampleWake_.notify_all();
    if (sampleWorker_.joinable()) sampleWorker_.join();
    if (meshWorker_.joinable()) meshWorker_.join();
}

MmsResult MMS_CALL EvaluationStore::UnifiedCapabilities(void* context, MmsEvaluationCapsV1* out) {
    return Gateway([&] {
        auto* client = static_cast<Client*>(context);
        if (!client || !client->owner) return MMS_E_ARGUMENT;
        const auto& store = *client->owner;
        uint32_t extra = 0;
        if (store.SupportsAccessoryMotion()) extra |= MMS_EVALUATION_CAP_ACCESSORY_MOTION | MMS_EVALUATION_CAP_ACCESSORY_TRANSFORM;
        if (store.SupportsAccessoryMotionWrite()) extra |= MMS_EVALUATION_CAP_ACCESSORY_MOTION_WRITE;
        if (store.SupportsAccessoryCurveWrite()) extra |= MMS_EVALUATION_CAP_ACCESSORY_CURVE_WRITE;
        if (store.SupportsPositiveAccessoryCurveWrite()) extra |= MMS_EVALUATION_CAP_ACCESSORY_POSITIVE_CURVE_WRITE;
        if (store.SupportsAccessoryTailCurveWrite()) extra |= MMS_EVALUATION_CAP_ACCESSORY_TAIL_CURVE_WRITE | MMS_EVALUATION_CAP_IMPULSE_INPUTS;
        if (store.SupportsBoneMotionBatch()) extra |= MMS_EVALUATION_CAP_BONE_MOTION_BATCH | MMS_EVALUATION_CAP_SIGNED_BONE_MOTION_BATCH;
        if (store.SupportsAccessoryMesh()) extra |= MMS_EVALUATION_CAP_ACCESSORY_MESH;
        return client->owner->Capabilities(*client, out, extra);
    });
}

template<class Row> MmsResult EvaluationStore::ReadAccessoryMesh(Client& client, MmsHandle frame, uint32_t first,
    uint32_t count, Row* out, std::vector<Row> AccessoryMeshFrameData::*member) {
    if (count > kMaxMeshBatch || (count && !out)) return MMS_E_ARGUMENT;
    std::lock_guard<std::mutex> lock(mutex_);
    if (client.retired) return MMS_E_NOT_READY;
    const auto found = sources_.find(frame);
    if (found == sources_.end() || found->second.owner != &client) return MMS_E_NOT_FOUND;
    const auto& payload = *found->second.data;
    if (payload.kind != Payload::Kind::AccessoryMeshFrame) return MMS_E_UNSUPPORTED;
    const auto& rows = payload.accessoryFrame.get()->*member;
    if (first > rows.size() || count > rows.size() - first) return MMS_E_ARGUMENT;
    if (count) std::copy_n(rows.data() + first, count, out);
    return MMS_OK;
}

MmsEvaluationApiV1 EvaluationStore::Api(Client& client) {
    MmsEvaluationApiV1 api{};
    api.h = Header<MmsEvaluationApiV1>();
    api.context = &client;
    api.getCapabilities = UnifiedCapabilities;
    api.createSource = [](void* context, const MmsEvaluationSourceQueryV1* query, MmsHandle* out) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner ? c->owner->Create(*c, query, out) : MMS_E_ARGUMENT;
        });
    };
    api.describeSource = [](void* context, MmsHandle source, MmsEvaluationSourceInfoV1* out) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner ? c->owner->Describe(*c, source, out) : MMS_E_ARGUMENT;
        });
    };
    api.boneAt = [](void* context, MmsHandle source, uint32_t index, MmsEvaluationBoneV1* out) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner ? c->owner->BoneAt(*c, source, index, out) : MMS_E_ARGUMENT;
        });
    };
    api.sampleBone = [](void* context, MmsHandle source, MmsId bone, MmsTime time, MmsBoneChannelsV1* out) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner ? c->owner->Sample(*c, source, bone, time, out) : MMS_E_ARGUMENT;
        });
    };
    api.retain = [](void* context, MmsHandle source, MmsHandle* out) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner ? c->owner->Retain(*c, source, out) : MMS_E_ARGUMENT;
        });
    };
    api.release = [](void* context, MmsHandle source) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner ? c->owner->Release(*c, source) : MMS_E_ARGUMENT;
        });
    };
    api.createSourceChannels = [](void* context, const MmsEvaluationSourceQueryV1* query, uint32_t channels, MmsHandle* out) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner ? c->owner->CreateChannels(*c, query, channels, out) : MMS_E_ARGUMENT;
        });
    };
    api.describeSourceChannels = [](void* context, MmsHandle source, MmsEvaluationSourceInfoV1* out) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner ? c->owner->DescribeChannels(*c, source, out) : MMS_E_ARGUMENT;
        });
    };
    api.morphAt = [](void* context, MmsHandle source, uint32_t index, MmsEvaluationMorphV1* out) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner ? c->owner->MorphAt(*c, source, index, out) : MMS_E_ARGUMENT;
        });
    };
    api.sampleMorph = [](void* context, MmsHandle source, MmsId morph, MmsTime time, MmsMorphWeightV1* out) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner ? c->owner->SampleMorph(*c, source, morph, time, out) : MMS_E_ARGUMENT;
        });
    };
    api.describeSourceDisplay = [](void* context, MmsHandle source, MmsEvaluationSourceInfoV1* out) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner ? c->owner->DescribeDisplay(*c, source, out) : MMS_E_ARGUMENT;
        });
    };
    api.ikAt = [](void* context, MmsHandle source, uint32_t index, MmsEvaluationIkV1* out) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner ? c->owner->IkAt(*c, source, index, out) : MMS_E_ARGUMENT;
        });
    };
    api.selectorAt = [](void* context, MmsHandle source, uint32_t index, MmsEvaluationSelectorV1* out) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner ? c->owner->SelectorAt(*c, source, index, out) : MMS_E_ARGUMENT;
        });
    };
    api.sampleVisibility = [](void* context, MmsHandle source, MmsTime time, MmsDisplayStateV1* out) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner ? c->owner->SampleVisibility(*c, source, time, out) : MMS_E_ARGUMENT;
        });
    };
    api.sampleIk = [](void* context, MmsHandle source, uint32_t index, MmsTime time, MmsIkStateV1* out) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner ? c->owner->SampleIk(*c, source, index, time, out) : MMS_E_ARGUMENT;
        });
    };
    api.sampleParent = [](void* context, MmsHandle source, uint32_t index, MmsTime time, MmsParentSelectionV1* out) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner ? c->owner->SampleParent(*c, source, index, time, out) : MMS_E_ARGUMENT;
        });
    };
    api.sampleParentState = [](void* context, MmsHandle source, uint32_t index, MmsTime time, MmsParentStateV1* out) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner ? c->owner->SampleParentState(*c, source, index, time, out) : MMS_E_ARGUMENT;
        });
    };
    api.getSceneCapabilities = [](void* context, MmsEvaluationSceneCapsV1* out) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner ? c->owner->SceneCapabilities(*c, out) : MMS_E_ARGUMENT;
        });
    };
    api.createSceneSource = [](void* context, const MmsEvaluationSceneQueryV1* query, MmsHandle* out) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner ? c->owner->CreateScene(*c, query, out) : MMS_E_ARGUMENT;
        });
    };
    api.describeSceneSource = [](void* context, MmsHandle source, MmsEvaluationSceneInfoV1* out) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner ? c->owner->DescribeScene(*c, source, out) : MMS_E_ARGUMENT;
        });
    };
    api.sceneModelAt = [](void* context, MmsHandle source, uint32_t index, MmsEvaluationSceneModelV1* out) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner ? c->owner->SceneModelAt(*c, source, index, out) : MMS_E_ARGUMENT;
        });
    };
    api.sceneBoneAt = [](void* context, MmsHandle source, uint32_t model, uint32_t bone, MmsEvaluationSceneBoneV1* out) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner ? c->owner->SceneBoneAt(*c, source, model, bone, out) : MMS_E_ARGUMENT;
        });
    };
    api.evaluateFrame = [](void* context, const MmsEvaluationFrameQueryV1* query, MmsHandle* out) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner ? c->owner->EvaluateFrame(*c, query, out) : MMS_E_ARGUMENT;
        });
    };
    api.describeFrame = [](void* context, MmsHandle frame, MmsEvaluationFrameInfoV1* out) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner ? c->owner->DescribeFrame(*c, frame, out) : MMS_E_ARGUMENT;
        });
    };
    api.frameModelAt = [](void* context, MmsHandle frame, uint32_t index, MmsEvaluationSceneModelV1* out) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner ? c->owner->FrameModelAt(*c, frame, index, out) : MMS_E_ARGUMENT;
        });
    };
    api.readBonePose = [](void* context, MmsHandle frame, uint32_t model, uint32_t bone, MmsEvaluationScenePoseV1* out) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner ? c->owner->ReadBonePose(*c, frame, model, bone, out) : MMS_E_ARGUMENT;
        });
    };
    api.getMeshCapabilities = [](void* ctx, MmsEvaluationMeshCapsV1* out) {
        return Gateway([&] { if (!ctx) return MMS_E_ARGUMENT; auto& c = *static_cast<Client*>(ctx); return c.owner ? c.owner->MeshCapabilities(c, out) : MMS_E_ARGUMENT; });
    };
    api.createMeshSceneSource = [](void* ctx, const MmsEvaluationSceneQueryV1* q, MmsHandle* out) {
        return Gateway([&] { if (!ctx) return MMS_E_ARGUMENT; auto& c = *static_cast<Client*>(ctx); return c.owner ? c.owner->CreateScene(c, q, out, true) : MMS_E_ARGUMENT; });
    };
    api.describeMesh = [](void* ctx, MmsHandle h, uint32_t m, MmsEvaluationMeshInfoV1* out) {
        return Gateway([&] { if (!ctx) return MMS_E_ARGUMENT; auto& c = *static_cast<Client*>(ctx); return c.owner ? c.owner->DescribeMesh(c, h, m, out) : MMS_E_ARGUMENT; });
    };
    api.readMeshIndices = [](void* ctx, MmsHandle h, uint32_t m, uint32_t first, uint32_t count, uint32_t* out) {
        return Gateway([&] { if (!ctx) return MMS_E_ARGUMENT; auto& c = *static_cast<Client*>(ctx); return c.owner ? c.owner->ReadMesh(c, h, m, first, count, out, 0) : MMS_E_ARGUMENT; });
    };
    api.readMeshMaterials = [](void* ctx, MmsHandle h, uint32_t m, uint32_t first, uint32_t count, MmsEvaluationMeshMaterialV1* out) {
        return Gateway([&] { if (!ctx) return MMS_E_ARGUMENT; auto& c = *static_cast<Client*>(ctx); return c.owner ? c.owner->ReadMesh(c, h, m, first, count, out, 1) : MMS_E_ARGUMENT; });
    };
    api.readMeshBindVertices = [](void* ctx, MmsHandle h, uint32_t m, uint32_t first, uint32_t count, MmsEvaluationMeshVertexV1* out) {
        return Gateway([&] { if (!ctx) return MMS_E_ARGUMENT; auto& c = *static_cast<Client*>(ctx); return c.owner ? c.owner->ReadMesh(c, h, m, first, count, out, 2) : MMS_E_ARGUMENT; });
    };
    api.readMeshVertices = [](void* ctx, MmsHandle h, uint32_t m, uint32_t first, uint32_t count, MmsEvaluationMeshVertexV1* out) {
        return Gateway([&] { if (!ctx) return MMS_E_ARGUMENT; auto& c = *static_cast<Client*>(ctx); return c.owner ? c.owner->ReadMesh(c, h, m, first, count, out, 3) : MMS_E_ARGUMENT; });
    };
    api.getMaterialCapabilities = [](void* ctx, MmsEvaluationMaterialCapsV1* out) {
        return Gateway([&] { if (!ctx) return MMS_E_ARGUMENT; auto& c = *static_cast<Client*>(ctx); return c.owner ? c.owner->MaterialCapabilities(c, out) : MMS_E_ARGUMENT; });
    };
    api.createMaterialSceneSource = [](void* ctx, const MmsEvaluationSceneQueryV1* q, MmsHandle* out) {
        return Gateway([&] { if (!ctx) return MMS_E_ARGUMENT; auto& c = *static_cast<Client*>(ctx); return c.owner ? c.owner->CreateScene(c, q, out, 2) : MMS_E_ARGUMENT; });
    };
    api.materialAt = [](void* ctx, MmsHandle h, uint32_t model, uint32_t index, MmsEvaluationMaterialIdV1* out) {
        return Gateway([&] { if (!ctx) return MMS_E_ARGUMENT; auto& c = *static_cast<Client*>(ctx); return c.owner ? c.owner->MaterialAt(c, h, model, index, out) : MMS_E_ARGUMENT; });
    };
    api.readFrameMaterials = [](void* ctx, MmsHandle h, uint32_t model, uint32_t first, uint32_t count, MmsEvaluationMaterialV1* out) {
        return Gateway([&] { if (!ctx) return MMS_E_ARGUMENT; auto& c = *static_cast<Client*>(ctx); return c.owner ? c.owner->ReadMesh(c, h, model, first, count, out, 4) : MMS_E_ARGUMENT; });
    };
    api.getReferenceCapabilities = [](void* ctx, MmsEvaluationReferenceCapsV1* out) {
        return Gateway([&] { if (!ctx) return MMS_E_ARGUMENT; auto& c = *static_cast<Client*>(ctx); return c.owner ? c.owner->ReferenceCapabilities(c, out) : MMS_E_ARGUMENT; });
    };
    api.createReferenceSceneSource = [](void* ctx, const MmsEvaluationSceneQueryV1* q, MmsHandle* out) {
        return Gateway([&] { if (!ctx) return MMS_E_ARGUMENT; auto& c = *static_cast<Client*>(ctx); return c.owner ? c.owner->CreateScene(c, q, out, 3) : MMS_E_ARGUMENT; });
    };
    api.readMaterialReferences = [](void* ctx, MmsHandle h, uint32_t model, uint32_t index, MmsEvaluationMaterialReferencesV1* out) {
        return Gateway([&] { if (!ctx) return MMS_E_ARGUMENT; auto& c = *static_cast<Client*>(ctx); return c.owner ? c.owner->ReadReference(c, h, model, index, out, false) : MMS_E_ARGUMENT; });
    };
    api.readToonTable = [](void* ctx, MmsHandle h, uint32_t model, MmsEvaluationToonTableV1* out) {
        return Gateway([&] { if (!ctx) return MMS_E_ARGUMENT; auto& c = *static_cast<Client*>(ctx); return c.owner ? c.owner->ReadReference(c, h, model, 0, out, true) : MMS_E_ARGUMENT; });
    };
    api.createBoneMotionSource = [](void* context, const MmsEvaluationSourceQueryV1* query, MmsHandle* out) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner ? c->owner->CreateChannels(*c, query, kEvaluationBoneMotion, out, true) : MMS_E_ARGUMENT;
        });
    };
    api.describeBoneMotion = [](void* context, MmsHandle handle, MmsBoneMotionInfoV1* out) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner ? c->owner->ReadMotion(*c, handle, MotionRecord::Info, 0, 1, out) : MMS_E_ARGUMENT;
        });
    };
    api.boneMotionTrackAt = [](void* context, MmsHandle handle, uint32_t index, MmsBoneMotionTrackV1* out) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner ? c->owner->ReadMotion(*c, handle, MotionRecord::Track, index, 1, out) : MMS_E_ARGUMENT;
        });
    };
    api.readBoneMotionKeys = [](void* context, MmsHandle handle, uint32_t first, uint32_t count, MmsBoneMotionKeyV1* out) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner ? c->owner->ReadMotion(*c, handle, MotionRecord::Keys, first, count, out) : MMS_E_ARGUMENT;
        });
    };
    api.boneMotionIkAt = [](void* context, MmsHandle handle, uint32_t index, MmsBoneMotionIkV1* out) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner ? c->owner->ReadMotion(*c, handle, MotionRecord::Ik, index, 1, out) : MMS_E_ARGUMENT;
        });
    };
    api.replaceBoneMotionRange = [](void* context, MmsHandle handle, const MmsBoneMotionReplaceV1* edit) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner ? c->owner->ReplaceMotion(*c, handle, edit) : MMS_E_ARGUMENT;
        });
    };
    api.replaceSignedBoneMotionRange = [](void* context, MmsHandle handle, const MmsBoneMotionReplaceV1* edit) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner ? c->owner->ReplaceMotion(*c, handle, edit, true) : MMS_E_ARGUMENT;
        });
    };
    api.createMorphMotionSource = [](void* context, const MmsEvaluationSourceQueryV1* query, MmsHandle* out) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner ? c->owner->CreateChannels(*c, query, kEvaluationMorphMotion, out, true) : MMS_E_ARGUMENT;
        });
    };
    api.describeMorphMotion = [](void* context, MmsHandle handle, MmsMorphMotionInfoV1* out) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner ? c->owner->ReadMorphMotion(*c, handle, MotionRecord::Info, 0, 1, out) : MMS_E_ARGUMENT;
        });
    };
    api.morphMotionTrackAt = [](void* context, MmsHandle handle, uint32_t index, MmsMorphMotionTrackV1* out) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner ? c->owner->ReadMorphMotion(*c, handle, MotionRecord::Track, index, 1, out) : MMS_E_ARGUMENT;
        });
    };
    api.readMorphMotionKeys = [](void* context, MmsHandle handle, uint32_t first, uint32_t count, MmsMorphMotionKeyV1* out) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner ? c->owner->ReadMorphMotion(*c, handle, MotionRecord::Keys, first, count, out) : MMS_E_ARGUMENT;
        });
    };
    api.replaceSignedMorphMotionRange = [](void* context, MmsHandle handle, const MmsMorphMotionReplaceV1* edit) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner ? c->owner->ReplaceMorphRange(*c, handle, edit) : MMS_E_ARGUMENT;
        });
    };
    api.createCameraMotionSource = [](void* context, const MmsEvaluationSceneQueryV1* query, MmsHandle* out) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            if (!c || !c->owner) return MMS_E_ARGUMENT;
            if (GetCurrentThreadId() != c->owner->thread_) return MMS_E_THREAD;
            if (!Valid(query)) return MMS_E_ARGUMENT;
            const MmsEvaluationSourceQueryV1 request{Header<MmsEvaluationSourceQueryV1>(), {},
                query->maxRetainedBytes, query->flags, query->reserved};
            return c->owner->CreateChannels(*c, &request, kEvaluationCameraMotion, out, true);
        });
    };
    api.describeCameraMotion = [](void* context, MmsHandle handle, MmsCameraMotionInfoV1* out) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner ? c->owner->ReadCameraMotion(*c, handle, MotionRecord::Info, 0, 1, out) : MMS_E_ARGUMENT;
        });
    };
    api.readCameraMotionKeys = [](void* context, MmsHandle handle, uint32_t first, uint32_t count, MmsCameraMotionKeyV1* out) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner ? c->owner->ReadCameraMotion(*c, handle, MotionRecord::Keys, first, count, out) : MMS_E_ARGUMENT;
        });
    };
    api.replaceSignedCameraMotionRange = [](void* context, MmsHandle handle, const MmsCameraMotionReplaceV1* edit) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner ? c->owner->ReplaceCameraRange(*c, handle, edit) : MMS_E_ARGUMENT;
        });
    };
    api.sampleCameraMotion = [](void* context, MmsHandle handle, MmsTime time, MmsCameraMotionSampleV1* out) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner ? c->owner->SampleCameraMotion(*c, handle, time, out) : MMS_E_ARGUMENT;
        });
    };
    api.createCameraSamplingSource = [](void* context, const MmsEvaluationSceneQueryV1* query, MmsHandle* out) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            if (!c || !c->owner) return MMS_E_ARGUMENT;
            if (GetCurrentThreadId() != c->owner->thread_) return MMS_E_THREAD;
            if (!Valid(query)) return MMS_E_ARGUMENT;
            const MmsEvaluationSourceQueryV1 request{Header<MmsEvaluationSourceQueryV1>(), {},
                query->maxRetainedBytes, query->flags, query->reserved};
            return c->owner->CreateChannels(*c, &request, kEvaluationCameraMotion, out, true, kCaptureCameraSampling);
        });
    };
    api.replaceNegativeCameraMotionCurves = [](void* context, MmsHandle handle, const MmsCameraCurveReplaceV1* edit) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner ? c->owner->ReplaceNegativeCameraCurves(*c, handle, edit) : MMS_E_ARGUMENT;
        });
    };
    api.replacePositiveCameraMotionCurves = [](void* context, MmsHandle handle, const MmsPositiveCameraCurvesV1* edit) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner ? c->owner->ReplacePositiveCameraTrack(*c, handle, edit) : MMS_E_ARGUMENT;
        });
    };
    api.sampleCameraTransform = [](void* context, MmsHandle camera, MmsHandle frame, MmsTime time, MmsCameraTransformV1* out) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner ? c->owner->SampleCameraTransform(*c, camera, frame, time, out) : MMS_E_ARGUMENT;
        });
    };
    api.createSignedSceneSource = [](void* context, const MmsEvaluationSignedSceneQueryV1* query, MmsHandle* out) {
        return Gateway([&]() -> MmsResult {
            auto* c = static_cast<Client*>(context);
            if (!c || !c->owner) return MMS_E_ARGUMENT;
            if (GetCurrentThreadId() != c->owner->thread_) return MMS_E_THREAD;
            if (!Valid(query) || query->reserved) return MMS_E_ARGUMENT;
            const MmsEvaluationSceneQueryV1 request{Header<MmsEvaluationSceneQueryV1>(), query->maxRetainedBytes, 0, 0};
            return c->owner->CreateScene(*c, &request, out, query->kind, true);
        });
    };
    api.evaluateSignedFrame = [](void* context, const MmsEvaluationFrameQueryV1* query, MmsHandle* out) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner ? c->owner->EvaluateFrame(*c, query, out, true) : MMS_E_ARGUMENT;
        });
    };
    api.createEnvironmentMotionSource = [](void* context, const MmsEvaluationSceneQueryV1* query, MmsHandle* out) {
        return Gateway([&]() -> MmsResult {
            auto* c = static_cast<Client*>(context);
            if (!c || !c->owner) return MMS_E_ARGUMENT;
            if (GetCurrentThreadId() != c->owner->thread_) return MMS_E_THREAD;
            if (!Valid(query)) return MMS_E_ARGUMENT;
            const MmsEvaluationSourceQueryV1 request{Header<MmsEvaluationSourceQueryV1>(), {},
                query->maxRetainedBytes, query->flags, query->reserved};
            return c->owner->CreateChannels(*c, &request, kEvaluationEnvironmentMotion, out, true);
        });
    };
    api.describeEnvironmentMotion = [](void* context, MmsHandle source, MmsEnvironmentMotionInfoV1* out) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner
                ? c->owner->ReadEnvironmentMotion(*c, source, MotionRecord::Info, 0, 0, 1, out) : MMS_E_ARGUMENT;
        });
    };
    api.readEnvironmentMotionKeys = [](void* context, MmsHandle source, uint32_t track, uint32_t first,
        uint32_t count, MmsEnvironmentMotionKeyV1* out) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner
                ? c->owner->ReadEnvironmentMotion(*c, source, MotionRecord::Keys, track, first, count, out) : MMS_E_ARGUMENT;
        });
    };
    api.sampleEnvironmentMotion = [](void* context, MmsHandle source, MmsTime time, uint32_t flags,
        MmsEnvironmentMotionSampleV1* out) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner
                ? c->owner->SampleEnvironmentMotion(*c, source, time, flags, out) : MMS_E_ARGUMENT;
        });
    };
    api.replaceEnvironmentMotionRange = [](void* context, MmsHandle source, const MmsEnvironmentMotionReplaceV1* edit) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner ? c->owner->ReplaceEnvironmentRange(*c, source, edit) : MMS_E_ARGUMENT;
        });
    };
    api.replaceNegativeEnvironmentCurves = [](void* context, MmsHandle source, const MmsEnvironmentCurveReplaceV1* edit) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner ? c->owner->ReplaceNegativeEnvironmentCurves(*c, source, edit) : MMS_E_ARGUMENT;
        });
    };
    api.replacePositiveEnvironmentCurves = [](void* context, MmsHandle source, const MmsPositiveEnvironmentCurvesV1* edit) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner ? c->owner->ReplacePositiveEnvironmentTrack(*c, source, edit) : MMS_E_ARGUMENT;
        });
    };
    api.describeEnvironmentTail = [](void* context, MmsHandle source, uint32_t track, MmsEnvironmentTailInfoV1* out) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner
                ? c->owner->ReadEnvironmentMotion(*c, source, MotionRecord::EnvironmentTail, track, 0, 1, out) : MMS_E_ARGUMENT;
        });
    };
    api.replaceEnvironmentTailCurves = [](void* context, MmsHandle source, const MmsEnvironmentTailEditV1* edit) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner ? c->owner->ReplaceEnvironmentTailCurves(*c, source, edit) : MMS_E_ARGUMENT;
        });
    };
    api.createAccessoryMotionSource = [](void* context, const MmsEvaluationSourceQueryV1* query, MmsHandle* out) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner
                ? c->owner->CreateChannels(*c, query, kEvaluationAccessoryMotion, out, true) : MMS_E_ARGUMENT;
        });
    };
    api.describeAccessoryMotion = [](void* context, MmsHandle source, MmsAccessoryMotionSourceInfoV1* out) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner
                ? c->owner->ReadAccessoryMotion(*c, source, MotionRecord::Info, 0, 1, out) : MMS_E_ARGUMENT;
        });
    };
    api.readAccessoryMotionKeys = [](void* context, MmsHandle source, uint32_t first, uint32_t count,
        MmsAccessoryMotionKeyV1* out) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner
                ? c->owner->ReadAccessoryMotion(*c, source, MotionRecord::Keys, first, count, out) : MMS_E_ARGUMENT;
        });
    };
    api.sampleAccessoryMotion = [](void* context, MmsHandle source, MmsTime time, MmsAccessoryMotionPoseV1* out) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner ? c->owner->SampleAccessoryMotion(*c, source, time, out) : MMS_E_ARGUMENT;
        });
    };
    api.sampleAccessoryTransform = [](void* context, MmsHandle accessory, MmsHandle frame, MmsTime time,
        MmsAccessoryTransformV1* out) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner ? c->owner->SampleAccessoryTransform(*c, accessory, frame, time, out) : MMS_E_ARGUMENT;
        });
    };
    api.replaceAccessoryMotionRange = [](void* context, MmsHandle source, const MmsAccessoryMotionReplaceV1* edit) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner ? c->owner->ReplaceAccessoryRange(*c, source, edit) : MMS_E_ARGUMENT;
        });
    };
    api.replaceNegativeAccessoryMotionCurves = [](void* context, MmsHandle source, const MmsAccessoryCurveReplaceV1* edit) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner ? c->owner->ReplaceNegativeAccessoryCurves(*c, source, edit) : MMS_E_ARGUMENT;
        });
    };
    api.replacePositiveAccessoryMotionCurves = [](void* context, MmsHandle source, const MmsPositiveAccessoryCurvesV1* edit) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner ? c->owner->ReplacePositiveAccessoryTrack(*c, source, edit) : MMS_E_ARGUMENT;
        });
    };
    api.describeAccessoryTail = [](void* context, MmsHandle source, MmsAccessoryTailInfoV1* out) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner
                ? c->owner->ReadAccessoryMotion(*c, source, MotionRecord::AccessoryTail, 0, 1, out) : MMS_E_ARGUMENT;
        });
    };
    api.replaceAccessoryTailCurves = [](void* context, MmsHandle source, const MmsAccessoryTailEditV1* edit) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner ? c->owner->ReplaceAccessoryTailCurves(*c, source, edit) : MMS_E_ARGUMENT;
        });
    };
    api.frameImpulseCount = [](void* context, MmsHandle frame, uint32_t model, uint32_t* out) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner && out ? c->owner->FrameImpulse(*c, frame, model, 0, nullptr, out) : MMS_E_ARGUMENT;
        });
    };
    api.frameImpulseAt = [](void* context, MmsHandle frame, uint32_t model, uint32_t index, MmsEvaluationImpulseV1* out) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner && out ? c->owner->FrameImpulse(*c, frame, model, index, out, nullptr) : MMS_E_ARGUMENT;
        });
    };
    api.replaceBoneMotionBatch = [](void* context, const MmsBoneMotionBatchV1* request) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner ? c->owner->WriteMotionBatch(*c, request, nullptr) : MMS_E_ARGUMENT;
        });
    };
    api.replaceSignedBoneMotionBatch = [](void* context, const MmsBoneMotionBatchV1* request) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(context);
            return c && c->owner ? c->owner->WriteMotionBatch(*c, request, nullptr, true) : MMS_E_ARGUMENT;
        });
    };
    api.createAccessoryMeshSource = [](void* ctx, const MmsEvaluationSourceQueryV1* query, MmsHandle* out) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(ctx);
            return c && c->owner ? c->owner->CreateChannels(*c, query, kEvaluationAccessoryMotion, out, true, kCaptureAccessoryMesh) : MMS_E_ARGUMENT;
        });
    };
    api.sampleAccessoryMesh = [](void* ctx, const MmsAccessoryMeshSampleQueryV1* query, MmsHandle* out) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(ctx);
            return c && c->owner ? c->owner->SampleAccessoryMesh(*c, query, out) : MMS_E_ARGUMENT;
        });
    };
    api.describeAccessoryMeshFrame = [](void* ctx, MmsHandle frame, MmsAccessoryMeshFrameInfoV1* out) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(ctx);
            return c && c->owner ? c->owner->DescribeAccessoryMeshFrame(*c, frame, out) : MMS_E_ARGUMENT;
        });
    };
    api.readAccessoryMeshVertices = [](void* ctx, MmsHandle frame, uint32_t first, uint32_t count, MmsEvaluationMeshVertexV1* out) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(ctx);
            return c && c->owner ? c->owner->ReadAccessoryMesh(*c, frame, first, count, out, &AccessoryMeshFrameData::vertices) : MMS_E_ARGUMENT;
        });
    };
    api.readAccessoryMeshIndices = [](void* ctx, MmsHandle frame, uint32_t first, uint32_t count, uint32_t* out) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(ctx);
            return c && c->owner ? c->owner->ReadAccessoryMesh(*c, frame, first, count, out, &AccessoryMeshFrameData::indices) : MMS_E_ARGUMENT;
        });
    };
    api.readAccessoryMeshMaterials = [](void* ctx, MmsHandle frame, uint32_t first, uint32_t count, MmsEvaluationMeshMaterialV1* out) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(ctx);
            return c && c->owner ? c->owner->ReadAccessoryMesh(*c, frame, first, count, out, &AccessoryMeshFrameData::materials) : MMS_E_ARGUMENT;
        });
    };
    api.readBonePoses = [](void* ctx, MmsHandle frame, uint32_t model, uint32_t first, uint32_t count, MmsEvaluationScenePoseV1* out) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(ctx);
            return c && c->owner ? c->owner->ReadBonePoses(*c, frame, model, first, count, out) : MMS_E_ARGUMENT;
        });
    };
    api.sampleBones = [](void* ctx, MmsHandle source, const MmsId* bones, uint32_t count, MmsTime time, MmsBoneChannelsV1* out) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(ctx);
            return c && c->owner ? c->owner->SampleBones(*c, source, bones, count, time, out) : MMS_E_ARGUMENT;
        });
    };
    api.sampleMorphs = [](void* ctx, MmsHandle source, const MmsId* morphs, uint32_t count, MmsTime time, MmsMorphWeightV1* out) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(ctx);
            return c && c->owner ? c->owner->SampleMorphs(*c, source, morphs, count, time, out) : MMS_E_ARGUMENT;
        });
    };
    api.queryData = [](void* ctx, MmsHandle handle, uint32_t objectIndex, MmsString dataId, void* outStruct, uint32_t outSize) {
        return Gateway([&] {
            auto* c = static_cast<Client*>(ctx);
            return c && c->owner ? c->owner->QueryData(*c, handle, objectIndex, dataId, outStruct, outSize) : MMS_E_ARGUMENT;
        });
    };
    api.sampleCapabilities = [](void* ctx, MmsSampleCapsV1* out) {
        return WithSampleClient(ctx, [&](auto& c) { return c.owner->SampleCapabilities(c, out); });
    };
    api.requestSamples = [](void* ctx, const MmsSampleRequestV1* request, MmsHandle* out) {
        return WithSampleClient(ctx, [&](auto& c) { return c.owner->RequestSamples(c, request, out); });
    };
    api.querySamples = [](void* ctx, MmsHandle job, MmsSampleJobInfoV1* out) {
        return WithSampleClient(ctx, [&](auto& c) { return c.owner->QuerySamples(c, job, out); });
    };
    api.readSample = [](void* ctx, MmsHandle job, uint32_t index, MmsSampleResultV1* out) {
        return WithSampleClient(ctx, [&](auto& c) { return c.owner->ReadSample(c, job, index, out); });
    };
    api.cancelSamples = [](void* ctx, MmsHandle job) {
        return WithSampleClient(ctx, [&](auto& c) { return c.owner->StopSamples(c, job, false); });
    };
    api.releaseSamples = [](void* ctx, MmsHandle job) {
        return WithSampleClient(ctx, [&](auto& c) { return c.owner->StopSamples(c, job, true); });
    };
    return api;
}

template<class Write> MmsResult EvaluationStore::WriteMotion(Client& client, MmsHandle handle,
    uint32_t channel, Write&& write) {
    std::shared_ptr<const Payload> payload;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (client.retired) return MMS_E_NOT_READY;
        if (acquiring_) return MMS_E_BUSY;
        const auto found = sources_.find(handle);
        if (found == sources_.end() || found->second.owner != &client) return MMS_E_NOT_FOUND;
        const auto& candidate = *found->second.data;
        if (candidate.kind != Payload::Kind::Channels) return MMS_E_UNSUPPORTED;
        // A sampling lease may freeze morph and display channels alongside
        // bones. Registration sources still require an exact kind match.
        if (channel == MMS_EVALUATION_CAP_BONE_CHANNELS) {
            if ((candidate.flags & ~kSampleChannels) || !(candidate.flags & channel))
                return MMS_E_UNSUPPORTED;
        } else if (candidate.flags != channel) return MMS_E_UNSUPPORTED;
        payload = found->second.data;
        acquiring_ = true;
        ++client.active;
    }
    const auto result = Gateway([&] { return write(*payload); });
    FinishMeshRead(payload, client, 0);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        acquiring_ = false;
    }
    return result;
}

MmsResult EvaluationStore::EditBoneCurve(Client& client, MmsHandle source, const MmsBoneCurveHandleV1* input,
    MmsBoneCurvePreviewV1& preview, std::shared_ptr<HistoryChange>* change) {
    if (GetCurrentThreadId() != thread_) return MMS_E_THREAD;
    if (!input || input->h.size != sizeof(*input)) return MMS_E_ARGUMENT;
    if (input->h.major != 1 || input->h.minor) return MMS_E_VERSION;
    const auto request = *input;
    if (Empty(request.model.id) || !request.model.generation || Empty(request.bone) ||
        request.axis >= MMS_BONE_CURVE_AXIS_COUNT ||
        (request.handle != MMS_BONE_CURVE_OUTGOING && request.handle != MMS_BONE_CURVE_INCOMING) ||
        request.firstFrame < 0 || request.firstFrame >= request.lastFrame || request.lastFrame > frame_limits::maximum ||
        !std::isfinite(request.frame) || request.frame < request.firstFrame || request.frame > request.lastFrame ||
        !std::isfinite(request.value)) return MMS_E_ARGUMENT;
    return WriteMotion(client, source, MMS_EVALUATION_CAP_BONE_CHANNELS, [&](const Payload& captured) {
        if (!boneCurveEditor_ || !captured.data->boneCurves) return MMS_E_UNSUPPORTED;
        if (!Same(captured.object, request.model)) return MMS_E_STALE;
        const auto row = captured.index.find(request.bone);
        if (row == captured.index.end()) return MMS_E_NOT_FOUND;
        return boneCurveEditor_(*captured.data, row->second, request, preview, change);
    });
}

MmsResult EvaluationStore::PreviewBoneCurve(Client& client, MmsHandle source, const MmsBoneCurveHandleV1* input,
    MmsBoneCurvePreviewV1* out) {
    if (GetCurrentThreadId() != thread_) return MMS_E_THREAD;
    if (!out || out->h.size != sizeof(*out)) return MMS_E_ARGUMENT;
    if (out->h.major != 1 || out->h.minor) return MMS_E_VERSION;
    MmsBoneCurvePreviewV1 preview{Header<MmsBoneCurvePreviewV1>()};
    if (const auto status = EditBoneCurve(client, source, input, preview, nullptr)) return status;
    *out = preview;
    return MMS_OK;
}

MmsResult EvaluationStore::StageBoneCurve(Client& client, MmsHandle source, const MmsBoneCurveHandleV1* input,
    std::shared_ptr<HistoryChange>& out) {
    MmsBoneCurvePreviewV1 preview{Header<MmsBoneCurvePreviewV1>()};
    return EditBoneCurve(client, source, input, preview, &out);
}

MmsResult EvaluationStore::ReplaceMotion(Client& client, MmsHandle handle, const MmsBoneMotionReplaceV1* edit,
    bool signedRange, std::shared_ptr<HistoryChange>* staged) {
    if (GetCurrentThreadId() != thread_) return MMS_E_THREAD;
    if (!Valid(edit) || edit->firstFrame < (signedRange ? frame_limits::minimum : 0) || edit->lastFrame < edit->firstFrame ||
        edit->lastFrame > frame_limits::maximum || !edit->tracks.data || !edit->tracks.count ||
        edit->tracks.count > MMS_MOTION_MAX_KEYS_PER_WRITE || edit->tracks.stride != sizeof(MmsBoneMotionTrackEditV1) ||
        edit->tracks.recordVersion != 1) return MMS_E_ARGUMENT;
    return WriteMotion(client, handle, kEvaluationBoneMotion, [&](const Payload& source) {
        return replaceMotion_ ? replaceMotion_(source.object, *source.data->motion, *edit, signedRange, staged)
                              : MMS_E_UNSUPPORTED;
    });
}

namespace {
template<class Row, class Track, class Key>
MmsResult ValidateMotionRows(const MmsSpan& span, int firstFrame, uint64_t& tracks, uint64_t& keys) {
    if (!span.count && !span.data && !span.stride && !span.recordVersion) return MMS_OK;
    if ((span.count && !span.data) || span.count > MMS_BONE_MOTION_BATCH_MAX_MODELS ||
        span.stride != sizeof(Row) || span.recordVersion != 1) return MMS_E_ARGUMENT;
    const auto* rows = static_cast<const Row*>(span.data);
    for (uint64_t model = 0; model < span.count; ++model) {
        const auto& range = rows[model].range;
        if (!Valid(&range) || range.firstFrame < firstFrame || range.lastFrame < range.firstFrame ||
            range.lastFrame > frame_limits::maximum || !range.tracks.data || !range.tracks.count ||
            range.tracks.count > MMS_MOTION_MAX_KEYS_PER_WRITE - tracks ||
            range.tracks.stride != sizeof(Track) || range.tracks.recordVersion != 1)
            return MMS_E_ARGUMENT;
        tracks += range.tracks.count;
        const auto* data = static_cast<const Track*>(range.tracks.data);
        for (uint64_t track = 0; track < range.tracks.count; ++track) {
            const auto& span = data[track].keys;
            if ((span.count && !span.data) || span.count > MMS_MOTION_MAX_KEYS_PER_WRITE - keys ||
                span.stride != sizeof(Key) || span.recordVersion != 1) return MMS_E_ARGUMENT;
            keys += span.count;
        }
    }
    return MMS_OK;
}
}
MmsResult EvaluationStore::WriteMotionBatch(Client& client, const MmsBoneMotionBatchV1* edit,
    std::shared_ptr<HistoryChange>* staged, bool signedRange) {
    if (staged) staged->reset();
    if (GetCurrentThreadId() != thread_) return MMS_E_THREAD;
    if (!replaceBoneMotionBatch_) return MMS_E_UNSUPPORTED;
    if (!Valid(edit) || !edit->models.count) return MMS_E_ARGUMENT;
    uint64_t tracks = 0, keys = 0;
    if (auto status = ValidateMotionRows<MmsBoneMotionBatchModelV1, MmsBoneMotionTrackEditV1, MmsBoneMotionKeyV1>(
        edit->models, signedRange ? frame_limits::minimum : 0, tracks, keys)) return status;
    const auto* rows = static_cast<const MmsBoneMotionBatchModelV1*>(edit->models.data);
    const auto count = static_cast<uint32_t>(edit->models.count);
    std::vector<std::shared_ptr<const Payload>> snapshots;
    std::vector<BoneMotionBatchInput> inputs;
    snapshots.reserve(count);
    inputs.reserve(count);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (client.retired) return MMS_E_NOT_READY;
        if (acquiring_) return MMS_E_BUSY;
        for (uint32_t model = 0; model < count; ++model) {
            const auto found = sources_.find(rows[model].source);
            if (found == sources_.end() || found->second.owner != &client) return MMS_E_NOT_FOUND;
            const auto& source = found->second.data;
            if (source->kind != Payload::Kind::Channels || source->flags != kEvaluationBoneMotion)
                return MMS_E_UNSUPPORTED;
            snapshots.push_back(source);
            inputs.push_back({source->object, source->data->motion.get(), &rows[model].range});
        }
        acquiring_ = true;
        client.active += count;
    }
    const auto result = Gateway([&] { return replaceBoneMotionBatch_(inputs, staged); });
    for (auto& snapshot : snapshots) FinishMeshRead(snapshot, client, 0);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        acquiring_ = false;
    }
    return result;
}

MmsResult EvaluationStore::StageCombinedMotion(Client& client, const MmsMotionBatchV1* edit,
    std::shared_ptr<HistoryChange>& staged) {
    staged.reset();
    if (GetCurrentThreadId() != thread_) return MMS_E_THREAD;
    if (!stageMotionBatch_) return MMS_E_UNSUPPORTED;
    if (!Valid(edit) || (!edit->bones.count && !edit->morphs.count)) return MMS_E_ARGUMENT;
    uint64_t tracks = 0, keys = 0;
    if (auto status = ValidateMotionRows<MmsBoneMotionBatchModelV1, MmsBoneMotionTrackEditV1, MmsBoneMotionKeyV1>(
        edit->bones, 0, tracks, keys)) return status;
    if (auto status = ValidateMotionRows<MmsMorphMotionBatchModelV1, MmsMorphMotionTrackEditV1, MmsMorphMotionKeyV1>(
        edit->morphs, 0, tracks, keys)) return status;

    std::vector<std::shared_ptr<const Payload>> snapshots;
    std::vector<BoneMotionBatchInput> bones;
    std::vector<MorphMotionBatchInput> morphs;
    snapshots.reserve(edit->bones.count + edit->morphs.count);
    bones.reserve(edit->bones.count);
    morphs.reserve(edit->morphs.count);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (client.retired) return MMS_E_NOT_READY;
        if (acquiring_) return MMS_E_BUSY;
        auto pin = [&](MmsHandle handle, uint32_t flags) -> MmsResult {
            auto source = sources_.find(handle);
            if (source == sources_.end() || source->second.owner != &client) return MMS_E_NOT_FOUND;
            const auto& data = source->second.data;
            if (data->kind != Payload::Kind::Channels || data->flags != flags) return MMS_E_UNSUPPORTED;
            snapshots.push_back(data);
            return MMS_OK;
        };
        const auto* boneRows = static_cast<const MmsBoneMotionBatchModelV1*>(edit->bones.data);
        for (size_t i = 0; i < edit->bones.count; ++i) {
            const auto& row = boneRows[i];
            if (auto status = pin(row.source, kEvaluationBoneMotion)) return status;
            const auto& data = snapshots.back();
            bones.push_back({data->object, data->data->motion.get(), &row.range});
        }
        const auto* morphRows = static_cast<const MmsMorphMotionBatchModelV1*>(edit->morphs.data);
        for (size_t i = 0; i < edit->morphs.count; ++i) {
            const auto& row = morphRows[i];
            if (auto status = pin(row.source, kEvaluationMorphMotion)) return status;
            const auto& data = snapshots.back();
            morphs.push_back({data->object, data->data->morphMotion.get(), &row.range});
        }
        acquiring_ = true;
        client.active += static_cast<uint32_t>(snapshots.size());
    }
    const auto result = Gateway([&] { return stageMotionBatch_(bones, morphs, staged); });
    for (auto& snapshot : snapshots) FinishMeshRead(snapshot, client, 0);
    std::lock_guard<std::mutex> lock(mutex_);
    acquiring_ = false;
    return result;
}

MmsResult EvaluationStore::ReplaceMorphRange(Client& client, MmsHandle handle, const MmsMorphMotionReplaceV1* edit,
    std::shared_ptr<HistoryChange>* staged) {
    if (GetCurrentThreadId() != thread_) return MMS_E_THREAD;
    if (!Valid(edit) || edit->firstFrame < frame_limits::minimum || edit->lastFrame < edit->firstFrame ||
        edit->lastFrame > frame_limits::maximum || !edit->tracks.data || !edit->tracks.count ||
        edit->tracks.count > MMS_MOTION_MAX_KEYS_PER_WRITE || edit->tracks.stride != sizeof(MmsMorphMotionTrackEditV1) ||
        edit->tracks.recordVersion != 1) return MMS_E_ARGUMENT;
    return WriteMotion(client, handle, kEvaluationMorphMotion, [&](const Payload& source) {
        return replaceMorphMotion_ ? replaceMorphMotion_(source.object, *source.data->morphMotion, *edit, staged)
                                   : MMS_E_UNSUPPORTED;
    });
}

MmsResult EvaluationStore::ReplaceCameraRange(Client& client, MmsHandle handle, const MmsCameraMotionReplaceV1* edit) {
    if (GetCurrentThreadId() != thread_) return MMS_E_THREAD;
    if (!Valid(edit) || edit->firstFrame < frame_limits::minimum || edit->lastFrame < edit->firstFrame ||
        edit->lastFrame > frame_limits::maximum || (edit->keys.count && !edit->keys.data) ||
        edit->keys.count > MMS_MOTION_MAX_KEYS_PER_WRITE || edit->keys.stride != sizeof(MmsCameraMotionKeyV1) ||
        edit->keys.recordVersion != 1) return MMS_E_ARGUMENT;
    return WriteMotion(client, handle, kEvaluationCameraMotion, [&](const Payload& source) {
        return replaceCameraMotion_ ? replaceCameraMotion_(*source.data->cameraMotion, *edit) : MMS_E_UNSUPPORTED;
    });
}

MmsResult EvaluationStore::ReplaceNegativeCameraCurves(Client& client, MmsHandle handle, const MmsCameraCurveReplaceV1* edit) {
    if (GetCurrentThreadId() != thread_) return MMS_E_THREAD;
    if (!Valid(edit) || !edit->edits.data || !edit->edits.count || edit->edits.count > MMS_CAMERA_CURVE_MAX_EDITS ||
        edit->edits.stride != sizeof(MmsCameraCurveEditV1) || edit->edits.recordVersion != 1) return MMS_E_ARGUMENT;
    return WriteMotion(client, handle, kEvaluationCameraMotion, [&](const Payload& source) {
        if (!source.data->cameraMotion->withAuthors) return MMS_E_UNSUPPORTED;
        return replaceCameraCurves_ ? replaceCameraCurves_(*source.data->cameraMotion, *edit) : MMS_E_UNSUPPORTED;
    });
}

MmsResult EvaluationStore::ReplaceEnvironmentRange(Client& client, MmsHandle handle, const MmsEnvironmentMotionReplaceV1* edit) {
    if (GetCurrentThreadId() != thread_) return MMS_E_THREAD;
    if (!Valid(edit) || edit->track > MMS_ENVIRONMENT_GRAVITY || edit->reserved ||
        edit->firstFrame < frame_limits::minimum || edit->lastFrame < edit->firstFrame ||
        edit->lastFrame > frame_limits::maximum || (edit->keys.count && !edit->keys.data) ||
        edit->keys.count > MMS_MOTION_MAX_KEYS_PER_WRITE || edit->keys.stride != sizeof(MmsEnvironmentMotionKeyV1) ||
        edit->keys.recordVersion != 1) return MMS_E_ARGUMENT;
    return WriteMotion(client, handle, kEvaluationEnvironmentMotion, [&](const Payload& source) {
        return replaceEnvironmentMotion_ ? replaceEnvironmentMotion_(*source.data->environmentMotion, *edit)
                                         : MMS_E_UNSUPPORTED;
    });
}

MmsResult EvaluationStore::ReplacePositiveCameraTrack(Client& client, MmsHandle handle, const MmsPositiveCameraCurvesV1* edit) {
    if (GetCurrentThreadId() != thread_) return MMS_E_THREAD;
    if (!Valid(edit) || edit->reserved || (edit->flags & ~MMS_CAMERA_CURVE_REMOVE)) return MMS_E_ARGUMENT;
    return WriteMotion(client, handle, kEvaluationCameraMotion, [&](const Payload& source) {
        if (!source.data->cameraMotion->withAuthors) return MMS_E_UNSUPPORTED;
        return replacePositiveCameraCurves_ ? replacePositiveCameraCurves_(*source.data->cameraMotion, *edit) : MMS_E_UNSUPPORTED;
    });
}

MmsResult EvaluationStore::ReplaceAccessoryRange(Client& client, MmsHandle handle,
    const MmsAccessoryMotionReplaceV1* edit) {
    if (GetCurrentThreadId() != thread_) return MMS_E_THREAD;
    if (!Valid(edit) || edit->firstFrame < frame_limits::minimum || edit->lastFrame < edit->firstFrame ||
        edit->lastFrame > frame_limits::maximum || (edit->keys.count && !edit->keys.data) ||
        edit->keys.count > MMS_MOTION_MAX_KEYS_PER_WRITE || edit->keys.stride != sizeof(MmsAccessoryMotionKeyV1) ||
        edit->keys.recordVersion != 1) return MMS_E_ARGUMENT;
    return WriteMotion(client, handle, kEvaluationAccessoryMotion, [&](const Payload& source) {
        return replaceAccessoryMotion_ ? replaceAccessoryMotion_(*source.data->accessoryMotion, *edit) : MMS_E_UNSUPPORTED;
    });
}

MmsResult EvaluationStore::ReplaceNegativeAccessoryCurves(Client& client, MmsHandle handle,
    const MmsAccessoryCurveReplaceV1* edit) {
    if (GetCurrentThreadId() != thread_) return MMS_E_THREAD;
    if (!Valid(edit) || !edit->edits.data || !edit->edits.count ||
        edit->edits.count > MMS_ACCESSORY_CURVE_MAX_EDITS || edit->edits.stride != sizeof(MmsAccessoryCurveEditV1) ||
        edit->edits.recordVersion != 1) return MMS_E_ARGUMENT;
    return WriteMotion(client, handle, kEvaluationAccessoryMotion, [&](const Payload& source) {
        return replaceAccessoryCurves_ ? replaceAccessoryCurves_(*source.data->accessoryMotion, *edit) : MMS_E_UNSUPPORTED;
    });
}

MmsResult EvaluationStore::ReplacePositiveAccessoryTrack(Client& client, MmsHandle handle,
    const MmsPositiveAccessoryCurvesV1* edit) {
    if (GetCurrentThreadId() != thread_) return MMS_E_THREAD;
    if (!Valid(edit) || edit->reserved || (edit->flags & ~MMS_ACCESSORY_POSITIVE_CURVE_REMOVE)) return MMS_E_ARGUMENT;
    return WriteMotion(client, handle, kEvaluationAccessoryMotion, [&](const Payload& source) {
        return replacePositiveAccessoryCurves_ ? replacePositiveAccessoryCurves_(*source.data->accessoryMotion, *edit)
                                               : MMS_E_UNSUPPORTED;
    });
}

MmsResult EvaluationStore::ReplaceAccessoryTailCurves(Client& client, MmsHandle handle,
    const MmsAccessoryTailEditV1* edit) {
    if (GetCurrentThreadId() != thread_) return MMS_E_THREAD;
    if (!Valid(edit) || edit->reserved || edit->mode > MMS_ACCESSORY_CURVE_AUTHORED) return MMS_E_ARGUMENT;
    return WriteMotion(client, handle, kEvaluationAccessoryMotion, [&](const Payload& source) {
        return replaceAccessoryTail_ ? replaceAccessoryTail_(*source.data->accessoryMotion, *edit) : MMS_E_UNSUPPORTED;
    });
}

MmsResult EvaluationStore::ReplaceNegativeEnvironmentCurves(Client& client, MmsHandle handle,
    const MmsEnvironmentCurveReplaceV1* edit) {
    if (GetCurrentThreadId() != thread_) return MMS_E_THREAD;
    if (!Valid(edit) || edit->track > MMS_ENVIRONMENT_GRAVITY || edit->reserved ||
        !edit->edits.count || edit->edits.count > MMS_ENVIRONMENT_CURVE_MAX_EDITS || !edit->edits.data ||
        edit->edits.stride != sizeof(MmsEnvironmentCurveEditV1) || edit->edits.recordVersion != 1) return MMS_E_ARGUMENT;
    return WriteMotion(client, handle, kEvaluationEnvironmentMotion, [&](const Payload& source) {
        return replaceEnvironmentCurves_ ? replaceEnvironmentCurves_(*source.data->environmentMotion, *edit)
                                         : MMS_E_UNSUPPORTED;
    });
}

MmsResult EvaluationStore::ReplacePositiveEnvironmentTrack(Client& client, MmsHandle handle,
    const MmsPositiveEnvironmentCurvesV1* edit) {
    if (GetCurrentThreadId() != thread_) return MMS_E_THREAD;
    if (!Valid(edit) || edit->track > MMS_ENVIRONMENT_GRAVITY || (edit->flags & ~MMS_ENVIRONMENT_CURVE_REMOVE))
        return MMS_E_ARGUMENT;
    return WriteMotion(client, handle, kEvaluationEnvironmentMotion, [&](const Payload& source) {
        return replacePositiveEnvironmentCurves_ ? replacePositiveEnvironmentCurves_(*source.data->environmentMotion, *edit)
                                                 : MMS_E_UNSUPPORTED;
    });
}

MmsResult EvaluationStore::ReplaceEnvironmentTailCurves(Client& client, MmsHandle handle,
    const MmsEnvironmentTailEditV1* edit) {
    if (GetCurrentThreadId() != thread_) return MMS_E_THREAD;
    if (!Valid(edit) || edit->track > MMS_ENVIRONMENT_GRAVITY || edit->mode > MMS_ENVIRONMENT_CURVE_AUTHORED)
        return MMS_E_ARGUMENT;
    return WriteMotion(client, handle, kEvaluationEnvironmentMotion, [&](const Payload& source) {
        return replaceEnvironmentTail_ ? replaceEnvironmentTail_(*source.data->environmentMotion, *edit)
                                       : MMS_E_UNSUPPORTED;
    });
}

void EvaluationStore::Retire(Client& client) noexcept {
    try {
        std::vector<MmsHandle> pendingSources;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            client.retired = true;
            RetireSamples(client, lock);
            if (client.meshJob) {
                const auto active = meshJobs_.find(client.meshJob);
                if (active->second->info.state == MMS_MESH_EXPORT_QUEUED) {
                    pendingSources = std::move(active->second->leases);
                    client.meshJob = 0;
                } else {
                    // Only host work runs here. The current sample or
                    // committed publication can finish without UI dispatch.
                    meshWake_.wait(lock, [&] { return !client.meshJob; });
                }
            }
            for (auto it = meshJobs_.begin(); it != meshJobs_.end();) {
                if (it->second->owner == &client) it = meshJobs_.erase(it);
                else ++it;
            }
        }
        for (auto source : pendingSources) Release(client, source);
    } catch (...) {}
}

bool EvaluationStore::HasLeases(Client& client) const {
    std::lock_guard<std::mutex> lock(mutex_);
    // A capture or sample in flight keeps the client alive after its source
    // handle is gone.
    return client.handles != 0 || client.active != 0 || client.meshJob != 0 || client.sampleJobs != 0;
}

MmsResult EvaluationStore::Capabilities(Client& client, MmsEvaluationCapsV1* out, uint32_t extra) {
    if (!out) return MMS_E_ARGUMENT;
    std::lock_guard<std::mutex> lock(mutex_);
    if (client.retired) return MMS_E_NOT_READY;
    MmsEvaluationCapsV1 caps{};
    caps.h = Header<MmsEvaluationCapsV1>();
    // Advertise exactly the channels this store was built to capture.
    caps.flags = (supportedChannels_ & kSampleChannels) | extra;
    caps.maxSources = kMaxSources;
    caps.maxSourceBytes = kMaxSourceBytes;
    caps.maxClientBytes = kMaxClientBytes;
    caps.maxTotalBytes = kMaxTotalBytes;
    *out = caps;
    return MMS_OK;
}

MmsResult EvaluationStore::Create(Client& client, const MmsEvaluationSourceQueryV1* query, MmsHandle* out) {
    // The frozen V1 entry keeps its bone-only meaning by selecting only that
    // channel through the shared lease path.
    return CreateChannels(client, query, MMS_EVALUATION_CAP_BONE_CHANNELS, out);
}

MmsResult EvaluationStore::CreateChannels(Client& client, const MmsEvaluationSourceQueryV1* query,
    uint32_t channels, MmsHandle* out, bool motion, uint32_t captureFlags) {
    if (GetCurrentThreadId() != thread_) return MMS_E_THREAD;
    if (!out) return MMS_E_ARGUMENT;
    if (!Valid(query)) return MMS_E_ARGUMENT;
    if (query->flags || query->reserved) return MMS_E_ARGUMENT;
    const bool camera = channels == kEvaluationCameraMotion;
    const bool environment = channels == kEvaluationEnvironmentMotion;
    const bool accessory = channels == kEvaluationAccessoryMotion;
    const bool mesh = captureFlags == kCaptureAccessoryMesh;
    if (mesh && !SupportsAccessoryMesh()) return MMS_E_UNSUPPORTED;
    const bool global = camera || environment;
    const bool emptyObject = Empty(query->object.id) && !query->object.generation;
    const bool currentModel = motion && !global && !accessory && emptyObject;
    if (global ? !emptyObject : (!currentModel && (Empty(query->object.id) || !query->object.generation)))
        return MMS_E_ARGUMENT;
    if (query->maxRetainedBytes > kMaxSourceBytes) return MMS_E_ARGUMENT;
    if (motion ? (channels != kEvaluationBoneMotion && channels != kEvaluationMorphMotion && !global && !accessory)
               : (!channels || (channels & ~kSampleChannels))) return MMS_E_ARGUMENT;
    const bool bones = (channels & MMS_EVALUATION_CAP_BONE_CHANNELS) != 0;
    const bool morphs = (channels & MMS_EVALUATION_CAP_MORPH_WEIGHTS) != 0;
    const bool display = (channels & MMS_EVALUATION_CAP_DISPLAY) != 0;
    const uint64_t bound = query->maxRetainedBytes ? query->maxRetainedBytes : kMaxSourceBytes;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (client.retired) return MMS_E_NOT_READY;
        // Selection is limited to the channels this store was built to freeze,
        // so a known but unadvertised bit is a capability mismatch. Retirement
        // still refuses every new operation first.
        if (channels & ~supportedChannels_) return MMS_E_UNSUPPORTED;
        if (!capture_ && !captureChannels_) return MMS_E_NOT_READY;
        if (acquiring_) return MMS_E_BUSY;
        if (client.handles >= kMaxHandlesPerClient || sources_.size() >= kMaxTotalHandles) return MMS_E_BUSY;
        if (next_ >= kHandleLimit) return MMS_E_BUSY;
        // Register the pin before the callback so the manager cannot unload or
        // destroy caller-owned state while the capture is running.
        acquiring_ = true;
        ++client.active;
    }

    std::shared_ptr<const EvaluationData> data;
    const MmsResult result = Gateway([&]() -> MmsResult {
        // Both channels are frozen by one atomic callback, so a source either
        // carries the whole requested set or publishes nothing.
        auto request = *query;
        request.flags = captureFlags;
        const MmsResult captured = captureChannels_
            ? captureChannels_(request, channels, bound, data)
            : capture_(request, bound, data);
        if (captured != MMS_OK) return captured;
        if (!data) return MMS_E_FAILED;
        if (currentModel ? (Empty(data->object.id) || !data->object.generation) : !Same(data->object, query->object))
            return MMS_E_ARGUMENT;
        // The capture reports the channels it froze; a mismatch means records
        // may not correspond to the requested source.
        if (data->channels != channels) return MMS_E_ARGUMENT;
        if (bool(data->motion) != (channels == kEvaluationBoneMotion) ||
            bool(data->morphMotion) != (channels == kEvaluationMorphMotion) ||
            bool(data->cameraMotion) != camera || bool(data->environmentMotion) != environment ||
            bool(data->accessoryMotion) != accessory || bool(data->sampleAccessoryMesh) != mesh) return MMS_E_FAILED;
        if (data->bones.size() > UINT32_MAX || data->morphs.size() > UINT32_MAX ||
            data->ik.size() > UINT32_MAX || data->selectors.size() > UINT32_MAX) return MMS_E_ARGUMENT;
        // An unselected channel may not carry records or a callback, while a
        // selected channel must supply its sampler even when it froze nothing.
        if (!bones && (!data->bones.empty() || data->sample || data->boneCurves)) return MMS_E_ARGUMENT;
        if (!morphs && (!data->morphs.empty() || data->sampleMorph)) return MMS_E_ARGUMENT;
        if (!display && (!data->ik.empty() || !data->selectors.empty() ||
            data->sampleVisibility || data->sampleIk || data->sampleParent ||
            data->sampleParentState)) return MMS_E_ARGUMENT;
        if (bones && !data->sample) return MMS_E_FAILED;
        if (morphs && !data->sampleMorph) return MMS_E_FAILED;
        // Display captures one visibility record, one IK switch per chain and
        // one parent selection per target, so those samplers are required even
        // when both display vectors are empty. Either parent sampler version
        // supplies the canonical state; the newer one takes priority.
        if (display && (!data->sampleVisibility || !data->sampleIk ||
            (!data->sampleParent && !data->sampleParentState))) return MMS_E_FAILED;

        // Build every store-owned index before taking the mutex. A failed
        // validation or allocation below publishes nothing. A morph ID that
        // duplicates another morph or aliases a bone ID is ambiguous.
        Index index, morphIndex;
        for (std::size_t n = 0; n < data->bones.size(); ++n) {
            const auto& bone = data->bones[n];
            if (!Valid(&bone) || bone.reserved || !ValidBoneFlags(bone.flags) || Empty(bone.id)) return MMS_E_ARGUMENT;
            if (!index.emplace(bone.id, static_cast<uint32_t>(n)).second) return MMS_E_ARGUMENT;
        }
        for (std::size_t n = 0; n < data->morphs.size(); ++n) {
            const auto& morph = data->morphs[n];
            if (!Valid(&morph) || Empty(morph.id)) return MMS_E_ARGUMENT;
            if (morph.kind > MMS_MORPH_IMPULSE) return MMS_E_ARGUMENT;
            if (!ValidMorphFlags(morph.flags)) return MMS_E_ARGUMENT;
            if (index.find(morph.id) != index.end()) return MMS_E_ARGUMENT;
            if (!morphIndex.emplace(morph.id, static_cast<uint32_t>(n)).second) return MMS_E_ARGUMENT;
        }
        // IK chains and selectors are sampled by index only, so duplicate bone
        // IDs and bones shared with the other channels are legal. A selector is
        // either global to the source model or bound to one nonempty bone.
        for (const auto& ik : data->ik) {
            if (!Valid(&ik) || Empty(ik.bone)) return MMS_E_ARGUMENT;
        }
        for (const auto& selector : data->selectors) {
            if (!Valid(&selector) || selector.reserved) return MMS_E_ARGUMENT;
            if (selector.flags & ~MMS_EVALUATION_SELECTOR_GLOBAL) return MMS_E_ARGUMENT;
            if ((selector.flags & MMS_EVALUATION_SELECTOR_GLOBAL) ? !Empty(selector.bone) : Empty(selector.bone)) return MMS_E_ARGUMENT;
        }

        // The host reports its own snapshot through retainedBytes; the store
        // adds its payload and one conservative node per channel entry plus
        // each tree sentinel. A host that under-reports still pays for the
        // capacities this store can verify.
        uint64_t charge = sizeof(EvaluationData);
        if (!AddBytes(charge, data->bones.capacity(), sizeof(MmsEvaluationBoneV1))) return MMS_E_MEMORY;
        if (!AddBytes(charge, data->morphs.capacity(), sizeof(MmsEvaluationMorphV1))) return MMS_E_MEMORY;
        if (!AddBytes(charge, data->ik.capacity(), sizeof(MmsEvaluationIkV1))) return MMS_E_MEMORY;
        if (!AddBytes(charge, data->selectors.capacity(), sizeof(MmsEvaluationSelectorV1))) return MMS_E_MEMORY;
        if (data->motion) {
            const auto& records = *data->motion;
            if (records.tracks.size() > UINT32_MAX || records.keys.size() > UINT32_MAX || records.ik.size() > UINT32_MAX)
                return MMS_E_ARGUMENT;
            if (!AddBytes(charge, 1, sizeof(BoneMotionData) + 64) ||
                !AddBytes(charge, records.tracks.capacity(), sizeof(MmsBoneMotionTrackV1)) ||
                !AddBytes(charge, records.keys.capacity(), sizeof(MmsBoneMotionKeyV1)) ||
                !AddBytes(charge, records.negativeAuthors.capacity(), sizeof(BoneMotionData::SignedAuthor)) ||
                !AddBytes(charge, records.ik.capacity(), sizeof(MmsBoneMotionIkV1))) return MMS_E_MEMORY;
        }
        if (data->morphMotion) {
            const auto& records = *data->morphMotion;
            if (records.tracks.size() > UINT32_MAX || records.keys.size() > UINT32_MAX) return MMS_E_ARGUMENT;
            if (!AddBytes(charge, 1, sizeof(MorphMotionData) + 64) ||
                !AddBytes(charge, records.tracks.capacity(), sizeof(MmsMorphMotionTrackV1)) ||
                !AddBytes(charge, records.keys.capacity(), sizeof(MmsMorphMotionKeyV1))) return MMS_E_MEMORY;
        }
        if (camera) {
            const auto& records = *data->cameraMotion;
            if (records.keys.size() > UINT32_MAX || records.info.keyCount != records.keys.size()) return MMS_E_FAILED;
            if (!AddBytes(charge, 1, sizeof(CameraMotionData) + 64) ||
                !AddBytes(charge, records.keys.capacity(), sizeof(MmsCameraMotionKeyV1))) return MMS_E_MEMORY;
        }
        if (environment) {
            const auto& records = *data->environmentMotion;
            if (!records.sample || (records.info.authoredTracks & ~7u)) return MMS_E_FAILED;
            if (!AddBytes(charge, 1, sizeof(EnvironmentMotionData) + 64)) return MMS_E_MEMORY;
            for (uint32_t track = 0; track < records.keys.size(); ++track) {
                const auto& keys = records.keys[track];
                if (keys.size() > UINT32_MAX ||
                    !AddBytes(charge, keys.capacity(), sizeof(MmsEnvironmentMotionKeyV1))) return MMS_E_MEMORY;
                int32_t previous = frame_limits::minimum - 1;
                bool zero = false;
                for (const auto& key : keys) {
                    if (!Valid(&key) || key.frame <= previous || key.frame > frame_limits::maximum ||
                        (key.flags & ~(MMS_MOTION_KEY_SELECTED | MMS_ENVIRONMENT_KEY_AUTHORED))) return MMS_E_FAILED;
                    const bool valid = track == MMS_ENVIRONMENT_LIGHT ? ValidEnvironment(key.value.light) :
                        track == MMS_ENVIRONMENT_SHADOW ? ValidEnvironment(key.value.shadow) :
                        ValidEnvironment(key.value.gravity);
                    if (!valid) return MMS_E_FAILED;
                    previous = key.frame;
                    zero |= key.frame == 0;
                }
                if (!zero) return MMS_E_FAILED;
            }
        }
        if (accessory) {
            const auto& records = *data->accessoryMotion;
            if (!records.sample || records.keys.size() > UINT32_MAX ||
                records.info.keyCount != records.keys.size() || !Same(records.info.object, data->object))
                return MMS_E_FAILED;
            if (!AddBytes(charge, 1, sizeof(AccessoryMotionData) + 64) ||
                !AddBytes(charge, records.keys.capacity(), sizeof(MmsAccessoryMotionKeyV1))) return MMS_E_MEMORY;
            int32_t previous = frame_limits::minimum - 1;
            bool zero = false;
            for (const auto& key : records.keys) {
                if (!Valid(&key) || key.frame <= previous || key.frame > frame_limits::maximum ||
                    (key.flags & ~MMS_MOTION_KEY_SELECTED) || !ValidAccessoryPose(key.pose)) return MMS_E_FAILED;
                previous = key.frame;
                zero |= key.frame == 0;
            }
            if (!zero) return MMS_E_FAILED;
        }
        if (data->retainedBytes > charge) charge = data->retainedBytes;
        if (!AddBytes(charge, 1, sizeof(Payload))) return MMS_E_MEMORY;
        if (!AddBytes(charge, static_cast<uint64_t>(index.size()) + 1, kIndexNodeBytes)) return MMS_E_MEMORY;
        if (!AddBytes(charge, static_cast<uint64_t>(morphIndex.size()) + 1, kIndexNodeBytes)) return MMS_E_MEMORY;
        if (charge > bound) return MMS_E_MEMORY;

        auto payload = std::make_shared<Payload>();
        payload->data = data;
        payload->index = std::move(index);
        payload->morphIndex = std::move(morphIndex);
        payload->object = data->object;
        payload->hostRevision = data->hostRevision;
        payload->boneCount = static_cast<uint32_t>(data->bones.size());
        payload->morphCount = static_cast<uint32_t>(data->morphs.size());
        payload->ikCount = static_cast<uint32_t>(data->ik.size());
        payload->selectorCount = static_cast<uint32_t>(data->selectors.size());
        payload->flags = channels;
        payload->bytes = charge;

        std::lock_guard<std::mutex> lock(mutex_);
        // A capture admitted before Retire may finish, but it may not publish a
        // source after the client was retired. The active pin is released by
        // the caller below.
        if (client.retired) return MMS_E_NOT_READY;
        // Callback work may have released sources, so the quotas are rechecked
        // against the current table rather than the admission snapshot.
        if (client.handles >= kMaxHandlesPerClient || sources_.size() >= kMaxTotalHandles) return MMS_E_BUSY;
        if (next_ >= kHandleLimit) return MMS_E_BUSY;
        if (!captureId_) return MMS_E_BUSY;
        if (charge > kMaxClientBytes || client.bytes > kMaxClientBytes - charge) return MMS_E_MEMORY;
        if (charge > kMaxTotalBytes || totalBytes_ > kMaxTotalBytes - charge) return MMS_E_MEMORY;
        const MmsHandle handle = next_;
        const uint64_t captureId = captureId_;
        payload->captureId = captureId;
        // No counter or output is touched until the table node exists. A
        // throwing emplace leaves next_, captureId_ and *out unchanged.
        if (!sources_.emplace(handle, Entry{&client, payload}).second) return MMS_E_FAILED;
        next_ = handle + 1;
        captureId_ = captureId + 1;
        ++client.handles;
        client.bytes += charge;
        totalBytes_ += charge;
        // A worker can release the handle as soon as this lock is left. Drop
        // preparation references here so that last release settles its charge.
        payload.reset();
        data.reset();
        *out = handle;
        return MMS_OK;
    });

    // A rejected callback may still have supplied a candidate. Destroy it
    // before removing the admission pin, and outside mutex_ so host cleanup
    // can take time or reenter without blocking lease inspection. Successful
    // publication already cleared this reference under the publication lock.
    data.reset();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        acquiring_ = false;
        if (client.active) --client.active;
    }
    return result;
}

MmsResult EvaluationStore::Describe(Client& client, MmsHandle source, MmsEvaluationSourceInfoV1* out) {
    if (!out) return MMS_E_ARGUMENT;
    std::lock_guard<std::mutex> lock(mutex_);
    if (client.retired) return MMS_E_NOT_READY;
    const auto found = sources_.find(source);
    if (found == sources_.end() || found->second.owner != &client) return MMS_E_NOT_FOUND;
    const Payload& payload = *found->second.data;
    if (payload.kind != Payload::Kind::Channels || (payload.flags & ~kSampleChannels)) return MMS_E_UNSUPPORTED;
    MmsEvaluationSourceInfoV1 info{};
    info.h = Header<MmsEvaluationSourceInfoV1>();
    info.object = payload.object;
    info.captureId = payload.captureId;
    info.hostRevision = payload.hostRevision;
    info.retainedBytes = payload.bytes;
    info.boneCount = payload.boneCount;
    info.flags = payload.flags;
    info.morphCount = payload.morphCount;
    info.reserved = 0;
    info.ikCount = payload.ikCount;
    info.selectorCount = payload.selectorCount;
    *out = info;
    return MMS_OK;
}

MmsResult EvaluationStore::DescribeChannels(Client& client, MmsHandle source, MmsEvaluationSourceInfoV1* out) {
    return Describe(client, source, out);
}

MmsResult EvaluationStore::DescribeDisplay(Client& client, MmsHandle source, MmsEvaluationSourceInfoV1* out) {
    return Describe(client, source, out);
}

MmsResult EvaluationStore::ReadMotion(Client& client, MmsHandle source, MotionRecord kind,
    uint32_t first, uint32_t count, void* out) {
    if ((count && !out) || count > MMS_MOTION_MAX_KEYS_PER_READ) return MMS_E_ARGUMENT;
    std::lock_guard<std::mutex> lock(mutex_);
    if (client.retired) return MMS_E_NOT_READY;
    const auto found = sources_.find(source);
    if (found == sources_.end() || found->second.owner != &client) return MMS_E_NOT_FOUND;
    const auto& payload = *found->second.data;
    if (payload.kind != Payload::Kind::Channels || payload.flags != kEvaluationBoneMotion) return MMS_E_UNSUPPORTED;
    const auto& records = *payload.data->motion;
    switch (kind) {
    case MotionRecord::Info: {
        auto info = records.info;
        info.captureId = payload.captureId;
        info.object = payload.object;
        info.retainedBytes = payload.bytes;
        *static_cast<MmsBoneMotionInfoV1*>(out) = info;
        return MMS_OK;
    }
    case MotionRecord::Track:
        if (first >= records.tracks.size()) return MMS_E_NOT_FOUND;
        *static_cast<MmsBoneMotionTrackV1*>(out) = records.tracks[first];
        return MMS_OK;
    case MotionRecord::Keys:
        if (first > records.keys.size() || count > records.keys.size() - first) return MMS_E_ARGUMENT;
        if (count) std::copy_n(records.keys.data() + first, count, static_cast<MmsBoneMotionKeyV1*>(out));
        return MMS_OK;
    case MotionRecord::Ik:
        if (first >= records.ik.size()) return MMS_E_NOT_FOUND;
        *static_cast<MmsBoneMotionIkV1*>(out) = records.ik[first];
        return MMS_OK;
    }
    return MMS_E_ARGUMENT;
}

MmsResult EvaluationStore::ReadMorphMotion(Client& client, MmsHandle source, MotionRecord kind,
    uint32_t first, uint32_t count, void* out) {
    if ((count && !out) || count > MMS_MOTION_MAX_KEYS_PER_READ) return MMS_E_ARGUMENT;
    std::lock_guard<std::mutex> lock(mutex_);
    if (client.retired) return MMS_E_NOT_READY;
    const auto found = sources_.find(source);
    if (found == sources_.end() || found->second.owner != &client) return MMS_E_NOT_FOUND;
    const auto& payload = *found->second.data;
    if (payload.kind != Payload::Kind::Channels || payload.flags != kEvaluationMorphMotion) return MMS_E_UNSUPPORTED;
    const auto& records = *payload.data->morphMotion;
    switch (kind) {
    case MotionRecord::Info: {
        auto info = records.info;
        info.captureId = payload.captureId;
        info.object = payload.object;
        info.retainedBytes = payload.bytes;
        *static_cast<MmsMorphMotionInfoV1*>(out) = info;
        return MMS_OK;
    }
    case MotionRecord::Track:
        if (first >= records.tracks.size()) return MMS_E_NOT_FOUND;
        *static_cast<MmsMorphMotionTrackV1*>(out) = records.tracks[first];
        return MMS_OK;
    case MotionRecord::Keys:
        if (first > records.keys.size() || count > records.keys.size() - first) return MMS_E_ARGUMENT;
        if (count) std::copy_n(records.keys.data() + first, count, static_cast<MmsMorphMotionKeyV1*>(out));
        return MMS_OK;
    case MotionRecord::Ik:
        return MMS_E_ARGUMENT;
    }
    return MMS_E_ARGUMENT;
}

MmsResult EvaluationStore::ReadCameraMotion(Client& client, MmsHandle source, MotionRecord kind,
    uint32_t first, uint32_t count, void* out) {
    if ((count && !out) || count > MMS_MOTION_MAX_KEYS_PER_READ) return MMS_E_ARGUMENT;
    std::lock_guard<std::mutex> lock(mutex_);
    if (client.retired) return MMS_E_NOT_READY;
    const auto found = sources_.find(source);
    if (found == sources_.end() || found->second.owner != &client) return MMS_E_NOT_FOUND;
    const auto& payload = *found->second.data;
    if (payload.kind != Payload::Kind::Channels || payload.flags != kEvaluationCameraMotion) return MMS_E_UNSUPPORTED;
    const auto& records = *payload.data->cameraMotion;
    if (kind == MotionRecord::Info) {
        auto info = records.info;
        info.captureId = payload.captureId;
        info.retainedBytes = payload.bytes;
        *static_cast<MmsCameraMotionInfoV1*>(out) = info;
        return MMS_OK;
    }
    if (kind != MotionRecord::Keys || first > records.keys.size() || count > records.keys.size() - first)
        return MMS_E_ARGUMENT;
    if (count) std::copy_n(records.keys.data() + first, count, static_cast<MmsCameraMotionKeyV1*>(out));
    return MMS_OK;
}

MmsResult EvaluationStore::SampleCameraMotion(Client& client, MmsHandle source, MmsTime time, MmsCameraMotionSampleV1* out) {
    SignedCameraTime resolved{};
    if (!out || !ResolveCameraTime(time, resolved)) return MMS_E_ARGUMENT;
    std::lock_guard<std::mutex> lock(mutex_);
    if (client.retired) return MMS_E_NOT_READY;
    const auto found = sources_.find(source);
    if (found == sources_.end() || found->second.owner != &client) return MMS_E_NOT_FOUND;
    const auto& payload = *found->second.data;
    if (payload.kind != Payload::Kind::Channels || payload.flags != kEvaluationCameraMotion) return MMS_E_UNSUPPORTED;
    return SampleCameraKeys(*payload.data->cameraMotion, resolved, *out);
}

MmsResult EvaluationStore::ReadEnvironmentMotion(Client& client, MmsHandle source, MotionRecord kind,
    uint32_t track, uint32_t first, uint32_t count, void* out) {
    if ((count && !out) || count > MMS_MOTION_MAX_KEYS_PER_READ || track > MMS_ENVIRONMENT_GRAVITY)
        return MMS_E_ARGUMENT;
    std::lock_guard<std::mutex> lock(mutex_);
    if (client.retired) return MMS_E_NOT_READY;
    const auto found = sources_.find(source);
    if (found == sources_.end() || found->second.owner != &client) return MMS_E_NOT_FOUND;
    const auto& payload = *found->second.data;
    if (payload.kind != Payload::Kind::Channels || payload.flags != kEvaluationEnvironmentMotion)
        return MMS_E_UNSUPPORTED;
    const auto& records = *payload.data->environmentMotion;
    if (kind == MotionRecord::Info) {
        auto info = records.info;
        info.h = Header<MmsEnvironmentMotionInfoV1>();
        info.captureId = payload.captureId;
        info.retainedBytes = payload.bytes;
        for (size_t i = 0; i < records.keys.size(); ++i) info.keyCounts[i] = static_cast<uint32_t>(records.keys[i].size());
        *static_cast<MmsEnvironmentMotionInfoV1*>(out) = info;
        return MMS_OK;
    }
    if (kind == MotionRecord::EnvironmentTail) {
        *static_cast<MmsEnvironmentTailInfoV1*>(out) = records.tails[track];
        return MMS_OK;
    }
    const auto& keys = records.keys[track];
    if (first > keys.size() || count > keys.size() - first) return MMS_E_ARGUMENT;
    if (count) std::copy_n(keys.begin() + first, count, static_cast<MmsEnvironmentMotionKeyV1*>(out));
    return MMS_OK;
}

MmsResult EvaluationStore::SampleEnvironmentMotion(Client& client, MmsHandle source, MmsTime time, uint32_t flags,
    MmsEnvironmentMotionSampleV1* out) {
    EvaluationTime resolved;
    if (!out || (flags & ~MMS_ENVIRONMENT_INTERPOLATE_ADJACENT_SHADOW) ||
        !EvaluationTime::FromSignedSeconds(time.numerator, time.denominator, resolved)) return MMS_E_ARGUMENT;
    std::shared_ptr<const Payload> payload;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (client.retired) return MMS_E_NOT_READY;
        const auto found = sources_.find(source);
        if (found == sources_.end() || found->second.owner != &client) return MMS_E_NOT_FOUND;
        const auto& candidate = found->second.data;
        if (candidate->kind != Payload::Kind::Channels || candidate->flags != kEvaluationEnvironmentMotion)
            return MMS_E_UNSUPPORTED;
        payload = candidate;
        ++client.active;
    }
    MmsEnvironmentMotionSampleV1 value{};
    const auto result = Gateway([&]() -> MmsResult {
        const auto& records = *payload->data->environmentMotion;
        if (const auto status = records.sample(records.keys, resolved, flags, value); status != MMS_OK) return status;
        if (!ValidEnvironment(value.light) || !ValidEnvironment(value.shadow) || !ValidEnvironment(value.gravity))
            return MMS_E_FAILED;
        value.h = Header<MmsEnvironmentMotionSampleV1>();
        *out = value;
        return MMS_OK;
    });
    FinishMeshRead(payload, client, 0);
    return result;
}

MmsResult EvaluationStore::ReadAccessoryMotion(Client& client, MmsHandle source, MotionRecord kind,
    uint32_t first, uint32_t count, void* out) {
    if ((count && !out) || count > MMS_MOTION_MAX_KEYS_PER_READ) return MMS_E_ARGUMENT;
    std::lock_guard<std::mutex> lock(mutex_);
    if (client.retired) return MMS_E_NOT_READY;
    const auto found = sources_.find(source);
    if (found == sources_.end() || found->second.owner != &client) return MMS_E_NOT_FOUND;
    const auto& payload = *found->second.data;
    if (payload.kind != Payload::Kind::Channels || payload.flags != kEvaluationAccessoryMotion)
        return MMS_E_UNSUPPORTED;
    const auto& records = *payload.data->accessoryMotion;
    if (kind == MotionRecord::Info) {
        auto info = records.info;
        info.captureId = payload.captureId;
        info.retainedBytes = payload.bytes;
        *static_cast<MmsAccessoryMotionSourceInfoV1*>(out) = info;
        return MMS_OK;
    }
    if (kind == MotionRecord::AccessoryTail) {
        *static_cast<MmsAccessoryTailInfoV1*>(out) = records.tail;
        return MMS_OK;
    }
    if (first > records.keys.size() || count > records.keys.size() - first) return MMS_E_ARGUMENT;
    if (count) std::copy_n(records.keys.data() + first, count, static_cast<MmsAccessoryMotionKeyV1*>(out));
    return MMS_OK;
}

MmsResult EvaluationStore::SampleAccessoryMotion(Client& client, MmsHandle source, MmsTime time,
    MmsAccessoryMotionPoseV1* out) {
    EvaluationTime resolved;
    if (!out || !EvaluationTime::FromSignedSeconds(time.numerator, time.denominator, resolved)) return MMS_E_ARGUMENT;
    std::shared_ptr<const Payload> payload;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (client.retired) return MMS_E_NOT_READY;
        const auto found = sources_.find(source);
        if (found == sources_.end() || found->second.owner != &client) return MMS_E_NOT_FOUND;
        const auto& candidate = found->second.data;
        if (candidate->kind != Payload::Kind::Channels || candidate->flags != kEvaluationAccessoryMotion)
            return MMS_E_UNSUPPORTED;
        payload = candidate;
        ++client.active;
    }
    const auto result = Gateway([&]() -> MmsResult {
        MmsAccessoryMotionPoseV1 value{};
        const auto status = payload->data->accessoryMotion->sample(resolved, value, nullptr);
        if (status != MMS_OK) return status;
        if (!ValidAccessoryPose(value)) return MMS_E_FAILED;
        *out = value;
        return MMS_OK;
    });
    FinishMeshRead(payload, client, 0);
    return result;
}

// Caller holds mutex_. Scope and time are checked even for an unbound object
// when the caller supplies a frame.
MmsResult EvaluationStore::MatchTransformFrame(Client& client, MmsHandle frame, MmsTime normalized,
    const Payload& source, uint64_t generation, uint64_t revision, std::shared_ptr<const Payload>& matched) {
    const auto found = sources_.find(frame);
    if (found == sources_.end() || found->second.owner != &client) return MMS_E_NOT_FOUND;
    const auto& candidate = found->second.data;
    if (candidate->kind != Payload::Kind::SceneFrame) return MMS_E_UNSUPPORTED;
    if (candidate->time.numerator != normalized.numerator || candidate->time.denominator != normalized.denominator)
        return MMS_E_ARGUMENT;
    if (candidate->sceneGeneration != generation || candidate->sceneRevision != revision ||
        candidate->hostRevision != source.hostRevision) return MMS_E_STALE;
    matched = candidate;
    return MMS_OK;
}

MmsResult EvaluationStore::AccessoryPlacement(const Payload& motion, const Payload* evaluated,
    const EvaluationTime& time, MmsAccessoryTransformV1& value) {
    std::array<float, 3> rest{};
    if (auto status = motion.data->accessoryMotion->sample(time, value.local, &rest)) return status;
    if (!ValidAccessoryPose(value.local)) return MMS_E_FAILED;
    if (value.local.parentKind == MMS_ACCESSORY_MOTION_PARENT_UNRESOLVED) return MMS_E_NOT_FOUND;
    value.h = Header<MmsAccessoryTransformV1>();
    if (value.local.parentKind == MMS_ACCESSORY_MOTION_PARENT_NONE)
        return BuildAccessoryWorldMatrix(value.local, nullptr, nullptr, value.localToWorld);
    if (!evaluated) return MMS_E_NOT_READY;
    uint32_t modelIndex = 0, boneIndex = 0;
    const auto& frameData = *evaluated->sceneFrame;
    if (!FindTransformBone(*frameData.models, value.local.parentModel, value.local.parentBone, modelIndex, boneIndex))
        return MMS_E_NOT_FOUND;
    MmsEvaluationScenePoseV1 parent{};
    if (auto status = frameData.sample(modelIndex, boneIndex, parent)) return status;
    if (parent.reserved) return MMS_E_FAILED;
    return BuildAccessoryWorldMatrix(value.local, parent.rigid, rest.data(), value.localToWorld);
}

MmsResult EvaluationStore::SampleAccessoryTransform(Client& client, MmsHandle accessory, MmsHandle frame,
    MmsTime time, MmsAccessoryTransformV1* out) {
    EvaluationTime resolved;
    if (!out || !EvaluationTime::FromSignedSeconds(time.numerator, time.denominator, resolved)) return MMS_E_ARGUMENT;
    std::shared_ptr<const Payload> motion, evaluated;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (client.retired) return MMS_E_NOT_READY;
        const auto found = sources_.find(accessory);
        if (found == sources_.end() || found->second.owner != &client) return MMS_E_NOT_FOUND;
        const auto& source = found->second.data;
        if (source->kind != Payload::Kind::Channels || source->flags != kEvaluationAccessoryMotion)
            return MMS_E_UNSUPPORTED;
        const auto& info = source->data->accessoryMotion->info;
        if (frame) {
            const auto status = MatchTransformFrame(client, frame, Normalize(time), *source, info.sceneGeneration,
                info.sceneRevision, evaluated);
            if (status != MMS_OK) return status;
            ++client.active;
        }
        motion = source;
        ++client.active;
    }
    MmsAccessoryTransformV1 value{};
    const auto result = Gateway([&] { return AccessoryPlacement(*motion, evaluated.get(), resolved, value); });
    if (result == MMS_OK) *out = value;
    if (evaluated) FinishMeshRead(evaluated, client, 0);
    FinishMeshRead(motion, client, 0);
    return result;
}

MmsResult EvaluationStore::SampleAccessoryMesh(Client& client, const MmsAccessoryMeshSampleQueryV1* query,
    MmsHandle* out) {
    if (!out || !Valid(query)) return MMS_E_ARGUMENT;
    const auto request = *query;
    EvaluationTime time;
    if (request.maxRetainedBytes > kMaxSourceBytes ||
        !EvaluationTime::FromSignedSeconds(request.time.numerator, request.time.denominator, time)) return MMS_E_ARGUMENT;
    const auto canonical = Normalize(request.time);
    const uint64_t bound = request.maxRetainedBytes ? request.maxRetainedBytes : kMaxSourceBytes;
    const uint64_t overhead = sizeof(Payload) + sizeof(AccessoryMeshFrameData) + 2 * kIndexNodeBytes;
    if (bound < overhead) return MMS_E_MEMORY;
    const uint64_t workspace = bound * 2;
    std::shared_ptr<const Payload> source, scene;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (client.retired) return MMS_E_NOT_READY;
        const auto found = sources_.find(request.source);
        if (found == sources_.end() || found->second.owner != &client) return MMS_E_NOT_FOUND;
        const auto& value = found->second.data;
        if (value->kind != Payload::Kind::Channels || !value->data->sampleAccessoryMesh) return MMS_E_UNSUPPORTED;
        if (client.handles >= kMaxHandlesPerClient || sources_.size() >= kMaxTotalHandles || next_ >= kHandleLimit)
            return MMS_E_BUSY;
        if (client.workspaceBytes > kMaxClientWorkspaceBytes - workspace ||
            totalWorkspaceBytes_ > kMaxTotalWorkspaceBytes - workspace) return MMS_E_MEMORY;
        if (request.sceneFrame) {
            const auto& info = value->data->accessoryMotion->info;
            if (auto status = MatchTransformFrame(client, request.sceneFrame, canonical, *value,
                info.sceneGeneration, info.sceneRevision, scene)) return status;
            ++client.active;
        }
        source = value;
        ++client.active;
        client.workspaceBytes += workspace;
        totalWorkspaceBytes_ += workspace;
    }
    const auto result = Gateway([&]() -> MmsResult {
        auto data = std::make_shared<AccessoryMeshFrameData>();
        auto& info = data->info;
        if (auto status = AccessoryPlacement(*source, scene.get(), time, info.placement)) return status;
        const double seconds = double(canonical.numerator) / double(canonical.denominator);
        if (auto status = source->data->sampleAccessoryMesh(seconds, info.placement.localToWorld, bound - overhead, *data))
            return status;
        uint64_t charge = overhead;
        if (!AddBytes(charge, data->vertices.capacity(), sizeof(MmsEvaluationMeshVertexV1)) ||
            !AddBytes(charge, data->indices.capacity(), sizeof(uint32_t)) ||
            !AddBytes(charge, data->materials.capacity(), sizeof(MmsEvaluationMeshMaterialV1)) || charge > bound)
            return MMS_E_MEMORY;
        info.h = Header<MmsAccessoryMeshFrameInfoV1>();
        info.object = source->object;
        info.time = canonical;
        info.vertexCount = static_cast<uint32_t>(data->vertices.size());
        info.indexCount = static_cast<uint32_t>(data->indices.size());
        info.materialCount = static_cast<uint32_t>(data->materials.size());
        info.flags = info.placement.local.visible && info.indexCount ? MMS_ACCESSORY_MESH_VISIBLE : 0;
        auto payload = std::make_shared<Payload>();
        payload->kind = Payload::Kind::AccessoryMeshFrame;
        payload->accessoryFrame = std::move(data);
        payload->bytes = charge;
        std::lock_guard<std::mutex> lock(mutex_);
        if (client.retired) return MMS_E_NOT_READY;
        if (client.handles >= kMaxHandlesPerClient || sources_.size() >= kMaxTotalHandles || next_ >= kHandleLimit)
            return MMS_E_BUSY;
        if (charge > kMaxClientBytes || client.bytes > kMaxClientBytes - charge ||
            charge > kMaxTotalBytes || totalBytes_ > kMaxTotalBytes - charge) return MMS_E_MEMORY;
        const auto handle = next_;
        if (!sources_.emplace(handle, Entry{&client, payload}).second) return MMS_E_FAILED;
        payload.reset();
        ++next_;
        ++client.handles;
        client.bytes += charge;
        totalBytes_ += charge;
        *out = handle;
        return MMS_OK;
    });
    if (scene) FinishMeshRead(scene, client, 0);
    FinishMeshRead(source, client, workspace);
    return result;
}

MmsResult EvaluationStore::DescribeAccessoryMeshFrame(Client& client, MmsHandle handle, MmsAccessoryMeshFrameInfoV1* out) {
    if (!out) return MMS_E_ARGUMENT;
    std::lock_guard<std::mutex> lock(mutex_);
    if (client.retired) return MMS_E_NOT_READY;
    const auto found = sources_.find(handle);
    if (found == sources_.end() || found->second.owner != &client) return MMS_E_NOT_FOUND;
    const auto& payload = *found->second.data;
    if (payload.kind != Payload::Kind::AccessoryMeshFrame) return MMS_E_UNSUPPORTED;
    *out = payload.accessoryFrame->info;
    return MMS_OK;
}

MmsResult EvaluationStore::SampleCameraTransform(Client& client, MmsHandle camera, MmsHandle frame,
    MmsTime time, MmsCameraTransformV1* out) {
    SignedCameraTime resolved{};
    if (!out || !ResolveCameraTime(time, resolved)) return MMS_E_ARGUMENT;
    const auto normalized = Normalize(time);
    std::shared_ptr<const Payload> evaluated;
    uint32_t modelIndex = 0, boneIndex = 0;
    MmsCameraTransformV1 value{};
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (client.retired) return MMS_E_NOT_READY;
        const auto found = sources_.find(camera);
        if (found == sources_.end() || found->second.owner != &client) return MMS_E_NOT_FOUND;
        const auto& payload = *found->second.data;
        if (payload.kind != Payload::Kind::Channels || payload.flags != kEvaluationCameraMotion) return MMS_E_UNSUPPORTED;
        const auto& motion = *payload.data->cameraMotion;
        if (const auto result = SampleCameraKeys(motion, resolved, value.local); result != MMS_OK) return result;
        if (value.local.parentKind == MMS_CAMERA_MOTION_PARENT_UNRESOLVED) return MMS_E_NOT_FOUND;
        const bool bound = value.local.parentKind == MMS_CAMERA_MOTION_PARENT_BONE;
        if (!frame && bound) return time.numerator < 0 ? MMS_E_UNSUPPORTED : MMS_E_NOT_READY;
        if (frame) {
            std::shared_ptr<const Payload> candidate;
            const auto status = MatchTransformFrame(client, frame, normalized, payload, motion.info.sceneGeneration,
                motion.info.sceneRevision, candidate);
            if (status != MMS_OK) return status;
            if (bound) {
                if (!FindTransformBone(*candidate->sceneFrame->models, value.local.parentModel, value.local.parentBone,
                    modelIndex, boneIndex)) return MMS_E_NOT_FOUND;
                evaluated = std::move(candidate);
                ++client.active;
            }
        }
        if (!bound) {
            const auto result = BuildCameraTransform(value, nullptr);
            if (result == MMS_OK) *out = value;
            return result;
        }
    }
    const auto result = Gateway([&]() -> MmsResult {
        MmsEvaluationScenePoseV1 parent{};
        if (const auto status = evaluated->sceneFrame->sample(modelIndex, boneIndex, parent); status != MMS_OK)
            return status;
        if (parent.reserved) return MMS_E_FAILED;
        return BuildCameraTransform(value, &parent);
    });
    if (result == MMS_OK) *out = value;
    FinishMeshRead(evaluated, client, 0);
    return result;
}

MmsResult EvaluationStore::BoneAt(Client& client, MmsHandle source, uint32_t index, MmsEvaluationBoneV1* out) {
    if (!out) return MMS_E_ARGUMENT;
    std::lock_guard<std::mutex> lock(mutex_);
    if (client.retired) return MMS_E_NOT_READY;
    const auto found = sources_.find(source);
    if (found == sources_.end() || found->second.owner != &client) return MMS_E_NOT_FOUND;
    const Payload& payload = *found->second.data;
    if (payload.kind != Payload::Kind::Channels) return MMS_E_UNSUPPORTED;
    if (!(payload.flags & MMS_EVALUATION_CAP_BONE_CHANNELS)) return MMS_E_UNSUPPORTED;
    if (index >= payload.boneCount) return MMS_E_NOT_FOUND;
    MmsEvaluationBoneV1 bone = payload.data->bones[index];
    bone.h = Header<MmsEvaluationBoneV1>();
    bone.reserved = 0;
    *out = bone;
    return MMS_OK;
}

MmsResult EvaluationStore::MorphAt(Client& client, MmsHandle source, uint32_t index, MmsEvaluationMorphV1* out) {
    if (!out) return MMS_E_ARGUMENT;
    std::lock_guard<std::mutex> lock(mutex_);
    if (client.retired) return MMS_E_NOT_READY;
    const auto found = sources_.find(source);
    if (found == sources_.end() || found->second.owner != &client) return MMS_E_NOT_FOUND;
    const Payload& payload = *found->second.data;
    if (payload.kind != Payload::Kind::Channels) return MMS_E_UNSUPPORTED;
    if (!(payload.flags & MMS_EVALUATION_CAP_MORPH_WEIGHTS)) return MMS_E_UNSUPPORTED;
    if (index >= payload.morphCount) return MMS_E_NOT_FOUND;
    MmsEvaluationMorphV1 morph = payload.data->morphs[index];
    morph.h = Header<MmsEvaluationMorphV1>();
    *out = morph;
    return MMS_OK;
}

MmsResult EvaluationStore::IkAt(Client& client, MmsHandle source, uint32_t index, MmsEvaluationIkV1* out) {
    if (!out) return MMS_E_ARGUMENT;
    std::lock_guard<std::mutex> lock(mutex_);
    if (client.retired) return MMS_E_NOT_READY;
    const auto found = sources_.find(source);
    if (found == sources_.end() || found->second.owner != &client) return MMS_E_NOT_FOUND;
    const Payload& payload = *found->second.data;
    if (payload.kind != Payload::Kind::Channels) return MMS_E_UNSUPPORTED;
    if (!(payload.flags & MMS_EVALUATION_CAP_DISPLAY)) return MMS_E_UNSUPPORTED;
    if (index >= payload.ikCount) return MMS_E_NOT_FOUND;
    MmsEvaluationIkV1 ik = payload.data->ik[index];
    ik.h = Header<MmsEvaluationIkV1>();
    *out = ik;
    return MMS_OK;
}

MmsResult EvaluationStore::SelectorAt(Client& client, MmsHandle source, uint32_t index, MmsEvaluationSelectorV1* out) {
    if (!out) return MMS_E_ARGUMENT;
    std::lock_guard<std::mutex> lock(mutex_);
    if (client.retired) return MMS_E_NOT_READY;
    const auto found = sources_.find(source);
    if (found == sources_.end() || found->second.owner != &client) return MMS_E_NOT_FOUND;
    const Payload& payload = *found->second.data;
    if (payload.kind != Payload::Kind::Channels) return MMS_E_UNSUPPORTED;
    if (!(payload.flags & MMS_EVALUATION_CAP_DISPLAY)) return MMS_E_UNSUPPORTED;
    if (index >= payload.selectorCount) return MMS_E_NOT_FOUND;
    MmsEvaluationSelectorV1 selector = payload.data->selectors[index];
    selector.h = Header<MmsEvaluationSelectorV1>();
    selector.reserved = 0;
    *out = selector;
    return MMS_OK;
}

MmsResult EvaluationStore::Sample(Client& client, MmsHandle source, MmsId bone, MmsTime time, MmsBoneChannelsV1* out) {
    if (!out) return MMS_E_ARGUMENT;
    double frame = 0;
    if (!FrameTime(time, frame)) return MMS_E_ARGUMENT;

    std::shared_ptr<const Payload> payload;
    uint32_t index = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (client.retired) return MMS_E_NOT_READY;
        const auto found = sources_.find(source);
        if (found == sources_.end() || found->second.owner != &client) return MMS_E_NOT_FOUND;
        const auto& candidate = found->second.data;
        if (candidate->kind != Payload::Kind::Channels) return MMS_E_UNSUPPORTED;
        if (!(candidate->flags & MMS_EVALUATION_CAP_BONE_CHANNELS)) return MMS_E_UNSUPPORTED;
        const auto located = candidate->index.find(bone);
        if (located == candidate->index.end()) return MMS_E_NOT_FOUND;
        index = located->second;
        // Only a registered local channel may reach the host callback.
        if (!(candidate->data->bones[index].flags & MMS_EVALUATION_BONE_LOCAL)) return MMS_E_UNSUPPORTED;
        // The copy and the pin are registered together, so Release cannot free
        // the payload between lookup and the first callback instruction.
        payload = candidate;
        ++client.active;
    }

    MmsBoneChannelsV1 value{};
    const MmsResult result = Gateway([&]() -> MmsResult {
        // The host writes into a private local record. Nothing reaches the
        // caller until every produced field has been validated.
        MmsBoneChannelsV1 produced{};
        const MmsResult sampled = payload->data->sample(index, frame, produced);
        if (sampled != MMS_OK) return sampled;
        for (float channel : produced.position) if (!std::isfinite(channel)) return MMS_E_FAILED;
        for (float channel : produced.rotation) if (!std::isfinite(channel)) return MMS_E_FAILED;
        for (float channel : produced.scale) if (!std::isfinite(channel)) return MMS_E_FAILED;
        if (produced.flags & ~static_cast<uint32_t>(MMS_EVALUATION_PHYSICS_DISABLED)) return MMS_E_FAILED;
        if (produced.reserved) return MMS_E_FAILED;
        MmsBoneChannelsV1 published = produced;
        published.h = Header<MmsBoneChannelsV1>();
        published.reserved = 0;
        value = published;
        return MMS_OK;
    });

    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (result == MMS_OK) *out = value;
    }
    FinishMeshRead(payload,client,0);
    return result;
}

MmsResult EvaluationStore::SampleMorph(Client& client, MmsHandle source, MmsId morph, MmsTime time, MmsMorphWeightV1* out) {
    if (!out) return MMS_E_ARGUMENT;
    double frame = 0;
    if (!FrameTime(time, frame)) return MMS_E_ARGUMENT;

    std::shared_ptr<const Payload> payload;
    uint32_t index = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (client.retired) return MMS_E_NOT_READY;
        const auto found = sources_.find(source);
        if (found == sources_.end() || found->second.owner != &client) return MMS_E_NOT_FOUND;
        const auto& candidate = found->second.data;
        if (candidate->kind != Payload::Kind::Channels) return MMS_E_UNSUPPORTED;
        if (!(candidate->flags & MMS_EVALUATION_CAP_MORPH_WEIGHTS)) return MMS_E_UNSUPPORTED;
        const auto located = candidate->morphIndex.find(morph);
        if (located == candidate->morphIndex.end()) return MMS_E_NOT_FOUND;
        index = located->second;
        // The copy and the pin are registered together, so Release cannot free
        // the payload between lookup and the first callback instruction.
        payload = candidate;
        ++client.active;
    }

    MmsMorphWeightV1 value{};
    const MmsResult result = Gateway([&]() -> MmsResult {
        // The host writes into a private local record. Nothing reaches the
        // caller until every produced field has been validated. The weight is
        // a registered direct value, so it is published without clamping.
        MmsMorphWeightV1 produced{};
        const MmsResult sampled = payload->data->sampleMorph(index, frame, produced);
        if (sampled != MMS_OK) return sampled;
        if (!std::isfinite(produced.value)) return MMS_E_FAILED;
        if (produced.reserved) return MMS_E_FAILED;
        MmsMorphWeightV1 published = produced;
        published.h = Header<MmsMorphWeightV1>();
        published.reserved = 0;
        value = published;
        return MMS_OK;
    });

    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (result == MMS_OK) *out = value;
    }
    FinishMeshRead(payload,client,0);
    return result;
}

MmsResult EvaluationStore::SampleVisibility(Client& client, MmsHandle source, MmsTime time, MmsDisplayStateV1* out) {
    return ReadDisplay(client, source, kDisplayVisibility, 0, time, out);
}

MmsResult EvaluationStore::SampleIk(Client& client, MmsHandle source, uint32_t index, MmsTime time, MmsIkStateV1* out) {
    return ReadDisplay(client, source, kDisplayIk, index, time, out);
}

MmsResult EvaluationStore::SampleParent(Client& client, MmsHandle source, uint32_t index, MmsTime time, MmsParentSelectionV1* out) {
    return ReadDisplay(client, source, kDisplayParent, index, time, out);
}

MmsResult EvaluationStore::SampleParentState(Client& client, MmsHandle source, uint32_t index, MmsTime time, MmsParentStateV1* out) {
    return ReadDisplay(client, source, kDisplayParentState, index, time, out);
}

MmsResult EvaluationStore::ReadDisplay(Client& client, MmsHandle source, uint32_t kind, uint32_t index,
    MmsTime time, void* out) {
    if (!out || kind > kDisplayParentState) return MMS_E_ARGUMENT;
    double frame = 0;
    if (!DisplayFrame(time, frame)) return MMS_E_ARGUMENT;

    std::shared_ptr<const Payload> payload;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (client.retired) return MMS_E_NOT_READY;
        const auto found = sources_.find(source);
        if (found == sources_.end() || found->second.owner != &client) return MMS_E_NOT_FOUND;
        const auto& candidate = found->second.data;
        if (candidate->kind != Payload::Kind::Channels) return MMS_E_UNSUPPORTED;
        if (!(candidate->flags & MMS_EVALUATION_CAP_DISPLAY)) return MMS_E_UNSUPPORTED;
        // Visibility is one source-wide record; IK and parent selections resolve
        // by index inside the same frozen capture. Both parent kinds share the
        // selector table, so one index check covers them.
        if (kind == kDisplayIk && index >= candidate->ikCount) return MMS_E_NOT_FOUND;
        if ((kind == kDisplayParent || kind == kDisplayParentState) && index >= candidate->selectorCount) {
            return MMS_E_NOT_FOUND;
        }
        // The copy and the pin are registered together, so Release cannot free
        // the payload between lookup and the first callback instruction.
        payload = candidate;
        ++client.active;
    }

    MmsDisplayStateV1 visibility{};
    MmsIkStateV1 ikState{};
    MmsParentSelectionV1 parentSelection{};
    MmsParentStateV1 parentState{};
    const MmsResult result = Gateway([&]() -> MmsResult {
        if (kind == kDisplayVisibility) {
            // The host writes into a private local record. Nothing reaches the
            // caller until every produced field has been validated.
            MmsDisplayStateV1 produced{};
            const MmsResult sampled = payload->data->sampleVisibility(frame, produced);
            if (sampled != MMS_OK) return sampled;
            if (produced.visible > 255 || produced.reserved) return MMS_E_FAILED;
            produced.h = Header<MmsDisplayStateV1>();
            produced.reserved = 0;
            visibility = produced;
            return MMS_OK;
        }
        if (kind == kDisplayIk) {
            MmsIkStateV1 produced{};
            const MmsResult sampled = payload->data->sampleIk(index, frame, produced);
            if (sampled != MMS_OK) return sampled;
            if (produced.enabled > 255 || produced.reserved) return MMS_E_FAILED;
            produced.h = Header<MmsIkStateV1>();
            produced.reserved = 0;
            ikState = produced;
            return MMS_OK;
        }
        // Both parent versions sample one canonical record, so kind, window and
        // identity rules are validated once before either output is written.
        MmsParentStateV1 canonical{};
        const MmsResult sampled = CanonicalParent(*payload->data, index, frame, canonical);
        if (sampled != MMS_OK) return sampled;
        if (!ValidParentState(canonical, frame)) return MMS_E_FAILED;
        if (kind == kDisplayParentState) {
            canonical.h = Header<MmsParentStateV1>();
            canonical.reserved = 0;
            parentState = canonical;
            return MMS_OK;
        }
        // The 1.2 record cannot express ground, so it refuses the state instead
        // of collapsing it into ACTIVE or an inherited parent. The caller
        // output stays untouched and the shared cleanup still runs.
        if (canonical.kind == MMS_EVALUATION_PARENT_GROUND) return MMS_E_UNSUPPORTED;
        MmsParentSelectionV1 produced{};
        produced.windowStart = canonical.windowStart;
        produced.windowEnd = canonical.windowEnd;
        if (canonical.kind == MMS_EVALUATION_PARENT_MODEL) {
            produced.target = canonical.target;
            produced.bone = canonical.bone;
            produced.flags = MMS_EVALUATION_PARENT_ACTIVE;
        }
        produced.h = Header<MmsParentSelectionV1>();
        produced.reserved = 0;
        parentSelection = produced;
        return MMS_OK;
    });

    {
        std::lock_guard<std::mutex> lock(mutex_);
        // The caller-owned output is written only after the whole record passed
        // validation, so a rejection leaves it untouched.
        if (result == MMS_OK) {
            if (kind == kDisplayVisibility) *static_cast<MmsDisplayStateV1*>(out) = visibility;
            else if (kind == kDisplayIk) *static_cast<MmsIkStateV1*>(out) = ikState;
            else if (kind == kDisplayParentState) *static_cast<MmsParentStateV1*>(out) = parentState;
            else *static_cast<MmsParentSelectionV1*>(out) = parentSelection;
        }
    }
    FinishMeshRead(payload,client,0);
    return result;
}

MmsResult EvaluationStore::SceneCapabilities(Client& client, MmsEvaluationSceneCapsV1* out) {
    if (!out) return MMS_E_ARGUMENT;
    std::lock_guard<std::mutex> lock(mutex_);
    if (client.retired) return MMS_E_NOT_READY;
    MmsEvaluationSceneCapsV1 caps{};
    caps.h = Header<MmsEvaluationSceneCapsV1>();
    caps.maxSourceBytes = caps.maxFrameBytes = kMaxSourceBytes;
    caps.maxClientBytes = kMaxClientBytes;
    caps.maxTotalBytes = kMaxTotalBytes;
    caps.maxWorkspaceBytes = kMaxWorkspaceBytes;
    caps.maxClientWorkspaceBytes = kMaxClientWorkspaceBytes;
    caps.maxTotalWorkspaceBytes = kMaxTotalWorkspaceBytes;
    caps.flags = captureScene_ ? MMS_EVALUATION_SCENE_SKELETON : 0;
    *out = caps;
    return MMS_OK;
}

MmsResult EvaluationStore::MeshCapabilities(Client& client, MmsEvaluationMeshCapsV1* out) {
    if (!out) return MMS_E_ARGUMENT;
    std::lock_guard<std::mutex> lock(mutex_);
    if (client.retired) return MMS_E_NOT_READY;
    MmsEvaluationMeshCapsV1 value{}; value.h = Header<MmsEvaluationMeshCapsV1>();
    value.flags = captureMeshScene_ ? MMS_EVALUATION_MESH_TOPOLOGY | MMS_EVALUATION_MESH_CPU_VERTICES : 0;
    value.maxItemsPerRead = kMaxMeshBatch; *out = value; return MMS_OK;
}

MmsResult EvaluationStore::MaterialCapabilities(Client& client, MmsEvaluationMaterialCapsV1* out) {
    if(!out)return MMS_E_ARGUMENT;
    std::lock_guard<std::mutex> lock(mutex_);if(client.retired)return MMS_E_NOT_READY;
    MmsEvaluationMaterialCapsV1 value{};value.h=Header<MmsEvaluationMaterialCapsV1>();
    value.flags=captureMaterialScene_ ? MMS_EVALUATION_MATERIAL_CAP_CPU_VALUES|MMS_EVALUATION_MATERIAL_CAP_PMD|MMS_EVALUATION_MATERIAL_CAP_PMX : 0;
    value.maxItemsPerRead=kMaxMeshBatch;*out=value;return MMS_OK;
}

MmsResult EvaluationStore::ReferenceCapabilities(Client& client, MmsEvaluationReferenceCapsV1* out) {
    if(!out)return MMS_E_ARGUMENT; std::lock_guard<std::mutex> lock(mutex_);
    if(client.retired)return MMS_E_NOT_READY;
    MmsEvaluationReferenceCapsV1 value{}; value.h=Header<MmsEvaluationReferenceCapsV1>();
    value.flags=captureReferenceScene_ ? MMS_EVALUATION_REFERENCE_CAP_RUNTIME_FIELDS : 0; *out=value; return MMS_OK;
}

MmsResult EvaluationStore::ReadReference(Client& client,MmsHandle handle,uint32_t model,uint32_t index,void* out,bool table) {
    if(!out)return MMS_E_ARGUMENT;
    std::shared_ptr<const Payload> payload;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if(client.retired)return MMS_E_NOT_READY;
        const auto found=sources_.find(handle);
        if(found==sources_.end()||found->second.owner!=&client)return MMS_E_NOT_FOUND;
        const auto& p=found->second.data;
        if(p->kind!=Payload::Kind::SceneSource || !p->sceneSource->references || !p->sceneSource->toonTable || !p->sceneSource->materialIds)return MMS_E_UNSUPPORTED;
        if(model>=p->sceneSource->models->size() || model>=p->sceneSource->materialIds->size())return MMS_E_NOT_FOUND;
        if(!table && index>=(*p->sceneSource->materialIds)[model].size())return MMS_E_NOT_FOUND;
        payload=p; ++client.active;
    }
    const auto result=Gateway([&]()->MmsResult {
        const auto terminated=[](const auto& array){return std::find(std::begin(array),std::end(array),uint16_t(0))!=std::end(array);};
        if(table) {
            MmsEvaluationToonTableV1 value{};auto status=payload->sceneSource->toonTable(model,value);
            if(status!=MMS_OK)return status; if(!terminated(value.modelDirectory))return MMS_E_FAILED;
            value.h=Header<MmsEvaluationToonTableV1>(); *static_cast<MmsEvaluationToonTableV1*>(out)=value; return MMS_OK;
        }
        MmsEvaluationMaterialReferencesV1 value{};auto status=payload->sceneSource->references(model,index,value);
        if(status!=MMS_OK)return status;
        if(value.reserved || !terminated(value.texturePath)||!terminated(value.spherePath)||!terminated(value.toonPath) ||
            (value.flags!=MMS_EVALUATION_MATERIAL_FORMAT_PMD && value.flags!=MMS_EVALUATION_MATERIAL_FORMAT_PMX))return MMS_E_FAILED;
        value.h=Header<MmsEvaluationMaterialReferencesV1>();value.index=index;value.material=(*payload->sceneSource->materialIds)[model][index];
        *static_cast<MmsEvaluationMaterialReferencesV1*>(out)=value;return MMS_OK;
    });
    FinishMeshRead(payload,client,0);return result;
}

MmsResult EvaluationStore::MaterialAt(Client& client,MmsHandle source,uint32_t model,uint32_t index,MmsEvaluationMaterialIdV1* out) {
    if(!out)return MMS_E_ARGUMENT;
    std::lock_guard<std::mutex> lock(mutex_);if(client.retired)return MMS_E_NOT_READY;
    const auto found=sources_.find(source);
    if(found==sources_.end()||found->second.owner!=&client)return MMS_E_NOT_FOUND;
    const auto& payload=*found->second.data;
    if(payload.kind!=Payload::Kind::SceneSource || !payload.sceneSource->materialIds)return MMS_E_UNSUPPORTED;
    const auto& materials=*payload.sceneSource->materialIds;
    if(model>=materials.size()||index>=materials[model].size())return MMS_E_NOT_FOUND;
    MmsEvaluationMaterialIdV1 value{};value.h=Header<MmsEvaluationMaterialIdV1>();value.material=materials[model][index];value.index=index;
    *out=value;return MMS_OK;
}

MmsResult EvaluationStore::DescribeMesh(Client& client, MmsHandle source, uint32_t model, MmsEvaluationMeshInfoV1* out) {
    if (!out) return MMS_E_ARGUMENT;
    std::shared_ptr<const Payload> payload;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (client.retired) return MMS_E_NOT_READY;
        const auto found=sources_.find(source);
        if (found==sources_.end() || found->second.owner!=&client) return MMS_E_NOT_FOUND;
        if (found->second.data->kind!=Payload::Kind::SceneSource || !found->second.data->sceneSource->meshInfo) return MMS_E_UNSUPPORTED;
        if (model>=found->second.data->sceneSource->models->size()) return MMS_E_NOT_FOUND;
        payload=found->second.data; ++client.active;
    }
    MmsEvaluationMeshInfoV1 value{};
    const auto result=Gateway([&]() -> MmsResult {
        const auto status=payload->sceneSource->meshInfo(model,value);
        if (status!=MMS_OK) return status;
        if (!ValidMeshInfo(value,(*payload->sceneSource->models)[model].object)) return MMS_E_FAILED;
        value.h=Header<MmsEvaluationMeshInfoV1>(); return MMS_OK;
    });
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (result==MMS_OK) *out=value;
    }
    FinishMeshRead(payload,client,0);
    return result;
}

MmsResult EvaluationStore::ReadMesh(Client& client, MmsHandle handle, uint32_t model,
    uint32_t first, uint32_t count, void* out, uint32_t kind) {
    if (kind>4 || count>kMaxMeshBatch || (count && !out)) return MMS_E_ARGUMENT;
    std::shared_ptr<const Payload> payload;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (client.retired) return MMS_E_NOT_READY;
        const auto found=sources_.find(handle);
        if (found==sources_.end() || found->second.owner!=&client) return MMS_E_NOT_FOUND;
        const auto& p=found->second.data;
        if (kind==4) {
            if(p->kind!=Payload::Kind::SceneFrame || !p->sceneFrame->material || !p->sceneFrame->materialIds)return MMS_E_UNSUPPORTED;
            if(model>=p->sceneFrame->models->size() || model>=p->sceneFrame->materialIds->size())return MMS_E_NOT_FOUND;
        } else if (kind==3) {
            if (p->kind!=Payload::Kind::SceneFrame || !p->sceneFrame->meshVertex) return MMS_E_UNSUPPORTED;
            if (model>=p->sceneFrame->models->size()) return MMS_E_NOT_FOUND;
            if (model>=p->sceneFrame->meshVertexCounts.size() || model>=p->sceneFrame->meshAdditionalUvCounts.size()) return MMS_E_FAILED;
        } else {
            if (p->kind!=Payload::Kind::SceneSource || !p->sceneSource->meshInfo) return MMS_E_UNSUPPORTED;
            if (model>=p->sceneSource->models->size()) return MMS_E_NOT_FOUND;
        }
        payload=p;++client.active;
    }
    uint64_t workspace=0;
    const auto result=Gateway([&]() -> MmsResult {
        MmsEvaluationMeshInfoV1 info{};uint32_t extent=0,uvCount=0;
        if (kind==4) extent=static_cast<uint32_t>((*payload->sceneFrame->materialIds)[model].size());
        else if (kind==3) { extent=payload->sceneFrame->meshVertexCounts[model]; uvCount=payload->sceneFrame->meshAdditionalUvCounts[model]; }
        else {
            auto status=payload->sceneSource->meshInfo(model,info);
            if (status!=MMS_OK) return status;
            if (!ValidMeshInfo(info,(*payload->sceneSource->models)[model].object)) return MMS_E_FAILED;
            uvCount=info.additionalUvCount;
            extent=kind==0 ? info.indexCount : kind==1 ? info.materialCount : info.vertexCount;
        }
        if (first>extent || count>extent-first) return MMS_E_ARGUMENT;
        if (!count) return MMS_OK;
        const uint64_t stride=kind==0 ? sizeof(uint32_t) : kind==1 ? sizeof(MmsEvaluationMeshMaterialV1) : kind==4 ? sizeof(MmsEvaluationMaterialV1) : sizeof(MmsEvaluationMeshVertexV1);
        workspace=64;
        if (!AddBytes(workspace,count,stride)) return MMS_E_MEMORY;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (client.workspaceBytes>kMaxClientWorkspaceBytes-workspace || totalWorkspaceBytes_>kMaxTotalWorkspaceBytes-workspace) { workspace=0; return MMS_E_MEMORY; }
            client.workspaceBytes+=workspace;totalWorkspaceBytes_+=workspace;
        }
        auto copy=[&](auto tag) -> MmsResult {
            using T=decltype(tag);
            std::vector<T> values(count);
            if (values.capacity()>count) return MMS_E_MEMORY;
            for (uint32_t i=0;i<count;++i) {
                MmsResult status=MMS_E_FAILED;
                if constexpr (std::is_same<T,uint32_t>::value) {
                    status=payload->sceneSource->meshIndex(model,first+i,values[i]);
                    if (status==MMS_OK && values[i]>=info.vertexCount) return MMS_E_FAILED;
                } else if constexpr (std::is_same<T,MmsEvaluationMeshMaterialV1>::value) {
                    auto& value=values[i];status=payload->sceneSource->meshMaterial(model,first+i,value);
                    if (status==MMS_OK) {
                        if (value.reserved[0] || value.reserved[1] || value.firstIndex>info.indexCount || value.indexCount>info.indexCount-value.firstIndex || value.firstIndex%3 || value.indexCount%3) return MMS_E_FAILED;
                        value.h=Header<MmsEvaluationMeshMaterialV1>();
                    }
                } else if constexpr (std::is_same<T,MmsEvaluationMaterialV1>::value) {
                    auto& value=values[i];status=payload->sceneFrame->material(model,first+i,value);
                    if(status==MMS_OK) {
                        if(value.reserved[0]||value.reserved[1] || (value.flags!=MMS_EVALUATION_MATERIAL_FORMAT_PMD && value.flags!=MMS_EVALUATION_MATERIAL_FORMAT_PMX))return MMS_E_FAILED;
                        for(float n:value.nativeDiffuse)if(!std::isfinite(n))return MMS_E_FAILED;
                        for(float n:value.diffuseMirrorAndAlpha)if(!std::isfinite(n))return MMS_E_FAILED;
                        for(float n:value.specular)if(!std::isfinite(n))return MMS_E_FAILED;
                        for(float n:value.ambient)if(!std::isfinite(n))return MMS_E_FAILED;
                        if(!std::isfinite(value.specularPower)||!std::isfinite(value.edgeSize))return MMS_E_FAILED;
                        for(float n:value.edgeColor)if(!std::isfinite(n))return MMS_E_FAILED;
                        for(float n:value.textureAdd)if(!std::isfinite(n))return MMS_E_FAILED;
                        for(float n:value.textureMultiply)if(!std::isfinite(n))return MMS_E_FAILED;
                        for(float n:value.sphereAdd)if(!std::isfinite(n))return MMS_E_FAILED;
                        for(float n:value.sphereMultiply)if(!std::isfinite(n))return MMS_E_FAILED;
                        for(float n:value.toonAdd)if(!std::isfinite(n))return MMS_E_FAILED;
                        for(float n:value.toonMultiply)if(!std::isfinite(n))return MMS_E_FAILED;
                        value.h=Header<MmsEvaluationMaterialV1>();value.index=first+i;value.material=(*payload->sceneFrame->materialIds)[model][first+i];
                    }
                } else {
                    auto& value=values[i];status=kind==2 ? payload->sceneSource->meshBindVertex(model,first+i,value) : payload->sceneFrame->meshVertex(model,first+i,value);
                    if (status==MMS_OK) {
                        if (value.reserved[0] || value.reserved[1]) return MMS_E_FAILED;
                        for (float n:value.position) if (!std::isfinite(n)) return MMS_E_FAILED;
                        for (float n:value.normal) if (!std::isfinite(n)) return MMS_E_FAILED;
                        for (float n:value.uv) if (!std::isfinite(n)) return MMS_E_FAILED;
                        for (float n:value.additionalUv) if (!std::isfinite(n)) return MMS_E_FAILED;
                        for (uint32_t j=uvCount*4;j<16;++j) value.additionalUv[j]=0;
                        value.h=Header<MmsEvaluationMeshVertexV1>();
                    }
                }
                if (status!=MMS_OK) return status;
            }
            std::memcpy(out,values.data(),values.size()*sizeof(T));return MMS_OK;
        };
        if (kind==0) return copy(uint32_t{});
        if (kind==1) return copy(MmsEvaluationMeshMaterialV1{});
        if (kind==4) return copy(MmsEvaluationMaterialV1{});
        return copy(MmsEvaluationMeshVertexV1{});
    });
    FinishMeshRead(payload,client,workspace);
    return result;
}

void EvaluationStore::FinishMeshRead(std::shared_ptr<const Payload>& payload,
                                     Client& client, uint64_t workspace) noexcept {
    uint64_t finalBytes=0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        // Other handles or admitted reads are protected by this mutex. If a
        // reference remains, dropping ours cannot run the payload destructor.
        if (payload && payload.use_count()==1) finalBytes=payload->bytes;
        else payload.reset();
        if (!finalBytes) {
            client.workspaceBytes-=workspace;totalWorkspaceBytes_-=workspace;
            --client.active;return;
        }
    }
    // A last payload can own arbitrary host closures. Destroy it outside the
    // store mutex while retaining both the charge and the admission pin.
    payload.reset();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        client.bytes=client.bytes>=finalBytes ? client.bytes-finalBytes : 0;
        totalBytes_=totalBytes_>=finalBytes ? totalBytes_-finalBytes : 0;
        client.workspaceBytes-=workspace;totalWorkspaceBytes_-=workspace;
        --client.active;
    }
}

namespace {
MmsTime MeshExportTime(const MmsAlembicExportV1& request, uint32_t index) {
    return Normalize({int64_t(request.firstFrame) * request.samplesPerSecond + int64_t(index) * 30,
        uint64_t(request.samplesPerSecond) * 30});
}

bool ValidMeshExportRequest(const MmsAlembicExportV1* request) {
    if (!Valid(request)) return false;
    const auto& selection = request->modelIndices;
    if (!request->sampleCount || request->sampleCount > kMaxExportSamples || !request->samplesPerSecond ||
        request->samplesPerSecond > 120 || (request->flags & ~MMS_MESH_EXPORT_REPLACE) ||
        request->maxWorkspaceBytes > kMaxExportWorkspaceBytes || selection.count > 255 ||
        selection.stride != sizeof(uint32_t) || selection.recordVersion != 1 ||
        (selection.count && !selection.data)) return false;
    const auto first = MeshExportTime(*request, 0), last = MeshExportTime(*request, request->sampleCount - 1);
    EvaluationTime time;
    return EvaluationTime::FromSignedSeconds(first.numerator, first.denominator, time) &&
        EvaluationTime::FromSignedSeconds(last.numerator, last.denominator, time);
}

fs::path MeshExportDestination(MmsString value) {
    const fs::path path(Wide(String(value)));
    if (!path.is_absolute() || Lower(path.extension().native()) != L".abc")
        throw std::invalid_argument("expected an absolute ABC output path");
    return path;
}

bool CopyMeshModels(MmsSpan selection, size_t modelCount, std::vector<uint32_t>& models) {
    if (selection.count > 255 || selection.stride != sizeof(uint32_t) || selection.recordVersion != 1 ||
        (selection.count && !selection.data)) return false;
    if (!selection.count) {
        models.resize(modelCount);
        std::iota(models.begin(), models.end(), uint32_t(0));
        return true;
    }
    // The span may be byte-aligned in a language binding.
    models.resize(static_cast<size_t>(selection.count));
    std::memcpy(models.data(), selection.data, models.size() * sizeof(models[0]));
    std::sort(models.begin(), models.end());
    return models.back() < modelCount && std::adjacent_find(models.begin(), models.end()) == models.end();
}

MmsResult ResolveProjectCacheTargets(const EvaluationSceneSourceData& source, MmsSpan selection,
    ProjectMeshCachePublication& publication, std::vector<uint32_t>& models) {
    std::vector<uint32_t> selected;
    if (!CopyMeshModels(selection, source.models->size(), selected)) return MMS_E_ARGUMENT;
    publication.sceneGeneration = source.sceneGeneration;
    publication.sceneRevision = source.sceneRevision;
    for (const auto index : selected) {
        MmsEvaluationMeshInfoV1 info{};
        if (auto status = source.meshInfo(index, info)) return status;
        if (!info.indexCount) continue;
        const auto& identity = (*source.models)[index];
        if (identity.slot == UINT32_MAX || !info.vertexCount) return MMS_E_UNSUPPORTED;
        publication.targets.push_back({identity.object, identity.slot, info.vertexCount});
        models.push_back(index);
    }
    return models.empty() ? MMS_E_NOT_FOUND : MMS_OK;
}
}

template<uint32_t Flags>
MmsResult MMS_CALL EvaluationStore::MeshExportCapabilities(void* context, MmsMeshExportCapsV1* out) noexcept {
    return Gateway([&]() -> MmsResult {
        if (!context || !out) return MMS_E_ARGUMENT;
        auto& client = *static_cast<Client*>(context);
        if (!client.owner || !client.owner->SupportsMeshExport()) return MMS_E_UNSUPPORTED;
        std::lock_guard<std::mutex> lock(client.owner->mutex_);
        if (client.retired) return MMS_E_NOT_READY;
        constexpr uint32_t flags = MMS_MESH_EXPORT_ALEMBIC | MMS_MESH_EXPORT_FRAME_PROVIDER | Flags;
        *out = {Header<MmsMeshExportCapsV1>(), flags, kMaxExportSamples, kMaxExportWorkspaceBytes};
        return MMS_OK;
    });
}

MmsMeshExportApiV1 EvaluationStore::MeshExportApi(Client& client) noexcept {
    MmsMeshExportApiV1 api{};
    api.h = Header<MmsMeshExportApiV1>();
    api.context = &client;
    api.getCapabilities = &MeshExportCapabilities<
        MMS_MESH_EXPORT_JOBS
#if !MMD_ORIGINAL_PROFILE
        | MMS_MESH_EXPORT_PHYSICS_JOBS | MMS_MESH_EXPORT_PROJECT_CACHE |
        MMS_MESH_EXPORT_ACCESSORY_CACHE | MMS_MESH_EXPORT_PLAYBACK_CACHE
#endif
    >;
    api.writeAlembic = [](void* context, const MmsAlembicExportV1* query, const MmsMeshExportCallbacksV1* callbacks,
        MmsMeshExportResultV1* out) -> MmsResult {
        return Gateway([&]() -> MmsResult {
            if (!context) return MMS_E_ARGUMENT;
            auto& client = *static_cast<Client*>(context);
            return client.owner ? client.owner->ExportAlembic(client, query, callbacks, out) : MMS_E_ARGUMENT;
        });
    };
    api.submitAlembic = &MeshJobCall<&EvaluationStore::SubmitMeshJob>;
    api.queryJob = &MeshJobCall<&EvaluationStore::QueryMeshJob>;
    api.cancelJob = &MeshJobCall<&EvaluationStore::CancelMeshJob>;
    api.releaseJob = &MeshJobCall<&EvaluationStore::ReleaseMeshJob>;
#if !MMD_ORIGINAL_PROFILE
    api.submitPhysicsAlembic = &MeshJobCall<&EvaluationStore::SubmitPhysicsMeshJob>;
    api.submitProjectCache = &MeshJobCall<&EvaluationStore::SubmitProjectMeshCache>;
    api.publishProjectCache = &MeshJobCall<&EvaluationStore::PublishProjectMeshCache>;
    api.submitAccessoryProjectCache = &MeshJobCall<&EvaluationStore::SubmitAccessoryProjectMeshCache>;
    api.preparePlaybackProjectCache = &MeshJobCall<&EvaluationStore::PreparePlaybackProjectMeshCache>;
#endif
    return api;
}

template<auto Method, class... Args>
MmsResult MMS_CALL EvaluationStore::MeshJobCall(void* context, Args... args) noexcept {
    return Gateway([&]() -> MmsResult {
        if (!context) return MMS_E_ARGUMENT;
        auto& client = *static_cast<Client*>(context);
        return client.owner ? (client.owner->*Method)(client, args...) : MMS_E_ARGUMENT;
    });
}

MmsResult EvaluationStore::SubmitMeshJob(Client& client, const MmsAlembicExportV1* query, MmsHandle* out) {
    return EnqueueMeshJob(client, query, out, nullptr);
}

#if !MMD_ORIGINAL_PROFILE
MmsResult EvaluationStore::SubmitPhysicsMeshJob(Client& client, const MmsSimulatedAlembicExportV1* query, MmsHandle* out) {
    if (GetCurrentThreadId() != thread_) return MMS_E_THREAD;
    if (!Valid(query)) return MMS_E_ARGUMENT;
    if (!client.simulation || !client.simulationOwner) return MMS_E_UNSUPPORTED;
    return EnqueueMeshJob(client, &query->exportRequest, out, query);
}

MmsResult EvaluationStore::PreparePlaybackProjectMeshCache(Client& client,
    const MmsPlaybackProjectMeshCacheRequestV1* query, MmsHandle* out) {
    if (GetCurrentThreadId() != thread_) return MMS_E_THREAD;
    if (!SupportsPlaybackProjectCache()) return MMS_E_UNSUPPORTED;
    if (!Valid(query) || !out || query->firstFrame < 0 || query->lastFrame < query->firstFrame ||
        query->lastFrame > frame_limits::maximum || !query->samplesPerSecond || query->samplesPerSecond > 120 ||
        query->samplesPerSecond % 30 || !query->maxSimulationTicks || query->maxSimulationTicks > kMaxExportSamples ||
        query->maxWorkspaceBytes > kMaxExportWorkspaceBytes) return MMS_E_ARGUMENT;
    const uint64_t samples = uint64_t(query->lastFrame - query->firstFrame) * (query->samplesPerSecond / 30) + 1;
    const uint64_t workspace = query->maxWorkspaceBytes ? query->maxWorkspaceBytes : kMaxExportWorkspaceBytes;
    if (samples > kMaxExportSamples || workspace < 256 * 1024) return MMS_E_MEMORY;
    std::shared_ptr<const Payload> source;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (auto result = CheckMeshJobCapacity(client, true, 0)) return result;
        const auto found = sources_.find(query->source);
        if (found == sources_.end() || found->second.owner != &client) return MMS_E_NOT_FOUND;
        source = found->second.data;
        if (source->kind != Payload::Kind::SceneSource || !source->sceneSource->meshInfo) return MMS_E_UNSUPPORTED;
        if (client.workspaceBytes > kMaxClientWorkspaceBytes - workspace ||
            totalWorkspaceBytes_ > kMaxTotalWorkspaceBytes - workspace) return MMS_E_MEMORY;
        client.exportingMesh = true;
        client.workspaceBytes += workspace;
        totalWorkspaceBytes_ += workspace;
        ++client.active;
    }
    std::unique_ptr<MeshJob> job;
    const auto status = Gateway([&]() -> MmsResult {
        const auto& data = *source->sceneSource;
        auto publication = std::make_shared<ProjectMeshCachePublication>();
        publication->cacheRevision = cacheRevision_();
        std::vector<uint32_t> models;
        if (auto result = ResolveProjectCacheTargets(data, query->modelIndices, *publication, models)) return result;
        const MmsAlembicExportV1 request{Header<MmsAlembicExportV1>(), 0, {}, {}, query->firstFrame,
            static_cast<uint32_t>(samples), query->samplesPerSecond, 0, workspace / 2};
        std::unique_ptr<MeshExportWriter> writer;
        if (auto result = openProjectCache_(data, {}, models, request, nullptr, writer)) return result;
        if (!writer) return MMS_E_FAILED;
        auto capture = *query;
        capture.maxWorkspaceBytes = workspace - request.maxWorkspaceBytes;
        if (auto result = samplePlaybackCache_(capture, *publication, models, *writer)) return result;
        uint32_t meshes = 0;
        if (auto result = writer->Publish(meshes)) return result;
        if (!writer->ProjectCacheArchive()) return MMS_E_FAILED;
        job = std::make_unique<MeshJob>();
        job->owner = &client;
        job->cacheData = std::move(publication);
        job->cacheWriter = std::move(writer);
        job->info = {Header<MmsMeshExportJobInfoV1>(), MMS_MESH_EXPORT_SUCCEEDED, request.sampleCount,
            request.sampleCount, meshes, MMS_OK, 0};
        return MMS_OK;
    });
    {
        std::lock_guard<std::mutex> lock(mutex_);
        client.exportingMesh = false;
    }
    FinishMeshRead(source, client, workspace);
    if (status) return status;
    std::lock_guard<std::mutex> lock(mutex_);
    return QueueMeshJob(client, std::move(job), {}, out);
}

MmsResult EvaluationStore::SubmitAccessoryProjectMeshCache(Client& client,
    const MmsAccessoryProjectMeshCacheRequestV1* query, MmsHandle* out) {
    if (GetCurrentThreadId() != thread_) return MMS_E_THREAD;
    if (!SupportsAccessoryProjectCache()) return MMS_E_UNSUPPORTED;
    if (!Valid(query) || !out || query->reserved || query->firstFrame < 0 ||
        query->lastFrame < query->firstFrame || query->lastFrame > frame_limits::maximum ||
        !query->samplesPerSecond || query->samplesPerSecond > 120 || query->samplesPerSecond % 30 ||
        query->maxWorkspaceBytes > kMaxExportWorkspaceBytes) return MMS_E_ARGUMENT;
    const auto& selection = query->accessorySources;
    if (!selection.data || !selection.count || selection.count > MMS_MESH_PROJECT_CACHE_MAX_ACCESSORIES ||
        selection.stride != sizeof(MmsHandle) || selection.recordVersion != 1) return MMS_E_ARGUMENT;
    const auto samples = uint64_t(query->lastFrame - query->firstFrame) * (query->samplesPerSecond / 30) + 1;
    if (samples > kMaxExportSamples) return MMS_E_MEMORY;
    auto job = std::make_unique<MeshJob>();
    job->owner = &client;
    job->accessoryCache = true;
    job->request = {Header<MmsAlembicExportV1>(), 0, {}, {}, query->firstFrame,
        static_cast<uint32_t>(samples), query->samplesPerSecond, 0, query->maxWorkspaceBytes};
    job->info.total = job->request.sampleCount;
    auto publication = std::make_shared<ProjectMeshCachePublication>();
    publication->cacheRevision = cacheRevision_();

    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (client.retired) return MMS_E_NOT_READY;
        const auto frameSource = sources_.find(query->scene);
        if (frameSource == sources_.end() || frameSource->second.owner != &client) return MMS_E_NOT_FOUND;
        const auto& scene = frameSource->second.data;
        if (scene->kind != Payload::Kind::SceneSource) return MMS_E_UNSUPPORTED;
        publication->sceneGeneration = scene->sceneSource->sceneGeneration;
        publication->sceneRevision = scene->sceneSource->sceneRevision;
        std::vector<std::shared_ptr<const Payload>> retained{scene};
        std::array<bool, 255> selected{};
        for (uint64_t index = 0; index < selection.count; ++index) {
            MmsHandle id;
            std::memcpy(&id, static_cast<const char*>(selection.data) + sizeof(id) * index, sizeof(id));
            const auto found = sources_.find(id);
            if (found == sources_.end() || found->second.owner != &client) return MMS_E_NOT_FOUND;
            const auto& source = found->second.data;
            if (source->kind != Payload::Kind::Channels || !source->data->sampleAccessoryMesh)
                return MMS_E_UNSUPPORTED;
            const auto slot = source->data->accessoryMeshSlot;
            if (slot >= selected.size() || selected[slot]) return MMS_E_ARGUMENT;
            const auto& info = source->data->accessoryMotion->info;
            if (source->data->accessoryMeshCacheRevision != publication->cacheRevision ||
                info.sceneGeneration != publication->sceneGeneration || info.sceneRevision != publication->sceneRevision ||
                source->hostRevision != scene->hostRevision) return MMS_E_STALE;
            selected[slot] = true;
            retained.push_back(source);
            publication->targets.push_back({source->object, slot, 0, true});
        }
        job->cacheData = std::move(publication);
        if (auto status = QueueMeshJob(client, std::move(job), retained, out)) return status;
    }
    meshWake_.notify_all();
    return MMS_OK;
}

MmsResult EvaluationStore::SubmitProjectMeshCache(Client& client, const MmsProjectMeshCacheRequestV1* query, MmsHandle* out) {
    if (GetCurrentThreadId() != thread_) return MMS_E_THREAD;
    if (!SupportsProjectMeshCache()) return MMS_E_UNSUPPORTED;
    if (!Valid(query) || !out || query->reserved || query->firstFrame < 0 || query->lastFrame < query->firstFrame ||
        !query->samplesPerSecond || query->samplesPerSecond > 120 || query->samplesPerSecond % 30 ||
        (!query->domain && (query->preRollFrames || query->initialState))) return MMS_E_ARGUMENT;
    if (query->domain && (!client.simulation || !client.simulationOwner)) return MMS_E_UNSUPPORTED;
    const auto samples = uint64_t(query->lastFrame - query->firstFrame) * (query->samplesPerSecond / 30) + 1;
    if (samples > kMaxExportSamples) return MMS_E_MEMORY;
    const MmsSimulatedAlembicExportV1 request{Header<MmsSimulatedAlembicExportV1>(), query->domain,
        query->initialState, query->preRollFrames, {Header<MmsAlembicExportV1>(), query->source, {}, query->modelIndices,
            query->firstFrame, static_cast<uint32_t>(samples), query->samplesPerSecond, 0, query->maxWorkspaceBytes}};
    return EnqueueMeshJob(client, &request.exportRequest, out, query->domain ? &request : nullptr, true);
}

MmsResult EvaluationStore::PublishProjectMeshCache(Client& client, MmsHandle handle) {
    if (GetCurrentThreadId() != thread_) return MMS_E_THREAD;
    std::shared_ptr<const ProjectMeshCachePublication> inputs;
    std::shared_ptr<MeshExportWriter> artifact;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (client.retired) return MMS_E_NOT_READY;
        const auto found = meshJobs_.find(handle);
        if (found == meshJobs_.end() || found->second->owner != &client) return MMS_E_NOT_FOUND;
        auto& job = *found->second;
        if (!job.cacheData) return MMS_E_UNSUPPORTED;
        if (job.installingCache) return MMS_E_BUSY;
        if (job.installedCache) return MMS_E_CONFLICT;
        if (job.info.state != MMS_MESH_EXPORT_SUCCEEDED) return MMS_E_NOT_READY;
        inputs = job.cacheData;
        artifact = job.cacheWriter;
        job.installingCache = true;
        ++client.active;
    }
    const auto result = Gateway([&]() -> MmsResult {
        const auto* path = artifact ? artifact->ProjectCacheArchive() : nullptr;
        return path ? publishProjectCache_(*path, *inputs) : MMS_E_FAILED;
    });
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto found = meshJobs_.find(handle);
        if (found != meshJobs_.end()) {
            auto& job = *found->second;
            job.installingCache = false;
            if (result == MMS_OK) {
                job.installedCache = true;
                job.cacheWriter.reset();
            }
        }
        --client.active;
    }
    return result;
}
#endif

MmsResult EvaluationStore::EnqueueMeshJob(Client& client, const MmsAlembicExportV1* query, MmsHandle* out,
    const MmsSimulatedAlembicExportV1* physics, bool cache) {
    if (!openAlembic_) return MMS_E_UNSUPPORTED;
    if (!out || !ValidMeshExportRequest(query)) return MMS_E_ARGUMENT;
    auto job = std::make_unique<MeshJob>();
    job->owner = &client;
    job->request = *query;
    job->info.total = query->sampleCount;
    std::shared_ptr<ProjectMeshCachePublication> publication;
    if (cache) {
        publication = std::make_shared<ProjectMeshCachePublication>();
        publication->cacheRevision = cacheRevision_();
    } else {
        const auto destination = MeshExportDestination(query->destination);
        if (recording_output_path::ReadSelection(destination.c_str(), job->destination) != ERROR_SUCCESS) return MMS_E_FAILED;
        if (job->destination.existing && !(query->flags & MMS_MESH_EXPORT_REPLACE)) return MMS_E_CONFLICT;
    }
#if !MMD_ORIGINAL_PROFILE
    if (physics) if (auto result = client.simulation->FreezeMeshSimulation(client.simulationOwner, *physics, job->simulation))
        return result;
#else
    if (physics) return MMS_E_UNSUPPORTED;
#endif

    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (client.retired || meshStopping_) return MMS_E_NOT_READY;
        const auto found = sources_.find(query->source);
        if (found == sources_.end() || found->second.owner != &client) return MMS_E_NOT_FOUND;
        const auto& source = found->second.data;
        if (source->kind != Payload::Kind::SceneSource || !source->sceneSource->meshInfo ||
            (query->firstFrame < 0 && !source->signedScene)) return MMS_E_UNSUPPORTED;
#if !MMD_ORIGINAL_PROFILE
        if (job->simulation) {
            const auto& captured = *source->sceneSource;
            const auto& project = job->simulation->Project();
            if (!captured.evaluatePhysics || (job->simulation->NeedsSignedSource() && !source->signedScene))
                return MMS_E_UNSUPPORTED;
            if (captured.sceneGeneration != project.sceneGeneration || captured.sceneRevision != project.sceneRevision)
                return MMS_E_STALE;
        }
#endif
        if (publication) {
            if (auto status = ResolveProjectCacheTargets(*source->sceneSource, query->modelIndices, *publication, job->models))
                return status;
            job->cacheData = std::move(publication);
        } else if (!CopyMeshModels(query->modelIndices, source->sceneSource->models->size(), job->models)) {
            return MMS_E_ARGUMENT;
        }
        if (job->models.empty()) return MMS_E_NOT_FOUND;
        job->request.modelIndices = {job->models.data(), job->models.size(), sizeof(uint32_t), 1};
        job->request.destination = {};
        if (auto status = QueueMeshJob(client, std::move(job), {source}, out)) return status;
    }
    meshWake_.notify_all();
    return MMS_OK;
}

// Called under mutex_.
MmsResult EvaluationStore::CheckMeshJobCapacity(const Client& client, bool cache, size_t retainedCount) const {
    if (client.retired || meshStopping_) return MMS_E_NOT_READY;
    if (client.exportingMesh || client.meshJob || meshJobs_.size() >= kMaxExportJobs ||
        next_ >= kHandleLimit - retainedCount || retainedCount > kMaxHandlesPerClient - client.handles ||
        retainedCount > kMaxTotalHandles - sources_.size()) return MMS_E_BUSY;
    if (std::count_if(meshJobs_.begin(), meshJobs_.end(), [&](const auto& entry) {
        return entry.second->owner == &client;
    }) >= MMS_MESH_EXPORT_MAX_CLIENT_JOBS) return MMS_E_BUSY;
    if (cache && std::count_if(meshJobs_.begin(), meshJobs_.end(), [](const auto& entry) {
        const auto& pending = *entry.second;
        return pending.cacheData && !pending.installedCache && pending.info.state <= MMS_MESH_EXPORT_SUCCEEDED;
    }) >= MMS_MESH_PROJECT_CACHE_MAX_CANDIDATES) return MMS_E_BUSY;
    return MMS_OK;
}

// Called under mutex_. The worker owns aliases of the retained source handles.
MmsResult EvaluationStore::QueueMeshJob(Client& client, std::unique_ptr<MeshJob> job,
    const std::vector<std::shared_ptr<const Payload>>& retained, MmsHandle* out) {
    if (auto status = CheckMeshJobCapacity(client, bool(job->cacheData), retained.size())) return status;
    job->leases.reserve(retained.size());
    job->request.source = next_;
    job->id = next_ + retained.size();
    const bool queued = job->info.state == MMS_MESH_EXPORT_QUEUED;
    if (queued && !meshWorker_.joinable()) meshWorker_ = std::thread([this] { RunMeshJobs(); });
    auto next = next_;
    const auto rollback = [&] { for (auto id = next_; id < next; ++id) sources_.erase(id); };
    try {
        for (const auto& source : retained) {
            if (!sources_.emplace(next, Entry{&client, source}).second) { rollback(); return MMS_E_FAILED; }
            job->leases.push_back(next++);
        }
        if (!meshJobs_.emplace(next, std::move(job)).second) { rollback(); return MMS_E_FAILED; }
    } catch (...) {
        rollback();
        throw;
    }
    client.handles += static_cast<uint32_t>(retained.size());
    if (queued) client.meshJob = next;
    next_ = next + 1;
    *out = next;
    return MMS_OK;
}

MmsResult EvaluationStore::QueryMeshJob(Client& client, MmsHandle handle, MmsMeshExportJobInfoV1* out) {
    if (!out) return MMS_E_ARGUMENT;
    std::lock_guard<std::mutex> lock(mutex_);
    if (client.retired) return MMS_E_NOT_READY;
    const auto found = meshJobs_.find(handle);
    if (found == meshJobs_.end() || found->second->owner != &client) return MMS_E_NOT_FOUND;
    *out = found->second->info;
    return MMS_OK;
}

MmsResult EvaluationStore::CancelMeshJob(Client& client, MmsHandle handle) {
    std::vector<MmsHandle> pendingSources;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (client.retired) return MMS_E_NOT_READY;
        const auto found = meshJobs_.find(handle);
        if (found == meshJobs_.end() || found->second->owner != &client) return MMS_E_NOT_FOUND;
        auto& job = *found->second;
        if (job.info.state == MMS_MESH_EXPORT_PUBLISHING) return MMS_E_BUSY;
        if (job.info.state == MMS_MESH_EXPORT_CANCELLED) return MMS_OK;
        if (job.info.state >= MMS_MESH_EXPORT_SUCCEEDED) return MMS_E_CONFLICT;
        job.info.flags |= MMS_MESH_EXPORT_CANCEL_REQUESTED;
        if (job.info.state == MMS_MESH_EXPORT_QUEUED) {
            pendingSources = std::move(job.leases);
#if !MMD_ORIGINAL_PROFILE
            job.simulation.reset();
#endif
            job.info.state = MMS_MESH_EXPORT_CANCELLED;
            job.info.result = MMS_E_CANCELLED;
            client.meshJob = 0;
        }
    }
    for (auto source : pendingSources) Release(client, source);
    return MMS_OK;
}

MmsResult EvaluationStore::ReleaseMeshJob(Client& client, MmsHandle handle) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto found = meshJobs_.find(handle);
    if (found == meshJobs_.end() || found->second->owner != &client) return MMS_E_NOT_FOUND;
    if (found->second->info.state < MMS_MESH_EXPORT_SUCCEEDED || found->second->installingCache) return MMS_E_BUSY;
    meshJobs_.erase(found);
    return MMS_OK;
}

void EvaluationStore::RunMeshJobs() noexcept {
    for (;;) {
        MeshJob* job = nullptr;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            meshWake_.wait(lock, [&] {
                if (meshStopping_) return true;
                const auto next = std::find_if(meshJobs_.begin(), meshJobs_.end(), [](const auto& entry) {
                    return entry.second->info.state == MMS_MESH_EXPORT_QUEUED;
                });
                if (next == meshJobs_.end()) return false;
                job = next->second.get();
                return true;
            });
            if (meshStopping_) return;
            job->info.state = MMS_MESH_EXPORT_RUNNING;
        }
        MmsMeshExportResultV1 output{};
        auto result = Gateway([&] {
#if !MMD_ORIGINAL_PROFILE
            if (job->accessoryCache) return ExportAccessoryProjectCache(*job, output);
#endif
            return ExportAlembic(*job->owner, &job->request, nullptr, &output, job);
        });
        for (auto source : job->leases) Release(*job->owner, source);
        job->leases.clear();
#if !MMD_ORIGINAL_PROFILE
        job->simulation.reset();
#endif
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (job->info.state != MMS_MESH_EXPORT_PUBLISHING &&
                (job->owner->retired || meshStopping_ || job->info.flags & MMS_MESH_EXPORT_CANCEL_REQUESTED))
                result = MMS_E_CANCELLED;
            job->info.meshes = output.meshes;
            job->info.result = result;
            job->info.state = result == MMS_OK ? MMS_MESH_EXPORT_SUCCEEDED :
                result == MMS_E_CANCELLED ? MMS_MESH_EXPORT_CANCELLED : MMS_MESH_EXPORT_FAILED;
            job->owner->meshJob = 0;
        }
        meshWake_.notify_all();
    }
}

#if !MMD_ORIGINAL_PROFILE
MmsResult EvaluationStore::ExportAccessoryProjectCache(MeshJob& job, MmsMeshExportResultV1& output) {
    auto& client = *job.owner;
    auto request = job.request;
    const auto workspace = request.maxWorkspaceBytes ? request.maxWorkspaceBytes : kMaxExportWorkspaceBytes;
    const auto frameLimit = workspace / 4;
    const auto writerLimit = workspace / 4;
    const auto progress = [&](uint32_t count, bool publish = false) -> MmsResult {
        std::lock_guard<std::mutex> lock(mutex_);
        if (client.retired || meshStopping_ || (job.info.flags & MMS_MESH_EXPORT_CANCEL_REQUESTED)) return MMS_E_CANCELLED;
        job.info.completed = count;
        if (publish) job.info.state = MMS_MESH_EXPORT_PUBLISHING;
        return MMS_OK;
    };
    if (auto status = progress(0)) return status;
    if (writerLimit < 64 * 1024) return MMS_E_MEMORY;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (client.workspaceBytes > kMaxClientWorkspaceBytes - writerLimit ||
            totalWorkspaceBytes_ > kMaxTotalWorkspaceBytes - writerLimit) return MMS_E_MEMORY;
        client.workspaceBytes += writerLimit;
        totalWorkspaceBytes_ += writerLimit;
    }
    struct Workspace {
        EvaluationStore& store;
        Client& client;
        uint64_t bytes;
        ~Workspace() {
            std::lock_guard<std::mutex> lock(store.mutex_);
            client.workspaceBytes -= bytes;
            store.totalWorkspaceBytes_ -= bytes;
        }
    } writerWorkspace{*this, client, writerLimit};
    struct Handle {
        EvaluationStore& store;
        Client& client;
        MmsHandle value = 0;
        ~Handle() { if (value) store.Release(client, value); }
    };
    const auto& targets = job.cacheData->targets;
    request.maxWorkspaceBytes = writerLimit;
    std::unique_ptr<MeshExportWriter> writer;
    if (auto status = openAccessoryCache_(request, static_cast<uint32_t>(targets.size()), writer)) return status;
    if (!writer) return MMS_E_FAILED;
    for (uint32_t sample = 0; sample < request.sampleCount; ++sample) {
        const auto time = MeshExportTime(request, sample);
        Handle pose{*this, client};
        const MmsEvaluationFrameQueryV1 scene{Header<MmsEvaluationFrameQueryV1>(), request.source,
            time, frameLimit, workspace / 2};
        if (auto status = EvaluateFrame(client, &scene, &pose.value)) return status;
        for (uint32_t index = 0; index < targets.size(); ++index) {
            if (auto status = progress(sample)) return status;
            Handle frame{*this, client};
            const MmsAccessoryMeshSampleQueryV1 query{Header<MmsAccessoryMeshSampleQueryV1>(),
                job.leases[index + 1], pose.value, time, frameLimit};
            if (auto status = SampleAccessoryMesh(client, &query, &frame.value)) return status;
            std::shared_ptr<const Payload> data;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                const auto found = sources_.find(frame.value);
                if (found == sources_.end()) return MMS_E_NOT_FOUND;
                data = found->second.data;
                ++client.active;
            }
            const auto appended = Gateway([&] { return writer->AppendAccessory(targets[index].slot, sample,
                *data->accessoryFrame); });
            FinishMeshRead(data, client, 0);
            if (appended) return appended;
        }
    }
    if (auto status = progress(request.sampleCount, true)) return status;
    uint32_t meshCount = 0;
    if (auto status = writer->Publish(meshCount)) return status;
    if (!writer->ProjectCacheArchive()) return MMS_E_FAILED;
    job.cacheWriter = std::move(writer);
    output = {Header<MmsMeshExportResultV1>(), request.sampleCount, meshCount};
    return MMS_OK;
}
#endif

MmsResult EvaluationStore::ExportAlembic(Client& client, const MmsAlembicExportV1* query,
    const MmsMeshExportCallbacksV1* callbacks, MmsMeshExportResultV1* out, MeshJob* job) {
    if (!openAlembic_) return MMS_E_UNSUPPORTED;
    if (!out || !ValidMeshExportRequest(query) || (callbacks && !Valid(callbacks))) return MMS_E_ARGUMENT;
    auto request = *query;
    const auto callback = callbacks ? *callbacks : MmsMeshExportCallbacksV1{};
    const auto destination = job ? fs::path(job->destination.path) : MeshExportDestination(request.destination);
    const uint64_t workspace = request.maxWorkspaceBytes ? request.maxWorkspaceBytes : kMaxExportWorkspaceBytes;
    request.maxWorkspaceBytes = workspace;
    std::shared_ptr<const Payload> source;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (client.retired) return job ? MMS_E_CANCELLED : MMS_E_NOT_READY;
        if (job && (meshStopping_ || job->info.flags & MMS_MESH_EXPORT_CANCEL_REQUESTED)) return MMS_E_CANCELLED;
        if (client.exportingMesh || client.meshJob != (job ? job->id : 0)) return MMS_E_BUSY;
        const auto found = sources_.find(request.source);
        if (found == sources_.end() || found->second.owner != &client) return MMS_E_NOT_FOUND;
        const auto& data = found->second.data;
        if (data->kind != Payload::Kind::SceneSource || !data->sceneSource->meshInfo ||
            (request.firstFrame < 0 && !data->signedScene)) return MMS_E_UNSUPPORTED;
        if (client.workspaceBytes > kMaxClientWorkspaceBytes - workspace ||
            totalWorkspaceBytes_ > kMaxTotalWorkspaceBytes - workspace) return MMS_E_MEMORY;
        source = data;
        client.exportingMesh = true;
        client.workspaceBytes += workspace;
        totalWorkspaceBytes_ += workspace;
        ++client.active;
    }
    const auto result = Gateway([&]() -> MmsResult {
        std::vector<uint32_t> models;
        if (!job && !CopyMeshModels(request.modelIndices, source->sceneSource->models->size(), models))
            return MMS_E_ARGUMENT;
        const auto checkProgress = [&](uint32_t done) -> MmsResult {
            {
                std::lock_guard<std::mutex> lock(mutex_);
                if (client.retired) return MMS_E_CANCELLED;
                if (job) {
                    job->info.completed = done;
                    if (meshStopping_ || job->info.flags & MMS_MESH_EXPORT_CANCEL_REQUESTED) return MMS_E_CANCELLED;
                }
            }
            return callback.progress ? callback.progress(callback.user, done, request.sampleCount) : MMS_OK;
        };
        if (auto status = checkProgress(0)) return status;
        struct Handle {
            EvaluationStore& store;
            Client& client;
            MmsHandle value = 0;
            ~Handle() { if (value) store.Release(client, value); }
        } retained{*this, client};
        if (!callback.frame && !job) if (auto status = Retain(client, request.source, &retained.value)) return status;
        std::unique_ptr<MeshExportWriter> writer;
        const bool cache = job && job->cacheData;
        const auto open = cache ? openProjectCache_ : openAlembic_;
        if (auto status = open(*source->sceneSource, destination, job ? job->models : models, request,
            job && !cache ? &job->destination : nullptr, writer)) return status;
        if (!writer) return MMS_E_FAILED;
        for (uint32_t sample = 0; sample < request.sampleCount; ++sample) {
            const auto at = MeshExportTime(request, sample);
            {
                Handle handle{*this, client};
                const MmsEvaluationFrameQueryV1 frameQuery{Header<MmsEvaluationFrameQueryV1>(),
                    job ? request.source : retained.value, at};
                if (callback.frame) {
                    MmsHandle provided = 0;
                    if (auto status = callback.frame(callback.user, at, &provided)) return status;
                    handle.value = provided;
#if !MMD_ORIGINAL_PROFILE
                } else if (job && job->simulation) {
                    while (job->simulation->BeforeSample(sample)) {
                        if (auto status = checkProgress(sample)) return status;
                        if (auto status = job->simulation->Advance(*this, client, request.source)) return status;
                    }
                    physics_simulation::PoseInputs inputs;
                    if (auto status = job->simulation->CopyPoseInputs(inputs)) return status;
                    if (auto status = EvaluatePhysicsFrame(client, &frameQuery, &handle.value, inputs)) return status;
#endif
                } else {
                    if (auto status = EvaluateFrame(client, &frameQuery, &handle.value, source->signedScene)) return status;
                }
                std::shared_ptr<const Payload> frame;
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    if (client.retired) return MMS_E_CANCELLED;
                    const auto found = sources_.find(handle.value);
                    if (found == sources_.end() || found->second.owner != &client) return MMS_E_NOT_FOUND;
                    const auto& actual = found->second.data;
                    if (actual->kind != Payload::Kind::SceneFrame || !actual->sceneFrame->meshVertex)
                        return MMS_E_UNSUPPORTED;
                    if (actual->captureId != source->captureId || actual->time.numerator != at.numerator ||
                        actual->time.denominator != at.denominator) return MMS_E_STALE;
                    frame = actual;
                    ++client.active;
                }
                const auto appended = Gateway([&] { return writer->Append(*frame->sceneFrame); });
                FinishMeshRead(frame, client, 0);
                if (appended) return appended;
            }
            if (auto status = checkProgress(sample + 1)) return status;
        }
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (client.retired) return MMS_E_CANCELLED;
            if (job) {
                if (meshStopping_ || job->info.flags & MMS_MESH_EXPORT_CANCEL_REQUESTED) return MMS_E_CANCELLED;
                job->info.state = MMS_MESH_EXPORT_PUBLISHING;
            }
        }
        uint32_t meshes = 0;
        if (auto status = writer->Publish(meshes)) return status;
        if (cache) {
            if (!writer->ProjectCacheArchive()) return MMS_E_FAILED;
            job->cacheWriter = std::move(writer);
        }
        *out = {Header<MmsMeshExportResultV1>(), request.sampleCount, meshes};
        return MMS_OK;
    });
    {
        std::lock_guard<std::mutex> lock(mutex_);
        client.exportingMesh = false;
    }
    FinishMeshRead(source, client, workspace);
    return result;
}

MmsResult EvaluationStore::CreateScene(Client& client, const MmsEvaluationSceneQueryV1* query, MmsHandle* out,
    uint32_t kind, bool signedScene) {
    if (GetCurrentThreadId() != thread_) return MMS_E_THREAD;
    if (!out || !Valid(query) || kind>3) return MMS_E_ARGUMENT;
    const auto request = *query;
    if (request.flags || request.reserved || request.maxRetainedBytes > kMaxSourceBytes) return MMS_E_ARGUMENT;
    const uint64_t bound = request.maxRetainedBytes ? request.maxRetainedBytes : kMaxSourceBytes;
    const auto& capture = kind == 3 ? captureReferenceScene_ : kind == 2 ? captureMaterialScene_ :
        kind == 1 ? captureMeshScene_ : captureScene_;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (client.retired) return MMS_E_NOT_READY;
        if (signedScene ? !captureSignedScene_ : !capture) return MMS_E_UNSUPPORTED;
        if (acquiring_) return MMS_E_BUSY;
        if (client.handles >= kMaxHandlesPerClient || sources_.size() >= kMaxTotalHandles ||
            next_ >= kHandleLimit || !captureId_) return MMS_E_BUSY;
        acquiring_ = true;
        ++client.active;
    }

    std::shared_ptr<const EvaluationSceneSourceData> data;
    std::shared_ptr<Payload> payload;
    const auto result = Gateway([&]() -> MmsResult {
        const auto captured = signedScene ? captureSignedScene_(kind, bound, data) : capture(request, bound, data);
        if (captured != MMS_OK) return captured;
        if (!data || !data.use_count() || !data->models || !data->models.use_count() || !data->evaluate) return MMS_E_FAILED;
        if (kind && (!data->meshInfo || !data->meshIndex || !data->meshMaterial || !data->meshBindVertex)) return MMS_E_FAILED;
        if ((kind>=2) != bool(data->materialIds)) return MMS_E_FAILED;
        if ((kind==3) != bool(data->references) || (kind==3) != bool(data->toonTable)) return MMS_E_FAILED;
        uint64_t verified = sizeof(EvaluationSceneSourceData);
        const auto measured = SceneModelBytes(*data->models, verified);
        if (measured != MMS_OK) return measured;
        if (data->materialIds) {
            const auto size=SceneMaterialBytes(*data->materialIds,verified);
            if(size!=MMS_OK)return size;
            const auto valid=ValidateMaterialIds(*data->models,*data->materialIds,bound);
            if(valid!=MMS_OK)return valid;
            for(uint32_t i=0;i<data->models->size();++i) {
                MmsEvaluationMeshInfoV1 info{};const auto status=data->meshInfo(i,info);
                if(status!=MMS_OK)return status;
                if(!ValidMeshInfo(info,(*data->models)[i].object)||info.materialCount!=(*data->materialIds)[i].size())return MMS_E_FAILED;
            }
        }
        if (data->retainedBytes < verified) return MMS_E_FAILED;
        uint64_t charge = data->retainedBytes;
        // Payload owns the two empty legacy ID trees even for scene kinds.
        if (!AddBytes(charge, 1, sizeof(Payload)) ||
            !AddBytes(charge, 2, kIndexNodeBytes) || charge > bound) return MMS_E_MEMORY;
        // Reject excessive metadata before allocating duplicate-check scratch.
        const auto valid = ValidateSceneModels(*data->models, bound);
        if (valid != MMS_OK) return valid;
        payload = std::make_shared<Payload>();
        payload->kind = Payload::Kind::SceneSource;
        payload->signedScene = signedScene;
        payload->sceneSource = data;
        payload->hostRevision = data->hostRevision;
        payload->bytes = charge;
        payload->flags = MMS_EVALUATION_SCENE_SKELETON;

        std::lock_guard<std::mutex> lock(mutex_);
        if (client.retired) return MMS_E_NOT_READY;
        if (client.handles >= kMaxHandlesPerClient || sources_.size() >= kMaxTotalHandles ||
            next_ >= kHandleLimit || !captureId_) return MMS_E_BUSY;
        if (charge > kMaxClientBytes || client.bytes > kMaxClientBytes - charge ||
            charge > kMaxTotalBytes || totalBytes_ > kMaxTotalBytes - charge) return MMS_E_MEMORY;
        const auto handle = next_;
        payload->captureId = captureId_;
        if (!sources_.emplace(handle, Entry{&client, payload}).second) return MMS_E_FAILED;
        ++next_;
        ++captureId_;
        ++client.handles;
        client.bytes += charge;
        totalBytes_ += charge;
        // Publication and dropping preparation references are indivisible to
        // release/retain, so the last reference always settles its byte charge.
        payload.reset();
        data.reset();
        *out = handle;
        return MMS_OK;
    });
    // On failure host-owned candidate destructors may reenter the store. Keep
    // admission pinned but release candidates outside the mutex.
    payload.reset();
    data.reset();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        acquiring_ = false;
        --client.active;
    }
    return result;
}

MmsResult EvaluationStore::DescribeScene(Client& client, MmsHandle source, MmsEvaluationSceneInfoV1* out) {
    if (!out) return MMS_E_ARGUMENT;
    std::lock_guard<std::mutex> lock(mutex_);
    if (client.retired) return MMS_E_NOT_READY;
    const auto found = sources_.find(source);
    if (found == sources_.end() || found->second.owner != &client) return MMS_E_NOT_FOUND;
    const auto& payload = *found->second.data;
    if (payload.kind != Payload::Kind::SceneSource) return MMS_E_UNSUPPORTED;
    MmsEvaluationSceneInfoV1 value{};
    value.h = Header<MmsEvaluationSceneInfoV1>();
    value.captureId = payload.captureId;
    value.hostRevision = payload.hostRevision;
    value.retainedBytes = payload.bytes;
    value.modelCount = static_cast<uint32_t>(payload.sceneSource->models->size());
    value.flags = MMS_EVALUATION_SCENE_SKELETON;
    *out = value;
    return MMS_OK;
}

MmsResult EvaluationStore::SceneModelAt(Client& client, MmsHandle source, uint32_t index, MmsEvaluationSceneModelV1* out) {
    if (!out) return MMS_E_ARGUMENT;
    std::lock_guard<std::mutex> lock(mutex_);
    if (client.retired) return MMS_E_NOT_READY;
    const auto found = sources_.find(source);
    if (found == sources_.end() || found->second.owner != &client) return MMS_E_NOT_FOUND;
    const auto& payload = *found->second.data;
    if (payload.kind != Payload::Kind::SceneSource) return MMS_E_UNSUPPORTED;
    const auto& models = *payload.sceneSource->models;
    if (index >= models.size()) return MMS_E_NOT_FOUND;
    MmsEvaluationSceneModelV1 value{};
    value.h = Header<MmsEvaluationSceneModelV1>();
    value.object = models[index].object;
    value.boneCount = static_cast<uint32_t>(models[index].bones.size());
    *out = value;
    return MMS_OK;
}

MmsResult EvaluationStore::SceneBoneAt(Client& client, MmsHandle source, uint32_t model, uint32_t bone, MmsEvaluationSceneBoneV1* out) {
    if (!out) return MMS_E_ARGUMENT;
    std::lock_guard<std::mutex> lock(mutex_);
    if (client.retired) return MMS_E_NOT_READY;
    const auto found = sources_.find(source);
    if (found == sources_.end() || found->second.owner != &client) return MMS_E_NOT_FOUND;
    const auto& payload = *found->second.data;
    if (payload.kind != Payload::Kind::SceneSource) return MMS_E_UNSUPPORTED;
    const auto& models = *payload.sceneSource->models;
    if (model >= models.size() || bone >= models[model].bones.size()) return MMS_E_NOT_FOUND;
    MmsEvaluationSceneBoneV1 value{};
    value.h = Header<MmsEvaluationSceneBoneV1>();
    value.bone = models[model].bones[bone];
    value.index = bone;
    *out = value;
    return MMS_OK;
}

MmsResult EvaluationStore::EvaluateFrame(Client& client, const MmsEvaluationFrameQueryV1* query, MmsHandle* out,
    bool signedScene, const physics_simulation::PoseInputs* physics, SampleJob* batch) {
    if ((!out && !batch) || !Valid(query)) return MMS_E_ARGUMENT;
    const auto request = *query;
    if (request.flags || request.reserved || request.maxRetainedBytes > kMaxSourceBytes ||
        request.maxWorkspaceBytes > kMaxWorkspaceBytes) return MMS_E_ARGUMENT;
    EvaluationTime time;
    if ((!signedScene && request.time.numerator < 0) ||
        !EvaluationTime::FromSignedSeconds(request.time.numerator, request.time.denominator, time)) return MMS_E_ARGUMENT;
    const auto normalized = Normalize(request.time);
    const uint64_t bound = request.maxRetainedBytes ? request.maxRetainedBytes : kMaxSourceBytes;
    const uint64_t workspace = request.maxWorkspaceBytes ? request.maxWorkspaceBytes : kMaxWorkspaceBytes;
    uint64_t frameWorkspace = workspace;
    std::shared_ptr<const Payload> source;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (client.retired) return MMS_E_NOT_READY;
        const auto found = batch ? sources_.end() : sources_.find(request.source);
        if (!batch && (found == sources_.end() || found->second.owner != &client)) return MMS_E_NOT_FOUND;
        if (batch && batch->info.state == MMS_SAMPLE_CANCELLED) return MMS_E_CANCELLED;
        const auto& input = batch ? batch->source : found->second.data;
        if (input->kind != Payload::Kind::SceneSource || (signedScene && !input->signedScene))
            return MMS_E_UNSUPPORTED;
        if (physics) {
#if !MMD_ORIGINAL_PROFILE
            const auto& captured = *input->sceneSource;
            if (!captured.evaluatePhysics) return MMS_E_UNSUPPORTED;
            if (captured.sceneGeneration != physics->sceneGeneration ||
                captured.sceneRevision != physics->sceneRevision) return MMS_E_STALE;
            if (physics->seeds.capacity() > workspace / sizeof(BoneScenePhysicsSeed)) return MMS_E_MEMORY;
            frameWorkspace -= physics->seeds.capacity() * sizeof(BoneScenePhysicsSeed);
#else
            return MMS_E_UNSUPPORTED;
#endif
        }
        if ((!batch && (client.handles >= kMaxHandlesPerClient || sources_.size() >= kMaxTotalHandles ||
            next_ >= kHandleLimit)) || !captureId_) return MMS_E_BUSY;
        if (client.workspaceBytes > kMaxClientWorkspaceBytes - workspace ||
            totalWorkspaceBytes_ > kMaxTotalWorkspaceBytes - workspace) return MMS_E_MEMORY;
        source = input;
        client.workspaceBytes += workspace;
        totalWorkspaceBytes_ += workspace;
        ++client.active;
    }

    std::shared_ptr<const EvaluationSceneFrameData> data;
    std::shared_ptr<Payload> payload;
    const auto result = Gateway([&]() -> MmsResult {
        const auto evaluated =
#if !MMD_ORIGINAL_PROFILE
            physics ? source->sceneSource->evaluatePhysics(time, bound, frameWorkspace, data, &physics->seeds) :
#endif
            source->sceneSource->evaluate(time, bound, workspace, data);
        if (evaluated != MMS_OK) return evaluated;
        if (!data || !data.use_count() || !data->models || !data->models.use_count() || !data->sample) return MMS_E_FAILED;
        if (source->sceneSource->meshInfo && (!data->meshVertex || data->meshVertexCounts.size() != data->models->size() || data->meshAdditionalUvCounts.size() != data->models->size())) return MMS_E_FAILED;
        if (!source->sceneSource->meshInfo && (data->meshVertex || !data->meshVertexCounts.empty() || !data->meshAdditionalUvCounts.empty())) return MMS_E_FAILED;
        const auto& materialIds=source->sceneSource->materialIds;
        if(materialIds) {
            if(!data->material || !data->materialIds || data->materialIds.get()!=materialIds.get() ||
               data->materialIds.owner_before(materialIds) || materialIds.owner_before(data->materialIds))return MMS_E_FAILED;
        } else if(data->material || data->materialIds) return MMS_E_FAILED;
        const auto& identities = source->sceneSource->models;
        // Matching contents alone cannot establish the same frozen capture.
        // Check both address and shared ownership, without copying that lease.
        if (data->models.get() != identities.get() || data->models.owner_before(identities) ||
            identities.owner_before(data->models)) return MMS_E_FAILED;
        if (source->sceneSource->meshInfo) {
            for (uint32_t i=0;i<identities->size();++i) {
                MmsEvaluationMeshInfoV1 info{};
                const auto status=source->sceneSource->meshInfo(i,info);
                if (status!=MMS_OK) return status;
                if (!ValidMeshInfo(info,(*identities)[i].object) || info.vertexCount!=data->meshVertexCounts[i] || info.additionalUvCount!=data->meshAdditionalUvCounts[i]) return MMS_E_FAILED;
            }
        }
        if (data->visibility.size() != identities->size()) return MMS_E_FAILED;
        uint64_t verified = sizeof(EvaluationSceneFrameData);
        const auto measured = SceneModelBytes(*data->models, verified);
        if (measured != MMS_OK) return measured;
        if (!AddBytes(verified, data->visibility.capacity(), sizeof(uint8_t))) return MMS_E_MEMORY;
        if (!AddBytes(verified, data->meshVertexCounts.capacity(), sizeof(uint32_t))) return MMS_E_MEMORY;
        if (!AddBytes(verified, data->meshAdditionalUvCounts.capacity(), sizeof(uint32_t))) return MMS_E_MEMORY;
        if (data->materialIds) {
            const auto size=SceneMaterialBytes(*data->materialIds,verified);if(size!=MMS_OK)return size;
        }
        if (data->retainedBytes < verified) return MMS_E_FAILED;
        uint64_t charge = data->retainedBytes;
        if (!AddBytes(charge, 1, sizeof(Payload)) || !AddBytes(charge, 2, kIndexNodeBytes) ||
            charge > bound || charge > frameWorkspace) return MMS_E_MEMORY;
        payload = std::make_shared<Payload>();
        payload->kind = Payload::Kind::SceneFrame;
        payload->sceneFrame = data;
        payload->captureId = source->captureId;
        payload->hostRevision = source->hostRevision;
        payload->sceneGeneration = source->sceneSource->sceneGeneration;
        payload->sceneRevision = source->sceneSource->sceneRevision;
        payload->bytes = charge;
        payload->time = normalized;
        payload->flags = MMS_EVALUATION_SCENE_SKELETON;

        std::lock_guard<std::mutex> lock(mutex_);
        if (client.retired) return MMS_E_NOT_READY;
        if (batch && batch->info.state == MMS_SAMPLE_CANCELLED) return MMS_E_CANCELLED;
        if ((!batch && (client.handles >= kMaxHandlesPerClient || sources_.size() >= kMaxTotalHandles ||
            next_ >= kHandleLimit)) || !captureId_) return MMS_E_BUSY;
        if (charge > kMaxClientBytes || client.bytes > kMaxClientBytes - charge ||
            charge > kMaxTotalBytes || totalBytes_ > kMaxTotalBytes - charge) return MMS_E_MEMORY;
        payload->frameId = captureId_;
        if (batch) {
            // Private references never occupy public handle slots. Each one
            // holds a pin until DestroySamples retires it through FinishMeshRead.
            batch->items[batch->info.completed].frame = payload;
            ++client.active;
        } else {
            if (!sources_.emplace(next_, Entry{&client, payload}).second) return MMS_E_FAILED;
            *out = next_++;
            ++client.handles;
        }
        ++captureId_;
        client.bytes += charge;
        totalBytes_ += charge;
        payload.reset();
        data.reset();
        return MMS_OK;
    });
    // Unpublished candidates can own host closures. Destroy them outside the
    // mutex while the source, admission pin and workspace remain charged.
    payload.reset();
    data.reset();
    FinishMeshRead(source,client,workspace);
    return result;
}

MmsResult EvaluationStore::EvaluatePhysicsFrame(Client& client, const MmsEvaluationFrameQueryV1* query,
    MmsHandle* out, const physics_simulation::PoseInputs& inputs) {
    return EvaluateFrame(client, query, out, Valid(query) && query->time.numerator < 0, &inputs);
}

MmsResult EvaluationStore::InspectPhysicsBakeSource(Client& client, MmsHandle handle, uint64_t generation,
    uint64_t revision, bool needsSigned, std::shared_ptr<const EvaluationSceneModels>& models) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (client.retired) return MMS_E_NOT_READY;
    const auto found = sources_.find(handle);
    if (found == sources_.end() || found->second.owner != &client) return MMS_E_NOT_FOUND;
    const auto& data = *found->second.data;
    if (data.kind != Payload::Kind::SceneSource || !data.sceneSource->evaluatePhysics ||
        (needsSigned && !data.signedScene)) return MMS_E_UNSUPPORTED;
    if (data.sceneSource->sceneGeneration != generation || data.sceneSource->sceneRevision != revision)
        return MMS_E_STALE;
    models = data.sceneSource->models;
    return MMS_OK;
}

MmsResult EvaluationStore::ReadBakedBoneKey(Client& client, MmsHandle handle,
    uint32_t model, uint32_t bone, MmsBoneMotionKeyV1* out) {
    if (!out) return MMS_E_ARGUMENT;
    std::lock_guard<std::mutex> lock(mutex_);
    if (client.retired) return MMS_E_NOT_READY;
    const auto found = sources_.find(handle);
    if (found == sources_.end() || found->second.owner != &client) return MMS_E_NOT_FOUND;
    const auto& payload = *found->second.data;
    if (payload.kind != Payload::Kind::SceneFrame || !payload.sceneFrame->readBakedBoneKey)
        return MMS_E_UNSUPPORTED;
    // The stored fraction is normalized. Exactly integral timeline frames
    // have a denominator dividing 30 and their product fits a signed frame.
    if (30 % payload.time.denominator != 0) return MMS_E_ARGUMENT;
    MmsBoneMotionKeyV1 value{};
    const auto result = payload.sceneFrame->readBakedBoneKey(model, bone, value);
    if (result != MMS_OK) return result;
    value.frame = static_cast<int32_t>(payload.time.numerator * (30 / int64_t(payload.time.denominator)));
    *out = value;
    return MMS_OK;
}

MmsResult EvaluationStore::DescribeFrame(Client& client, MmsHandle frame, MmsEvaluationFrameInfoV1* out) {
    if (!out) return MMS_E_ARGUMENT;
    std::lock_guard<std::mutex> lock(mutex_);
    if (client.retired) return MMS_E_NOT_READY;
    const auto found = sources_.find(frame);
    if (found == sources_.end() || found->second.owner != &client) return MMS_E_NOT_FOUND;
    const auto& payload = *found->second.data;
    if (payload.kind != Payload::Kind::SceneFrame) return MMS_E_UNSUPPORTED;
    MmsEvaluationFrameInfoV1 value{};
    value.h = Header<MmsEvaluationFrameInfoV1>();
    value.captureId = payload.captureId;
    value.frameId = payload.frameId;
    value.hostRevision = payload.hostRevision;
    value.retainedBytes = payload.bytes;
    value.time = payload.time;
    value.modelCount = static_cast<uint32_t>(payload.sceneFrame->models->size());
    value.flags = MMS_EVALUATION_SCENE_SKELETON;
    *out = value;
    return MMS_OK;
}

MmsResult EvaluationStore::FrameModelAt(Client& client, MmsHandle frame, uint32_t index, MmsEvaluationSceneModelV1* out) {
    if (!out) return MMS_E_ARGUMENT;
    std::lock_guard<std::mutex> lock(mutex_);
    if (client.retired) return MMS_E_NOT_READY;
    const auto found = sources_.find(frame);
    if (found == sources_.end() || found->second.owner != &client) return MMS_E_NOT_FOUND;
    const auto& payload = *found->second.data;
    if (payload.kind != Payload::Kind::SceneFrame) return MMS_E_UNSUPPORTED;
    const auto& models = *payload.sceneFrame->models;
    if (index >= models.size()) return MMS_E_NOT_FOUND;
    MmsEvaluationSceneModelV1 value{};
    value.h = Header<MmsEvaluationSceneModelV1>();
    value.object = models[index].object;
    value.boneCount = static_cast<uint32_t>(models[index].bones.size());
    value.flags = MMS_EVALUATION_SCENE_VISIBILITY_VALID;
    value.visibility = payload.sceneFrame->visibility[index];
    *out = value;
    return MMS_OK;
}

MmsResult EvaluationStore::ReadBonePose(Client& client, MmsHandle frame, uint32_t model, uint32_t bone,
    MmsEvaluationScenePoseV1* out) {
    if (!out) return MMS_E_ARGUMENT;
    std::shared_ptr<const Payload> payload;
    MmsId identity{};
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (client.retired) return MMS_E_NOT_READY;
        const auto found = sources_.find(frame);
        if (found == sources_.end() || found->second.owner != &client) return MMS_E_NOT_FOUND;
        const auto& candidate = found->second.data;
        if (candidate->kind != Payload::Kind::SceneFrame) return MMS_E_UNSUPPORTED;
        const auto& models = *candidate->sceneFrame->models;
        if (model >= models.size() || bone >= models[model].bones.size()) return MMS_E_NOT_FOUND;
        identity = models[model].bones[bone];
        payload = candidate;
        ++client.active;
    }
    MmsEvaluationScenePoseV1 value{};
    const auto result = Gateway([&]() -> MmsResult {
        const auto sampled = payload->sceneFrame->sample(model, bone, value);
        if (sampled != MMS_OK) return sampled;
        if (value.reserved) return MMS_E_FAILED;
        for (float n : value.rigid) if (!std::isfinite(n)) return MMS_E_FAILED;
        for (float n : value.scaled) if (!std::isfinite(n)) return MMS_E_FAILED;
        for (float n : value.attachmentBefore) if (!std::isfinite(n)) return MMS_E_FAILED;
        for (float n : value.attachmentAfter) if (!std::isfinite(n)) return MMS_E_FAILED;
        for (float n : value.jointPosition) if (!std::isfinite(n)) return MMS_E_FAILED;
        value.h = Header<MmsEvaluationScenePoseV1>();
        value.bone = identity;
        return MMS_OK;
    });
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (result == MMS_OK) *out = value;
    }
    FinishMeshRead(payload,client,0);
    return result;
}

MmsResult EvaluationStore::ReadBonePoses(Client& client, MmsHandle frame, uint32_t model,
    uint32_t first, uint32_t count, MmsEvaluationScenePoseV1* out) {
    if (count && !out) return MMS_E_ARGUMENT;
    std::shared_ptr<const Payload> payload;
    const std::vector<MmsId>* bones = nullptr;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (client.retired) return MMS_E_NOT_READY;
        const auto found = sources_.find(frame);
        if (found == sources_.end() || found->second.owner != &client) return MMS_E_NOT_FOUND;
        const auto& candidate = found->second.data;
        if (candidate->kind != Payload::Kind::SceneFrame) return MMS_E_UNSUPPORTED;
        const auto& models = *candidate->sceneFrame->models;
        if (model >= models.size()) return MMS_E_NOT_FOUND;
        const auto boneCount = static_cast<uint32_t>(models[model].bones.size());
        if (first > boneCount || count > boneCount - first) return MMS_E_NOT_FOUND;
        if (!count) return MMS_OK;
        bones = &models[model].bones;
        payload = candidate;
        ++client.active;
    }
    std::vector<MmsEvaluationScenePoseV1> values;
    const auto result = Gateway([&]() -> MmsResult {
        values.resize(count);
        for (uint32_t i = 0; i < count; ++i) {
            MmsEvaluationScenePoseV1& value = values[i];
            const auto sampled = payload->sceneFrame->sample(model, first + i, value);
            if (sampled != MMS_OK) return sampled;
            if (value.reserved) return MMS_E_FAILED;
            for (float n : value.rigid) if (!std::isfinite(n)) return MMS_E_FAILED;
            for (float n : value.scaled) if (!std::isfinite(n)) return MMS_E_FAILED;
            for (float n : value.attachmentBefore) if (!std::isfinite(n)) return MMS_E_FAILED;
            for (float n : value.attachmentAfter) if (!std::isfinite(n)) return MMS_E_FAILED;
            for (float n : value.jointPosition) if (!std::isfinite(n)) return MMS_E_FAILED;
            value.h = Header<MmsEvaluationScenePoseV1>();
            value.bone = (*bones)[first + i];
        }
        return MMS_OK;
    });
    if (result == MMS_OK) std::memcpy(out, values.data(), sizeof(MmsEvaluationScenePoseV1) * count);
    FinishMeshRead(payload, client, 0);
    return result;
}

MmsResult EvaluationStore::SampleBones(Client& client, MmsHandle source, const MmsId* bones,
    uint32_t count, MmsTime time, MmsBoneChannelsV1* out) {
    if (count && (!bones || !out)) return MMS_E_ARGUMENT;
    double frame = 0;
    if (!FrameTime(time, frame)) return MMS_E_ARGUMENT;
    std::shared_ptr<const Payload> payload;
    std::vector<uint32_t> indices;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (client.retired) return MMS_E_NOT_READY;
        const auto found = sources_.find(source);
        if (found == sources_.end() || found->second.owner != &client) return MMS_E_NOT_FOUND;
        const auto& candidate = found->second.data;
        if (candidate->kind != Payload::Kind::Channels) return MMS_E_UNSUPPORTED;
        if (!(candidate->flags & MMS_EVALUATION_CAP_BONE_CHANNELS)) return MMS_E_UNSUPPORTED;
        if (!count) return MMS_OK;
        indices.resize(count);
        for (uint32_t i = 0; i < count; ++i) {
            const auto located = candidate->index.find(bones[i]);
            if (located == candidate->index.end()) return MMS_E_NOT_FOUND;
            if (!(candidate->data->bones[located->second].flags & MMS_EVALUATION_BONE_LOCAL))
                return MMS_E_UNSUPPORTED;
            indices[i] = located->second;
        }
        payload = candidate;
        ++client.active;
    }
    std::vector<MmsBoneChannelsV1> values;
    const MmsResult result = Gateway([&]() -> MmsResult {
        values.resize(count);
        for (uint32_t i = 0; i < count; ++i) {
            MmsBoneChannelsV1 produced{};
            const MmsResult sampled = payload->data->sample(indices[i], frame, produced);
            if (sampled != MMS_OK) return sampled;
            for (float channel : produced.position) if (!std::isfinite(channel)) return MMS_E_FAILED;
            for (float channel : produced.rotation) if (!std::isfinite(channel)) return MMS_E_FAILED;
            for (float channel : produced.scale) if (!std::isfinite(channel)) return MMS_E_FAILED;
            if (produced.flags & ~static_cast<uint32_t>(MMS_EVALUATION_PHYSICS_DISABLED)) return MMS_E_FAILED;
            if (produced.reserved) return MMS_E_FAILED;
            produced.h = Header<MmsBoneChannelsV1>();
            produced.reserved = 0;
            values[i] = produced;
        }
        return MMS_OK;
    });
    if (result == MMS_OK) std::memcpy(out, values.data(), sizeof(MmsBoneChannelsV1) * count);
    FinishMeshRead(payload, client, 0);
    return result;
}

MmsResult EvaluationStore::SampleMorphs(Client& client, MmsHandle source, const MmsId* morphs,
    uint32_t count, MmsTime time, MmsMorphWeightV1* out) {
    if (count && (!morphs || !out)) return MMS_E_ARGUMENT;
    double frame = 0;
    if (!FrameTime(time, frame)) return MMS_E_ARGUMENT;
    std::shared_ptr<const Payload> payload;
    std::vector<uint32_t> indices;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (client.retired) return MMS_E_NOT_READY;
        const auto found = sources_.find(source);
        if (found == sources_.end() || found->second.owner != &client) return MMS_E_NOT_FOUND;
        const auto& candidate = found->second.data;
        if (candidate->kind != Payload::Kind::Channels) return MMS_E_UNSUPPORTED;
        if (!(candidate->flags & MMS_EVALUATION_CAP_MORPH_WEIGHTS)) return MMS_E_UNSUPPORTED;
        if (!count) return MMS_OK;
        indices.resize(count);
        for (uint32_t i = 0; i < count; ++i) {
            const auto located = candidate->morphIndex.find(morphs[i]);
            if (located == candidate->morphIndex.end()) return MMS_E_NOT_FOUND;
            indices[i] = located->second;
        }
        payload = candidate;
        ++client.active;
    }
    std::vector<MmsMorphWeightV1> values;
    const MmsResult result = Gateway([&]() -> MmsResult {
        values.resize(count);
        for (uint32_t i = 0; i < count; ++i) {
            MmsMorphWeightV1 produced{};
            const MmsResult sampled = payload->data->sampleMorph(indices[i], frame, produced);
            if (sampled != MMS_OK) return sampled;
            if (!std::isfinite(produced.value)) return MMS_E_FAILED;
            if (produced.reserved) return MMS_E_FAILED;
            produced.h = Header<MmsMorphWeightV1>();
            produced.reserved = 0;
            values[i] = produced;
        }
        return MMS_OK;
    });
    if (result == MMS_OK) std::memcpy(out, values.data(), sizeof(MmsMorphWeightV1) * count);
    FinishMeshRead(payload, client, 0);
    return result;
}

bool CopyBoneCurveKey(const animation_curve::Key& key, MmsBoneCurveKeyV1& out) noexcept {
    // The internal Step and Linear enumerators have the opposite order.
    switch (key.interpolation) {
    case animation_curve::Interpolation::Linear: out.interpolation = MMS_BONE_CURVE_LINEAR; break;
    case animation_curve::Interpolation::Step: out.interpolation = MMS_BONE_CURVE_STEP; break;
    case animation_curve::Interpolation::Bezier: out.interpolation = MMS_BONE_CURVE_BEZIER; break;
    default: return false;
    }
    switch (key.tangent) {
    case animation_curve::Tangent::Free: out.tangent = MMS_BONE_TANGENT_FREE; break;
    case animation_curve::Tangent::Aligned: out.tangent = MMS_BONE_TANGENT_ALIGNED; break;
    case animation_curve::Tangent::Flat: out.tangent = MMS_BONE_TANGENT_FLAT; break;
    case animation_curve::Tangent::Linear: out.tangent = MMS_BONE_TANGENT_LINEAR; break;
    case animation_curve::Tangent::Automatic: out.tangent = MMS_BONE_TANGENT_AUTOMATIC; break;
    default: return false;
    }
    if (key.frame < 0 || key.frame > frame_limits::maximum ||
        !std::isfinite(key.value) || !std::isfinite(key.inSlope) || !std::isfinite(key.outSlope) ||
        !(key.inWeight >= .0001 && key.inWeight <= .9999 && key.outWeight >= .0001 && key.outWeight <= .9999))
        return false;
    out.frame = key.frame;
    out.value = key.value;
    out.inSlope = key.inSlope;
    out.outSlope = key.outSlope;
    out.inWeight = key.inWeight;
    out.outWeight = key.outWeight;
    return true;
}

namespace {
MmsResult ReadBoneCurves(const EvaluationData& data, uint32_t index, bool page, void* out) {
    const auto bone = data.bones[index].id;
    bool quaternion = false;
    const auto* tracks = data.boneCurves(index, quaternion);
    if (!page) {
        MmsBoneCurveInfoV1 info{Header<MmsBoneCurveInfoV1>(), bone};
        if (tracks) {
            info.flags = MMS_BONE_CURVE_AUTHORED | (quaternion ? MMS_BONE_CURVE_QUATERNION : 0u);
            for (unsigned i = 0; i < tracks->size(); ++i) {
                const auto& lane = (*tracks)[i];
                if (lane.keys.empty() || lane.keys.front().frame || lane.keys.size() > INT32_MAX)
                    return MMS_E_FAILED;
                if (lane.discrete) info.flags |= 1u << (MMS_BONE_CURVE_DISCRETE_SHIFT + i);
                info.keyCounts[i] = static_cast<uint32_t>(lane.keys.size());
            }
        }
        if (out) std::memcpy(out, &info, sizeof(info));
        return MMS_OK;
    }
    if (!tracks) return MMS_E_UNSUPPORTED;
    if (!out) return MMS_OK;
    MmsBoneCurvePageV1 result{};
    std::memcpy(&result, out, offsetof(MmsBoneCurvePageV1, keyCount));
    if (Empty(result.bone) || result.axis >= tracks->size()) return MMS_E_ARGUMENT;
    if (!Same(result.bone, bone)) return MMS_E_STALE;
    const auto& lane = (*tracks)[result.axis];
    const auto& keys = lane.keys;
    if (keys.empty() || keys.front().frame || keys.size() > INT32_MAX) return MMS_E_FAILED;
    if (result.firstKey > keys.size()) return MMS_E_ARGUMENT;
    result.totalKeys = static_cast<uint32_t>(keys.size());
    result.keyCount = (std::min)(result.totalKeys - result.firstKey, MMS_BONE_CURVE_PAGE_SIZE);
    for (uint32_t i = 0; i < result.keyCount; ++i) {
        const auto at = result.firstKey + i;
        if (!CopyBoneCurveKey(keys[at], result.keys[i])) return MMS_E_FAILED;
        if (at && (keys[at - 1].frame >= keys[at].frame ||
            !(keys[at - 1].outWeight + keys[at].inWeight <= .9999))) return MMS_E_FAILED;
    }
    std::memcpy(out, &result, sizeof(result));
    return MMS_OK;
}

MmsResult ReadSignedBoneValues(const BoneMotionData& motion, uint32_t index, void* out) {
    if (index >= motion.keys.size()) return MMS_E_NOT_FOUND;
    const auto& key = motion.keys[index];
    if (key.frame >= 0) return MMS_E_UNSUPPORTED;
    const auto next = std::upper_bound(motion.tracks.begin(), motion.tracks.end(), index,
        [](uint32_t i, const auto& track) { return i < track.firstKey; });
    if (next == motion.tracks.begin()) return MMS_E_FAILED;
    const auto& track = *std::prev(next);
    if (index - track.firstKey >= track.keyCount) return MMS_E_FAILED;

    const auto& authors = motion.negativeAuthors;
    const auto it = std::lower_bound(authors.begin(), authors.end(), index,
        [](const auto& entry, uint32_t i) { return entry.keyIndex < i; });
    const auto* curves = it != authors.end() && it->keyIndex == index ? it->data->Author().get() : nullptr;
    if (curves && !curves->Data().valueOverrides) return MMS_E_UNSUPPORTED;
    if (!out) return MMS_OK;

    MmsSignedBoneValuesV1 result{{sizeof(MmsSignedBoneValuesV1), 1, 0}, track.bone, index, key.frame};
    if (curves) {
        // Never borrow the last key of the preceding bone. A retained author
        // can still exist after a paste or after deleting its predecessor.
        const auto* left = index > track.firstKey ? &motion.keys[index - 1] : nullptr;
        negative_frames::sampling::Values a{}, b{};
        if (left) std::copy_n(left->position, 3, a.begin());
        std::copy_n(key.position, 3, b.begin());
        for (const auto& lane : curves->Data().lanes) {
            if (lane.index >= 3 || lane.track.keys.size() != 2) return MMS_E_FAILED;
            const auto& first = lane.track.keys.front();
            const auto& last = lane.track.keys.back();
            result.axes[lane.index] = {first.frame, last.frame, first.value, last.value,
                first.outWeight, first.outSlope, last.inWeight, last.inSlope};
            result.storedAxes |= 1u << lane.index;
            if (left && negative_frames::sampling::detail::MatchesInterval(
                    *curves, lane, left->frame, key.frame, a, b))
                result.activeAxes |= 1u << lane.index;
        }
    }
    std::memcpy(out, &result, sizeof(result));
    return MMS_OK;
}
} // namespace

MmsResult EvaluationStore::QueryData(Client& client, MmsHandle handle, uint32_t objectIndex,
    MmsString dataId, void* outStruct, uint32_t outSize) {
    if (!dataId.data || !dataId.bytes) return MMS_E_ARGUMENT;
    if ((outStruct == nullptr) != (outSize == 0)) return MMS_E_ARGUMENT;
    if (outStruct) {
        if (outSize < sizeof(MmsHeader)) return MMS_E_ARGUMENT;
        MmsHeader header{};
        std::memcpy(&header, outStruct, sizeof(header));
        if (header.size != outSize) return MMS_E_ARGUMENT;
        if (header.major != 1 || header.minor != 0) return MMS_E_VERSION;
    }
    const auto matches = [&](const auto& name) {
        return dataId.bytes == sizeof(name) - 1 && !std::memcmp(dataId.data, name, sizeof(name) - 1);
    };
    const bool page = matches(MMS_EVALUATION_DATA_BONE_CURVE_KEYS);
    std::shared_ptr<const Payload> payload;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (client.retired) return MMS_E_NOT_READY;
        const auto found = sources_.find(handle);
        if (found == sources_.end() || found->second.owner != &client) return MMS_E_NOT_FOUND;
        const auto& source = found->second.data;
        if (source->kind != Payload::Kind::Channels) return MMS_E_UNSUPPORTED;
        if (matches(MMS_EVALUATION_DATA_SIGNED_BONE_VALUES)) {
            if (source->flags != kEvaluationBoneMotion) return MMS_E_UNSUPPORTED;
            if (outStruct && outSize != sizeof(MmsSignedBoneValuesV1)) return MMS_E_ARGUMENT;
            return ReadSignedBoneValues(*source->data->motion, objectIndex, outStruct);
        }
        if ((!page && !matches(MMS_EVALUATION_DATA_BONE_CURVES)) ||
            !(source->flags & MMS_EVALUATION_CAP_BONE_CHANNELS) || !source->data->boneCurves)
            return MMS_E_UNSUPPORTED;
        if (objectIndex >= source->boneCount) return MMS_E_NOT_FOUND;
        if (outStruct && outSize != (page ? sizeof(MmsBoneCurvePageV1) : sizeof(MmsBoneCurveInfoV1)))
            return MMS_E_ARGUMENT;
        payload = source;
        ++client.active;
    }
    // The host callback and page conversion must not serialize other clients.
    const auto result = Gateway([&] { return ReadBoneCurves(*payload->data, objectIndex, page, outStruct); });
    FinishMeshRead(payload, client, 0);
    return result;
}

MmsResult EvaluationStore::FrameImpulse(Client& client, MmsHandle frame, uint32_t model, uint32_t index,
    MmsEvaluationImpulseV1* out, uint32_t* count) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (client.retired) return MMS_E_NOT_READY;
    const auto found = sources_.find(frame);
    if (found == sources_.end() || found->second.owner != &client) return MMS_E_NOT_FOUND;
    const auto& payload = *found->second.data;
    if (payload.kind != Payload::Kind::SceneFrame || !payload.sceneFrame->readImpulse) return MMS_E_UNSUPPORTED;
    return payload.sceneFrame->readImpulse(model, index, out, count);
}

MmsResult EvaluationStore::UsePhysicsFrame(Client& client, MmsHandle handle, uint64_t generation,
    uint64_t revision, const std::function<MmsResult(const EvaluationSceneFrameData&)>& visit) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (client.retired) return MMS_E_NOT_READY;
    const auto found = sources_.find(handle);
    if (found == sources_.end() || found->second.owner != &client) return MMS_E_NOT_FOUND;
    const auto& payload = *found->second.data;
    if (payload.kind != Payload::Kind::SceneFrame || !payload.sceneFrame->readImpulse) return MMS_E_UNSUPPORTED;
    if (payload.sceneGeneration != generation || payload.sceneRevision != revision) return MMS_E_STALE;
    return visit(*payload.sceneFrame);
}

MmsResult EvaluationStore::Retain(Client& client, MmsHandle source, MmsHandle* out) {
    if (!out) return MMS_E_ARGUMENT;
    return Gateway([&]() -> MmsResult {
        std::lock_guard<std::mutex> lock(mutex_);
        if (client.retired) return MMS_E_NOT_READY;
        const auto found = sources_.find(source);
        if (found == sources_.end() || found->second.owner != &client) return MMS_E_NOT_FOUND;
        if (client.handles >= kMaxHandlesPerClient || sources_.size() >= kMaxTotalHandles) return MMS_E_BUSY;
        if (next_ >= kHandleLimit) return MMS_E_BUSY;
        const auto payload = found->second.data;
        const MmsHandle handle = next_;
        // The retained handle shares the payload, so it adds no byte charge.
        if (!sources_.emplace(handle, Entry{&client, payload}).second) return MMS_E_FAILED;
        next_ = handle + 1;
        ++client.handles;
        *out = handle;
        return MMS_OK;
    });
}

MmsResult EvaluationStore::Release(Client& client, MmsHandle source) {
    return Gateway([&]() -> MmsResult {
        std::shared_ptr<const Payload> payload;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            // Release remains available after Retire. Keep an admission pin
            // until a final host-owned payload has finished destruction.
            const auto found = sources_.find(source);
            if (found == sources_.end() || found->second.owner != &client) return MMS_E_NOT_FOUND;
            payload = found->second.data;
            sources_.erase(found);
            if (client.handles) --client.handles;
            ++client.active;
        }
        FinishMeshRead(payload, client, 0);
        return MMS_OK;
    });
}

}
