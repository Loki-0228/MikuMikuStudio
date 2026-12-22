#ifndef MMS_POSE_H
#define MMS_POSE_H
#include "plugin.h"

#define MMS_POSE_SERVICE "mms.pose"
/* MmsLocalPoseViewV1.flags */
#define MMS_POSE_HAS_EDITS 1u
/* MmsLocalBonePoseV1.flags. The position and Euler readouts currently
   use the backup. The stored local channels remain separately available. */
#define MMS_POSE_READOUT_PHYSICS 1u

/* MmsLocalBoneEditV1.components */
#define MMS_POSE_TRANSLATION_X 1u
#define MMS_POSE_TRANSLATION_Y 2u
#define MMS_POSE_TRANSLATION_Z 4u
#define MMS_POSE_ROTATION 8u
#define MMS_POSE_TAKEOVER 16u

#pragma pack(push, 8)
/* Initialize h, object and modelSlot. UINT32_MAX resolves a unique slot.
   This samples current local authoring values, including unregistered edits.
   No evaluation, selection change, key creation or snapshot lease.
   For context only, use a zero object, UINT32_MAX and no arrays. The
   returned frame, playback physics mode and revisions also work in an
   empty project. Context-only headers cannot be used for edits. */
typedef struct MmsLocalPoseViewV1 {
    MmsHeader h;
    MmsObjectRef object;
    uint64_t projectEpoch, sceneRevision;
    uint32_t modelSlot, boneCount;
    int32_t frame;
    uint32_t flags;
    int32_t physicsMode;
    uint32_t reserved;
} MmsLocalPoseViewV1;

typedef struct MmsLocalBonePoseV1 {
    float translation[3], rotation[4]; /* displacement from bind, quaternion xyzw */
    uint8_t edited, physicsDisabled, hasRigidBody, reserved;
    float backupTranslation[3], backupRotation[4]; /* raw physics backup, xyzw */
    uint32_t flags;
} MmsLocalBonePoseV1;

/* Use the stable bone ID and index returned by the same read. before is
   compared exactly, including raw flags. A change to the quaternion replaces
   all four components. Unmasked components are ignored and preserved. */
typedef struct MmsLocalBoneEditV1 {
    MmsId bone;
    uint32_t index, components;
    MmsLocalBonePoseV1 before;
    float translation[3], rotation[4];
    uint32_t reserved;
} MmsLocalBoneEditV1;

/* One model's stored nonnegative bone keys. Initialize h, object and
   modelSlot (UINT32_MAX for lookup). poolGeneration survives pool growth.
   Slots and chain links are local to this sample, not persistent IDs.
   keyCount counts reachable rows, slotCount is one past the highest slot,
   capacity is the backing pool's slot limit. No unused rows are exported. */
typedef struct MmsBoneKeySetV1 {
    MmsHeader h;
    MmsObjectRef object;
    uint64_t projectEpoch, sceneRevision, poolGeneration;
    uint32_t modelSlot, boneCount, capacity, keyCount, slotCount;
    int32_t frame;
} MmsBoneKeySetV1;

/* Bone index order, then strictly increasing frames along each chain.
   The first row for each bone occupies its root slot (slot == boneIndex).
   next == 0 ends a chain. A previous slot of zero is valid.
   selected and physicsDisabled retain their original byte values. */
typedef struct MmsRegisteredBoneKeyV1 {
    uint32_t boneIndex, slot, frame, previous, next;
    float translation[3], rotation[4];
    uint8_t interpolation[16], selected, physicsDisabled, reserved[2];
} MmsRegisteredBoneKeyV1;

/* Same sampling and slot rules as MmsBoneKeySetV1. Includes the PMD base
   track and every stored root, even if hidden from the editor. Negative
   frames live outside the pool and remain available through motion reads. */
typedef struct MmsMorphKeySetV1 {
    MmsHeader h;
    MmsObjectRef object;
    uint64_t projectEpoch, sceneRevision, poolGeneration;
    uint32_t modelSlot, morphCount, capacity, keyCount, slotCount;
    int32_t frame;
} MmsMorphKeySetV1;

/* Morph index order followed by chain order. Weight and selection are the
   stored float and byte, independent of current pose and drag preview. */
typedef struct MmsRegisteredMorphKeyV1 {
    uint32_t morphIndex, slot, frame, previous, next;
    float weight;
    uint8_t selected, reserved[3];
} MmsRegisteredMorphKeyV1;

/* Same model lookup as readBoneKeys. The weights are current local values
   in model order, distinct from registered keys and evaluated weights. */
typedef struct MmsLocalMorphViewV1 {
    MmsHeader h;
    MmsObjectRef object;
    uint64_t projectEpoch, sceneRevision, poolGeneration;
    uint32_t modelSlot, morphCount;
    int32_t frame;
    uint32_t reserved;
} MmsLocalMorphViewV1;

/* The four streams are optional independently. A track with cursor zero
   can be active, and an inactive track may retain its old cursor. */
#define MMS_POSE_HAS_BONE_CURSORS 1u
#define MMS_POSE_HAS_BONE_ACTIVE 2u
#define MMS_POSE_HAS_MORPH_CURSORS 4u
#define MMS_POSE_HAS_MORPH_ACTIVE 8u
typedef struct MmsPoseTrackStateV1 {
    uint32_t cursor; /* Raw slot bits. Not proof that a registered key exists. */
    uint8_t active;  /* Raw playback byte. */
    uint8_t reserved[3];
} MmsPoseTrackStateV1;

typedef struct MmsPoseTrackViewV1 {
    MmsHeader h;
    MmsObjectRef object;
    uint64_t projectEpoch, sceneRevision, bonePoolGeneration, morphPoolGeneration;
    uint32_t modelSlot, boneCount, morphCount;
    int32_t frame;
    uint32_t flags, reserved;
    MmsPoseTrackStateV1 display; /* Display/IK playback state, even on a header-only read. */
    uint64_t displayPoolGeneration; /* Zero if there is no registered display pool. */
    int32_t keyframeSlotCursor; /* Shared registration search hint, never a playback slot. */
    uint32_t reserved2;
} MmsPoseTrackViewV1;

/* One display/IK chain per model. The two payload arrays are dense by
   returned row, even when the registered slots themselves have gaps. */
typedef struct MmsDisplayKeySetV1 {
    MmsHeader h;
    MmsObjectRef object;
    uint64_t projectEpoch, sceneRevision, poolGeneration;
    uint32_t modelSlot, capacity, keyCount, slotCount;
    uint32_t ikCount, parentCount; /* Elements per row. */
    int32_t frame;
    uint32_t reserved;
} MmsDisplayKeySetV1;

#define MMS_DISPLAY_KEY_HAS_IK 1u
#define MMS_DISPLAY_KEY_HAS_PARENTS 2u
typedef struct MmsRegisteredDisplayKeyV1 {
    uint32_t slot, frame, previous, next;
    uint8_t visible, selected, flags, reserved;
} MmsRegisteredDisplayKeyV1;

typedef struct MmsDisplayParentV1 {
    int32_t modelIndex, boneIndex; /* Raw recorded indices, not persistent identities. */
} MmsDisplayParentV1;

/* Synchronize the specified local channels and their existing key at the
   current frame. Compare the original local pose and key, except selection.
   Do not create keys or normalize rotations. Editing the flag requires
   a separate MmsBoneEditFlagV1 entry in the same batch.
   A missing key (slot == UINT32_MAX) is never writable. */
typedef struct MmsKeyedBoneEditV1 {
    MmsRegisteredBoneKeyV1 key;
    uint32_t components; /* translation axes and/or rotation, no takeover */
    float beforeTranslation[3], beforeRotation[4];
    float translation[3], rotation[4];
} MmsKeyedBoneEditV1;

typedef struct MmsMorphWeightEditV1 {
    uint32_t index;
    float before, after;
} MmsMorphWeightEditV1;

/* An explicit per-frame edit mark, independent of key selection and
   physicsDisabled. Use the exact readLocalBones row including the backup.
   after is 0 or 1. A flag-only change does not require a key at this frame. */
typedef struct MmsBoneEditFlagV1 {
    uint32_t index;
    uint8_t after, reserved[3];
    MmsLocalBonePoseV1 before;
} MmsBoneEditFlagV1;

struct MmsMorphKeyModelEditV1;

/* Strictly increasing model slots, then strictly increasing indices within
   each array. Empty arrays are NULL. bones and flags share bonePoolGeneration.
   morphs and morphKeys share morphPoolGeneration. Explicit local weights
   take precedence over key resampling. Supply zero for unused generations. */
typedef struct MmsPoseModelEditV1 {
    MmsObjectRef object;
    uint64_t bonePoolGeneration, morphPoolGeneration;
    uint32_t modelSlot, boneEditCount, morphEditCount, flagEditCount;
    const MmsKeyedBoneEditV1* bones;
    const MmsMorphWeightEditV1* morphs;
    const MmsBoneEditFlagV1* flags;
    const struct MmsMorphKeyModelEditV1* morphKeys; /* optional, same model and sample */
} MmsPoseModelEditV1;

typedef struct MmsPoseBatchV1 {
    MmsHeader h;
    uint64_t projectEpoch, sceneRevision;
    MmsHandle source; /* zero for a plugin command, scoped token for a host bridge */
    int32_t frame;
    uint32_t modelCount;
    const MmsPoseModelEditV1* models;
    int32_t physicsMode; /* sampled playback mode for flag edits, zero otherwise */
    uint32_t reserved;
    uint64_t morphKeyCount; /* sum of morphKeys->count over all models */
} MmsPoseBatchV1;

/* A missing side has slot == UINT32_MAX and all other bytes zero.
   A replacement retains its slot and boneIndex. Include every changed
   link. A root cannot be removed. Unused capacity is never readable. */
typedef struct MmsBoneKeyDeltaV1 {
    MmsRegisteredBoneKeyV1 before, after;
} MmsBoneKeyDeltaV1;

typedef struct MmsBoneKeyModelEditV1 {
    MmsBoneKeySetV1 expected; /* complete header returned by readBoneKeys */
    uint32_t count, reserved;
    const MmsBoneKeyDeltaV1* changes; /* strictly increasing slot order */
} MmsBoneKeyModelEditV1;

typedef struct MmsBoneKeyBatchV1 {
    MmsHeader h;
    MmsHandle source; /* zero except for an authorized host bridge */
    uint32_t modelCount, reserved;
    const MmsBoneKeyModelEditV1* models; /* strictly increasing model slots */
} MmsBoneKeyBatchV1;

/* Include every changed link. Insert/remove use the same absent-side
   convention as bone keys. An existing row keeps its track and slot.
   Preserve the raw selection byte or explicitly change it to 0 or 1. */
typedef struct MmsMorphKeyDeltaV1 {
    MmsRegisteredMorphKeyV1 before, after;
} MmsMorphKeyDeltaV1;

typedef struct MmsMorphKeyModelEditV1 {
    MmsMorphKeySetV1 expected;
    uint32_t count, reserved;
    const MmsMorphKeyDeltaV1* changes; /* strictly increasing slots */
} MmsMorphKeyModelEditV1;

typedef struct MmsMorphKeyBatchV1 {
    MmsHeader h;
    MmsHandle source;
    uint32_t modelCount, reserved;
    const MmsMorphKeyModelEditV1* models; /* strictly increasing model slots */
} MmsMorphKeyBatchV1;

/* One field of an existing display key. All unused members must be zero.
   VISIBLE uses index zero. IK and PARENT use the model's column order.
   Byte fields compare before exactly. A changed value must be 0 or 1.
   PARENT compares both signed indices and verifies both model and bone
   identities. Inherit (-1) and ground (-2) have zero identities. */
#define MMS_DISPLAY_EDIT_VISIBLE 1u
#define MMS_DISPLAY_EDIT_IK 2u
#define MMS_DISPLAY_EDIT_PARENT 3u
typedef struct MmsDisplayKeyDeltaV1 {
    MmsRegisteredDisplayKeyV1 expected;
    uint32_t field, index;
    uint8_t before, after;
    uint16_t reserved;
    MmsDisplayParentV1 beforeParent, afterParent;
    MmsObjectRef beforeObject, afterObject;
    MmsId beforeBone, afterBone;
} MmsDisplayKeyDeltaV1;

typedef struct MmsDisplayKeyModelEditV1 {
    MmsDisplayKeySetV1 expected;
    uint32_t count, reserved;
    const MmsDisplayKeyDeltaV1* changes; /* strictly increasing (slot, field, index) */
} MmsDisplayKeyModelEditV1;

typedef struct MmsDisplayKeyBatchV1 {
    MmsHeader h;
    MmsHandle source; /* zero except for an authorized host bridge */
    uint32_t modelCount, reserved;
    const MmsDisplayKeyModelEditV1* models; /* strictly increasing model slots */
} MmsDisplayKeyBatchV1;

/* Current-frame evaluation of a proposed display edit. A future key can
   change a parent window even when it is not the active key. */
typedef struct MmsDisplayParentStateV1 {
    MmsDisplayParentV1 parent;
    uint32_t windowStart, windowEnd; /* end exclusive, zero for no later change */
} MmsDisplayParentStateV1;

#define MMS_DISPLAY_PREVIEW_CHANGED 1u      /* registered payload would change */
#define MMS_DISPLAY_PREVIEW_LIVE_CHANGED 2u /* live columns or windows would change */
typedef struct MmsDisplayKeyPreviewV1 {
    MmsHeader h;
    uint32_t activeSlot, flags; /* UINT32_MAX on negative frames */
    uint8_t visible;
    uint8_t reserved[7];
} MmsDisplayKeyPreviewV1;

typedef struct MmsPoseApiV1 {
    MmsHeader h;
    void* context;
    /* Owner thread, pose.read or any pose write permission.
       NULL,0,0,NULL reads metadata.
       Otherwise supply an exact range and optionally count independent IDs.
       On failure all outputs are unchanged. edited is meaningful only with
       MMS_POSE_HAS_EDITS. No caller pointers are retained. */
    MmsResult (MMS_CALL *readLocalBones)(void*, MmsLocalPoseViewV1* inout,
        MmsLocalBonePoseV1* poses, uint32_t count, uint32_t first, MmsId* ids);
    /* pose.edit + ui.command. Synchronous, one atomic command for a
       single model. Supply 1..65535 distinct rows in increasing index
       order. Requested components must be finite. For rotation, require
       abs(dot(q,q)-1) <= 1e-5. A changed row sets its edit flag. No
       direct flag writes. No-op preserves redo. To take over a physics
       readout even at the same value, combine MMS_POSE_TAKEOVER with at
       least one channel. Requires MMS_POSE_READOUT_PHYSICS and edit
       storage. No backup value is implicitly copied into a local channel. */
    MmsResult (MMS_CALL *applyLocalBones)(void*, const MmsLocalPoseViewV1* expected,
        const MmsLocalBoneEditV1* edits, uint32_t count);
    /* Same read permissions. NULL,0 queries the header.
       A short array returns MMS_E_MEMORY. Failures leave all outputs
       untouched. A successful copy returns the header of that same read. */
    MmsResult (MMS_CALL *readBoneKeys)(void*, MmsBoneKeySetV1* inout,
        MmsRegisteredBoneKeyV1* keys, uint32_t capacity);
    /* NULL,0 queries the header. A short buffer leaves all outputs intact. */
    MmsResult (MMS_CALL *readLocalMorphs)(void*, MmsLocalMorphViewV1* inout,
        float* weights, uint32_t capacity);
    /* Direct UI command or an authorized host command. pose.batch.edit
       for bones and local weights, pose.flags.edit for flags and
       pose.keys.edit for registered morph keys. Permissions are cumulative.
       One synchronous, atomic history entry for all changed models. */
    MmsResult (MMS_CALL *applyPoseBatch)(void*, const MmsPoseBatchV1* request);
    /* Direct UI command with pose.keys.edit. Atomically validate old rows,
       track ownership and final chains within the sampled capacity. */
    MmsResult (MMS_CALL *applyBoneKeys)(void*, const MmsBoneKeyBatchV1* request);
    /* Same permissions, sizing and failure atomicity as readBoneKeys.
       No keys or free slots are exposed by pointer. */
    MmsResult (MMS_CALL *readMorphKeys)(void*, MmsMorphKeySetV1* inout,
        MmsRegisteredMorphKeyV1* keys, uint32_t capacity);
    /* pose.keys.edit and ui.command. Atomic across the supplied models.
       A stored root cannot move or disappear. PMD base is read-only. */
    MmsResult (MMS_CALL *applyMorphKeys)(void*, const MmsMorphKeyBatchV1* request);
    /* Same permissions and failure atomicity as readBoneKeys. Initialize
       h, object, modelSlot and zero reserved. NULL,0 queries metadata.
       Copies boneCount rows then morphCount rows, each in model order.
       Missing columns read as zero with their flags clear. Empty families
       have no flags and a zero pool generation. Read again after playback,
       even if the scene revision did not change. */
    MmsResult (MMS_CALL *readTrackStates)(void*, MmsPoseTrackViewV1* inout,
        MmsPoseTrackStateV1* rows, uint32_t capacity);
    /* Same permissions and atomicity as readTrackStates. Supply h, object,
       modelSlot and zero reserved. Query with three NULL,0 spans. Otherwise
       provide keyCount rows, keyCount*ikCount bytes and keyCount*parentCount
       pairs. Missing columns have clear flags and zero-filled spans. */
    MmsResult (MMS_CALL *readDisplayKeys)(void*, MmsDisplayKeySetV1* inout,
        MmsRegisteredDisplayKeyV1* rows, uint32_t rowCapacity,
        uint8_t* ik, uint32_t ikCapacity, MmsDisplayParentV1* parents, uint32_t parentCapacity);
    /* pose.keys.edit and ui.command. One atomic history operation. Never
       inserts, removes, moves or selects a key. Does not retain caller data. */
    MmsResult (MMS_CALL *applyDisplayKeys)(void*, const MmsDisplayKeyBatchV1* request);
    /* Owner thread, pose.read or pose write authority. Pass a readDisplayKeys
       sample and zero or more ordered deltas for that model. Initialize out.h.
       Provide expected.ikCount bytes and expected.parentCount parent states.
       Disjoint spans. No retained data, publication or undo. On error all
       outputs are untouched. Commit separately with applyDisplayKeys. */
    MmsResult (MMS_CALL *previewDisplayKeys)(void*, const MmsDisplayKeyModelEditV1* request,
        MmsDisplayKeyPreviewV1* out, uint8_t* ik, uint32_t ikCapacity,
        MmsDisplayParentStateV1* parents, uint32_t parentCapacity);
} MmsPoseApiV1;
#pragma pack(pop)
#ifdef __cplusplus
static_assert(sizeof(MmsLocalPoseViewV1) == 72 && offsetof(MmsLocalPoseViewV1, object) == 8 &&
    offsetof(MmsLocalPoseViewV1, projectEpoch) == 32 && offsetof(MmsLocalPoseViewV1, sceneRevision) == 40 &&
    offsetof(MmsLocalPoseViewV1, modelSlot) == 48 && offsetof(MmsLocalPoseViewV1, boneCount) == 52 &&
    offsetof(MmsLocalPoseViewV1, frame) == 56 && offsetof(MmsLocalPoseViewV1, flags) == 60 &&
    offsetof(MmsLocalPoseViewV1, physicsMode) == 64 && offsetof(MmsLocalPoseViewV1, reserved) == 68);
static_assert(sizeof(MmsLocalBonePoseV1) == 64 && offsetof(MmsLocalBonePoseV1, rotation) == 12 &&
    offsetof(MmsLocalBonePoseV1, edited) == 28 && offsetof(MmsLocalBonePoseV1, hasRigidBody) == 30 &&
    offsetof(MmsLocalBonePoseV1, backupTranslation) == 32 && offsetof(MmsLocalBonePoseV1, backupRotation) == 44 &&
    offsetof(MmsLocalBonePoseV1, flags) == 60);
static_assert(sizeof(MmsLocalBoneEditV1) == 120 && offsetof(MmsLocalBoneEditV1, index) == 16 &&
    offsetof(MmsLocalBoneEditV1, before) == 24 && offsetof(MmsLocalBoneEditV1, translation) == 88 &&
    offsetof(MmsLocalBoneEditV1, rotation) == 100 && offsetof(MmsLocalBoneEditV1, reserved) == 116);
static_assert(sizeof(MmsBoneKeySetV1) == 80 && offsetof(MmsBoneKeySetV1, object) == 8 &&
    offsetof(MmsBoneKeySetV1, projectEpoch) == 32 && offsetof(MmsBoneKeySetV1, sceneRevision) == 40 &&
    offsetof(MmsBoneKeySetV1, poolGeneration) == 48 && offsetof(MmsBoneKeySetV1, modelSlot) == 56 &&
    offsetof(MmsBoneKeySetV1, boneCount) == 60 && offsetof(MmsBoneKeySetV1, capacity) == 64 &&
    offsetof(MmsBoneKeySetV1, keyCount) == 68 && offsetof(MmsBoneKeySetV1, slotCount) == 72 &&
    offsetof(MmsBoneKeySetV1, frame) == 76);
static_assert(sizeof(MmsRegisteredBoneKeyV1) == 68 && offsetof(MmsRegisteredBoneKeyV1, frame) == 8 &&
    offsetof(MmsRegisteredBoneKeyV1, translation) == 20 && offsetof(MmsRegisteredBoneKeyV1, rotation) == 32 &&
    offsetof(MmsRegisteredBoneKeyV1, interpolation) == 48 && offsetof(MmsRegisteredBoneKeyV1, selected) == 64 &&
    offsetof(MmsRegisteredBoneKeyV1, physicsDisabled) == 65 && offsetof(MmsRegisteredBoneKeyV1, reserved) == 66);
static_assert(sizeof(MmsLocalMorphViewV1) == 72 && offsetof(MmsLocalMorphViewV1, object) == 8 &&
    offsetof(MmsLocalMorphViewV1, poolGeneration) == 48 && offsetof(MmsLocalMorphViewV1, modelSlot) == 56 &&
    offsetof(MmsLocalMorphViewV1, frame) == 64);
static_assert(sizeof(MmsKeyedBoneEditV1) == 128 && offsetof(MmsKeyedBoneEditV1, components) == 68 &&
    offsetof(MmsKeyedBoneEditV1, beforeTranslation) == 72 && offsetof(MmsKeyedBoneEditV1, translation) == 100);
static_assert(sizeof(MmsMorphWeightEditV1) == 12 && offsetof(MmsMorphWeightEditV1, after) == 8);
static_assert(sizeof(MmsBoneEditFlagV1) == 72 && offsetof(MmsBoneEditFlagV1, after) == 4 &&
    offsetof(MmsBoneEditFlagV1, before) == 8);
static_assert(sizeof(MmsPoseModelEditV1) == 88 && offsetof(MmsPoseModelEditV1, modelSlot) == 40 &&
    offsetof(MmsPoseModelEditV1, flagEditCount) == 52 && offsetof(MmsPoseModelEditV1, bones) == 56 &&
    offsetof(MmsPoseModelEditV1, morphs) == 64 && offsetof(MmsPoseModelEditV1, flags) == 72 &&
    offsetof(MmsPoseModelEditV1, morphKeys) == 80);
static_assert(sizeof(MmsPoseBatchV1) == 64 && offsetof(MmsPoseBatchV1, source) == 24 &&
    offsetof(MmsPoseBatchV1, frame) == 32 && offsetof(MmsPoseBatchV1, models) == 40 &&
    offsetof(MmsPoseBatchV1, physicsMode) == 48 && offsetof(MmsPoseBatchV1, reserved) == 52 &&
    offsetof(MmsPoseBatchV1, morphKeyCount) == 56);
static_assert(sizeof(MmsBoneKeyDeltaV1) == 136 && offsetof(MmsBoneKeyDeltaV1, after) == 68);
static_assert(sizeof(MmsBoneKeyModelEditV1) == 96 && offsetof(MmsBoneKeyModelEditV1, count) == 80 &&
    offsetof(MmsBoneKeyModelEditV1, changes) == 88);
static_assert(sizeof(MmsBoneKeyBatchV1) == 32 && offsetof(MmsBoneKeyBatchV1, source) == 8 &&
    offsetof(MmsBoneKeyBatchV1, models) == 24);
static_assert(sizeof(MmsMorphKeySetV1) == 80 && offsetof(MmsMorphKeySetV1, object) == 8 &&
    offsetof(MmsMorphKeySetV1, projectEpoch) == 32 && offsetof(MmsMorphKeySetV1, sceneRevision) == 40 &&
    offsetof(MmsMorphKeySetV1, poolGeneration) == 48 && offsetof(MmsMorphKeySetV1, modelSlot) == 56 &&
    offsetof(MmsMorphKeySetV1, morphCount) == 60 && offsetof(MmsMorphKeySetV1, capacity) == 64 &&
    offsetof(MmsMorphKeySetV1, keyCount) == 68 && offsetof(MmsMorphKeySetV1, slotCount) == 72 &&
    offsetof(MmsMorphKeySetV1, frame) == 76);
static_assert(sizeof(MmsRegisteredMorphKeyV1) == 28 && offsetof(MmsRegisteredMorphKeyV1, slot) == 4 &&
    offsetof(MmsRegisteredMorphKeyV1, frame) == 8 && offsetof(MmsRegisteredMorphKeyV1, previous) == 12 &&
    offsetof(MmsRegisteredMorphKeyV1, next) == 16 && offsetof(MmsRegisteredMorphKeyV1, weight) == 20 &&
    offsetof(MmsRegisteredMorphKeyV1, selected) == 24 && offsetof(MmsRegisteredMorphKeyV1, reserved) == 25);
static_assert(sizeof(MmsMorphKeyDeltaV1) == 56 && offsetof(MmsMorphKeyDeltaV1, after) == 28);
static_assert(sizeof(MmsMorphKeyModelEditV1) == 96 && offsetof(MmsMorphKeyModelEditV1, count) == 80 &&
    offsetof(MmsMorphKeyModelEditV1, changes) == 88);
static_assert(sizeof(MmsMorphKeyBatchV1) == 32 && offsetof(MmsMorphKeyBatchV1, source) == 8 &&
    offsetof(MmsMorphKeyBatchV1, modelCount) == 16 && offsetof(MmsMorphKeyBatchV1, models) == 24);
static_assert(sizeof(MmsPoseTrackViewV1) == 112 && offsetof(MmsPoseTrackViewV1, object) == 8 &&
    offsetof(MmsPoseTrackViewV1, projectEpoch) == 32 && offsetof(MmsPoseTrackViewV1, sceneRevision) == 40 &&
    offsetof(MmsPoseTrackViewV1, bonePoolGeneration) == 48 && offsetof(MmsPoseTrackViewV1, morphPoolGeneration) == 56 &&
    offsetof(MmsPoseTrackViewV1, modelSlot) == 64 && offsetof(MmsPoseTrackViewV1, boneCount) == 68 &&
    offsetof(MmsPoseTrackViewV1, morphCount) == 72 && offsetof(MmsPoseTrackViewV1, frame) == 76 &&
    offsetof(MmsPoseTrackViewV1, flags) == 80 && offsetof(MmsPoseTrackViewV1, reserved) == 84 &&
    offsetof(MmsPoseTrackViewV1, display) == 88 && offsetof(MmsPoseTrackViewV1, displayPoolGeneration) == 96 &&
    offsetof(MmsPoseTrackViewV1, keyframeSlotCursor) == 104 && offsetof(MmsPoseTrackViewV1, reserved2) == 108);
static_assert(sizeof(MmsDisplayKeySetV1) == 88 && offsetof(MmsDisplayKeySetV1, object) == 8 &&
    offsetof(MmsDisplayKeySetV1, projectEpoch) == 32 && offsetof(MmsDisplayKeySetV1, sceneRevision) == 40 &&
    offsetof(MmsDisplayKeySetV1, poolGeneration) == 48 && offsetof(MmsDisplayKeySetV1, modelSlot) == 56 &&
    offsetof(MmsDisplayKeySetV1, capacity) == 60 && offsetof(MmsDisplayKeySetV1, keyCount) == 64 &&
    offsetof(MmsDisplayKeySetV1, slotCount) == 68 && offsetof(MmsDisplayKeySetV1, ikCount) == 72 &&
    offsetof(MmsDisplayKeySetV1, parentCount) == 76 && offsetof(MmsDisplayKeySetV1, frame) == 80 &&
    offsetof(MmsDisplayKeySetV1, reserved) == 84);
static_assert(sizeof(MmsRegisteredDisplayKeyV1) == 20 && offsetof(MmsRegisteredDisplayKeyV1, frame) == 4 &&
    offsetof(MmsRegisteredDisplayKeyV1, previous) == 8 && offsetof(MmsRegisteredDisplayKeyV1, next) == 12 &&
    offsetof(MmsRegisteredDisplayKeyV1, visible) == 16 && offsetof(MmsRegisteredDisplayKeyV1, selected) == 17 &&
    offsetof(MmsRegisteredDisplayKeyV1, flags) == 18 && offsetof(MmsRegisteredDisplayKeyV1, reserved) == 19);
static_assert(sizeof(MmsDisplayParentV1) == 8 && offsetof(MmsDisplayParentV1, boneIndex) == 4);
static_assert(sizeof(MmsPoseTrackStateV1) == 8 && offsetof(MmsPoseTrackStateV1, cursor) == 0 &&
    offsetof(MmsPoseTrackStateV1, active) == 4 && offsetof(MmsPoseTrackStateV1, reserved) == 5);
static_assert(sizeof(MmsDisplayKeyDeltaV1) == 128 && offsetof(MmsDisplayKeyDeltaV1, field) == 20 &&
    offsetof(MmsDisplayKeyDeltaV1, index) == 24 && offsetof(MmsDisplayKeyDeltaV1, before) == 28 &&
    offsetof(MmsDisplayKeyDeltaV1, after) == 29 && offsetof(MmsDisplayKeyDeltaV1, reserved) == 30 &&
    offsetof(MmsDisplayKeyDeltaV1, beforeParent) == 32 && offsetof(MmsDisplayKeyDeltaV1, afterParent) == 40 &&
    offsetof(MmsDisplayKeyDeltaV1, beforeObject) == 48 && offsetof(MmsDisplayKeyDeltaV1, afterObject) == 72 &&
    offsetof(MmsDisplayKeyDeltaV1, beforeBone) == 96 && offsetof(MmsDisplayKeyDeltaV1, afterBone) == 112);
static_assert(sizeof(MmsDisplayKeyModelEditV1) == 104 && offsetof(MmsDisplayKeyModelEditV1, count) == 88 &&
    offsetof(MmsDisplayKeyModelEditV1, changes) == 96);
static_assert(sizeof(MmsDisplayKeyBatchV1) == 32 && offsetof(MmsDisplayKeyBatchV1, source) == 8 &&
    offsetof(MmsDisplayKeyBatchV1, modelCount) == 16 && offsetof(MmsDisplayKeyBatchV1, models) == 24);
static_assert(sizeof(MmsDisplayParentStateV1) == 16 && offsetof(MmsDisplayParentStateV1, parent) == 0 &&
    offsetof(MmsDisplayParentStateV1, windowStart) == 8 && offsetof(MmsDisplayParentStateV1, windowEnd) == 12);
static_assert(sizeof(MmsDisplayKeyPreviewV1) == 24 && offsetof(MmsDisplayKeyPreviewV1, activeSlot) == 8 &&
    offsetof(MmsDisplayKeyPreviewV1, flags) == 12 && offsetof(MmsDisplayKeyPreviewV1, visible) == 16 &&
    offsetof(MmsDisplayKeyPreviewV1, reserved) == 17);
static_assert(sizeof(MmsPoseApiV1) == 112 && offsetof(MmsPoseApiV1, readLocalBones) == 16 &&
    offsetof(MmsPoseApiV1, applyLocalBones) == 24 && offsetof(MmsPoseApiV1, readBoneKeys) == 32 &&
    offsetof(MmsPoseApiV1, readLocalMorphs) == 40 && offsetof(MmsPoseApiV1, applyPoseBatch) == 48 &&
    offsetof(MmsPoseApiV1, applyBoneKeys) == 56 && offsetof(MmsPoseApiV1, readMorphKeys) == 64 &&
    offsetof(MmsPoseApiV1, applyMorphKeys) == 72 && offsetof(MmsPoseApiV1, readTrackStates) == 80 &&
    offsetof(MmsPoseApiV1, readDisplayKeys) == 88 && offsetof(MmsPoseApiV1, applyDisplayKeys) == 96 &&
    offsetof(MmsPoseApiV1, previewDisplayKeys) == 104);
#endif
#endif
