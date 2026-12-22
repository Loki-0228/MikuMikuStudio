#pragma once
#include "mikumikustudio/build_profile.hpp"
#if !MMD_ORIGINAL_PROFILE
#include "shared_history.hpp"
#include <array>
#include <cstdint>
#include <map>
#include <utility>
#include <vector>
namespace mikumikustudio { class MMDApp; }
namespace mikumikustudio::curve_host {
enum class Kind;
class TrackAuthoring;
struct NativeKeyView;
// Implemented alongside TrackAuthoring, where its private seed/target storage
// is visible. Read-only and allocation-free; requires frozen RetimingFrames.
// Bound one fixed-root deletion or keepAllFrames monotone move preparation,
// plus its owned target and Sample
// scratch, from actual channel/key/interval/string capacities and map entries.
// Include container growth and coexistence of old/new buffers; do not include
// the borrowed native view/map or the already retained source record. Failure
// leaves bytes unchanged. Unknown storage/overflow must fail, never guess.
MmsResult MeasureGlobalDeletionRetimingPreparation(const TrackAuthoring&,
    const NativeKeyView&,const std::vector<std::pair<int,int>>& frameMap,
    bool forward,std::uint32_t resetRootChannels,std::uint64_t& bytes, bool keepAllFrames = false) noexcept;
}
namespace mikumikustudio::plugins {
class RetainedSceneObject;
struct CameraMotionRangeKey;
struct LegacyCameraKeySlot;
struct EnvironmentMotionRangeKey;
struct AccessoryMotionRangeKey {
    int frame;
    std::array<double,12> values;
};
using GlobalDeletionObjects=std::vector<std::shared_ptr<RetainedSceneObject>>;
using GlobalDeletionOwnerVisitor=void(*)(void*,const std::shared_ptr<RetainedSceneObject>&);
// Implemented alongside RetainedSceneObject. Read-only, allocation-free bound
// for acquiring an already identified model's holder at this slot, including
// registry/control blocks and physics bookkeeping snapshots. Existing shared
// owners need no new allocation charge. Missing identity returns NOT_READY;
// preparation cannot register permanent identities. Failure leaves bytes unchanged.
MmsResult MeasureGlobalDeletionParentPreparation(MMDApp&,unsigned slot,
    std::uint64_t& bytes) noexcept;
// Per-preparation target values in native pose units (camera/accessory angles
// are radians; gravity lane 5 retains the complete native mode word). A signed
// aggregate uses these before publication to evaluate its final negative pose.
struct GlobalDeletionTarget {
    curve_host::Kind kind;
    unsigned slot;
    const void* object;
    std::array<double,12> zeroPose;
};
class PreparedGlobalKeyDeletion : public PreparedHistoryChange {
public:
    virtual MMDApp* OwnerApp() const noexcept = 0;
    virtual const std::vector<GlobalDeletionTarget>& ZeroTargets() const noexcept = 0;
    // Complete candidate holders, including pose parents acquired after the
    // record was planned. Borrowed, deduplicated list; accessor never allocates.
    virtual const GlobalDeletionObjects& RetainedObjects() const noexcept = 0;
    void VisitRetainedOwners(void* context,GlobalDeletionOwnerVisitor visit)const{
        for(const auto& owner:RetainedObjects())visit(context,owner);
    }
    template<class Visitor>void VisitRetainedOwners(Visitor&& visit)const{
        for(const auto& owner:RetainedObjects())visit(owner);
    }
};
class GlobalKeyDeletion : public HistoryChange {
public:
    // RetainedBytes includes reference-container storage, but not these
    // holders' private bookkeeping. Visit all participants with one shared
    // MeasureBookkeeping collector and guard it with CoversBookkeeping. Also
    // visit prepared holders for new pose parents. Do not charge scene-resident
    // model/mesh/Bullet resources again.
    virtual const GlobalDeletionObjects& RetainedObjects() const noexcept = 0;
    void VisitRetainedOwners(void* context,GlobalDeletionOwnerVisitor visit)const{
        for(const auto& owner:RetainedObjects())visit(context,owner);
    }
    template<class Visitor>void VisitRetainedOwners(Visitor&& visit)const{
        for(const auto& owner:RetainedObjects())visit(owner);
    }
    // Only for a coordinated signed transaction. At a negative playhead this
    // publishes keys/authoring/cursors, leaving final pose publication to the
    // aggregate. Its guards still use the real signed playhead and live pose.
    // Ordinary Prepare retains the nonnegative-playhead contract.
    virtual MmsResult PrepareSigned(bool forward,
        std::unique_ptr<PreparedGlobalKeyDeletion>&) noexcept = 0;
    // Owning UI thread, with native edits/teardown excluded. The coordinator
    // has already charged every retained participant. Debit this shared budget
    // for positive candidate storage and preparation scratch before passing it
    // to the next participant. The charge conservatively sums measured stages
    // (released scratch is not refunded); it is not a process heap/RSS bound.
    // On failure out is null and remainingBytes and the live source are intact.
    // Planning, retained records/holders and post-publication work are excluded.
    virtual MmsResult PrepareSignedBudgeted(bool forward,std::uint64_t& remainingBytes,
        std::unique_ptr<PreparedGlobalKeyDeletion>&) noexcept = 0;
};
// Five global key families, including every selected accessory. One detached
// explicit transaction. No live mark staging, legacy write, seek or UI call.
// Current-frame fallback applies only when there are no explicit marks and
// only to selected timeline rows at a nonzero current frame.
MmsResult PlanGlobalKeyDeletion(MMDApp&,std::shared_ptr<HistoryChange>&,
    bool selectedAtCurrentFrame=false) noexcept;
// No bound command uses this until both signed halves can publish atomically.
// Current-frame fallback never selects a native key at a negative playhead.
MmsResult PlanSignedGlobalKeyDeletion(MMDApp&,std::shared_ptr<GlobalKeyDeletion>&,
    bool selectedAtCurrentFrame=false) noexcept;
// Detached positive-storage participant for a coordinated timeline gesture.
// Moves marked non-root rows by exactly offset, preserves native bytes/marks
// and authored intervals, and rejects collisions or destinations outside 1..max.
// Never clamps each family independently. Zero roots remain unchanged. Signed
// preparation defers negative-playhead pose evaluation to the outer aggregate;
// the retained-owner and preparation-budget contract above applies unchanged.
MmsResult PlanSignedGlobalKeyMove(MMDApp&, int offset,
    std::shared_ptr<GlobalKeyDeletion>&) noexcept;
// Keep positive keys in their source slots, even when another selected key
// moves onto their previous frame. Zero denotes a key from the negative side.
struct SignedEnvironmentTimelineKey {
    int frame;
    std::array<double, 6> values;
    std::uint8_t selected;
    unsigned sourceSlot{};
};
struct SignedCameraTimelineKey {
    int frame;
    // Native position, radians, distance, FOV, perspective and parent fields.
    std::array<double, 11> values;
    // Native interpolation[4][6] in row-major order.
    std::array<std::uint8_t, 24> controls;
    std::uint8_t selected;
    unsigned sourceSlot{};
};
// Track order is light, self-shadow, gravity. Every row has a positive frame.
using EnvironmentTimelineRows = std::array<std::vector<SignedEnvironmentTimelineKey>, 3>;
struct SignedAccessoryTimelineKey {
    int frame;
    std::array<double, 12> values;
    std::uint8_t selected;
    unsigned sourceSlot{};
};
// An empty vector still identifies a participating slot whose last key
// moved across zero. Slots, not visible row numbers, own these tracks.
using AccessoryTimelineRows = std::map<unsigned, std::vector<SignedAccessoryTimelineKey>>;
struct SignedEnvironmentMove {
    EnvironmentTimelineRows rows;
    AccessoryTimelineRows accessories;
    std::array<bool, 3> tracks{};
    std::vector<SignedCameraTimelineKey> cameraRows;
    bool cameraTrack = false;
    std::vector<int> zeroOffsets;
    std::int64_t minOffset = INT32_MIN;
    std::int64_t maxOffset = INT32_MAX;
};
// Adds selected positive camera and environment tracks to those already marked
// by the negative side.
MmsResult CaptureEnvironmentTimelineRows(MMDApp&, SignedEnvironmentMove&) noexcept;
// Each active target contains the complete positive track above its fixed root.
// A non-null camera target participates even when it has no positive rows.
MmsResult PlanPositiveEnvironmentTimelineMove(MMDApp&, const EnvironmentTimelineRows& target,
    const std::array<bool, 3>& tracks, std::uint64_t byteLimit, std::shared_ptr<GlobalKeyDeletion>&,
    const std::vector<SignedCameraTimelineKey>* camera, const AccessoryTimelineRows& accessories) noexcept;
MmsResult PlanPositiveCameraMotionRange(MMDApp&,int first,int last,
    const std::vector<CameraMotionRangeKey>&,std::uint64_t byteLimit,std::shared_ptr<GlobalKeyDeletion>&) noexcept;
MmsResult PlanPositiveLegacyCameraSlots(MMDApp&, const std::vector<LegacyCameraKeySlot>&,
    std::uint64_t byteLimit, std::shared_ptr<GlobalKeyDeletion>&) noexcept;
MmsResult PlanPositiveEnvironmentMotionRange(MMDApp&,curve_host::Kind,int first,int last,
    const std::vector<EnvironmentMotionRangeKey>&,std::uint64_t byteLimit,std::shared_ptr<GlobalKeyDeletion>&) noexcept;
MmsResult PlanPositiveAccessoryMotionRange(MMDApp&,unsigned slot,int first,int last,
    const std::vector<AccessoryMotionRangeKey>&,std::uint64_t byteLimit,std::shared_ptr<GlobalKeyDeletion>&) noexcept;

}
#endif
