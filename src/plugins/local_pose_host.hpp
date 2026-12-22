#pragma once
#include <mms/pose.h>
#include <memory>

namespace mikumikustudio {
class MMDApp;
namespace plugins {
class SharedHistory;
class HistoryChange;
class SceneEditSourceProof;
bool LocalPoseStorageIsolated(MMDApp&, unsigned slot) noexcept;
MmsResult ReadLocalMorphWeights(MMDApp&, MmsLocalMorphViewV1&, float*, uint32_t capacity);
MmsResult ReadPoseTrackStates(MMDApp&, MmsPoseTrackViewV1&, MmsPoseTrackStateV1*, uint32_t capacity);
MmsResult ReadRegisteredDisplayKeys(MMDApp&, MmsDisplayKeySetV1&, MmsRegisteredDisplayKeyV1*, uint32_t,
                                   uint8_t*, uint32_t, MmsDisplayParentV1*, uint32_t);
MmsResult ApplyPoseBatchFromPlugin(MMDApp&, const MmsPoseBatchV1&, const std::shared_ptr<SceneEditSourceProof>&);
MmsResult ApplyBoneKeysFromPlugin(MMDApp&, const MmsBoneKeyBatchV1&, const std::shared_ptr<SceneEditSourceProof>&);
MmsResult ApplyMorphKeysFromPlugin(MMDApp&, const MmsMorphKeyBatchV1&, const std::shared_ptr<SceneEditSourceProof>&);
MmsResult ApplyDisplayKeysFromPlugin(MMDApp&, const MmsDisplayKeyBatchV1&, const std::shared_ptr<SceneEditSourceProof>&);
MmsResult ReadLocalBonePoses(MMDApp&, MmsLocalPoseViewV1&, MmsLocalBonePoseV1*, uint32_t count,
                             uint32_t first, MmsId* ids);
MmsResult ReadRegisteredBoneKeys(MMDApp&, MmsBoneKeySetV1&, MmsRegisteredBoneKeyV1*, uint32_t capacity);
MmsResult ReadRegisteredMorphKeys(MMDApp&, MmsMorphKeySetV1&, MmsRegisteredMorphKeyV1*, uint32_t capacity);
MmsResult ApplyLocalBonePoses(MMDApp&, const MmsLocalPoseViewV1&, const MmsLocalBoneEditV1*, uint32_t count);
MmsResult GuardPluginPoseChange(MMDApp&, SharedHistory&, std::shared_ptr<HistoryChange>&);
}
}
