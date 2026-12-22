#pragma once
#include <mms/pose.h>
#include "mikumikustudio/bone_layout.hpp"
#include <cstring>

namespace mikumikustudio::plugins {
// Identical conversion for the live provider and the frozen compatibility
// records. Only the caller decides which storage the row is read from.
inline void CopyBoneSample(const mdl::BoneRecord& bone, uint8_t edited, int32_t physicsMode,
                           MmsLocalBonePoseV1& pose) noexcept {
    std::memcpy(pose.translation,bone.trans,sizeof(pose.translation));
    std::memcpy(pose.rotation,bone.rotQuat,sizeof(pose.rotation));
    pose.edited = edited;
    pose.physicsDisabled = bone.physicsDisabled;
    pose.hasRigidBody = bone.hasRigidBody;
    pose.reserved = 0;
    std::memcpy(pose.backupTranslation,bone.ikBackup,sizeof(pose.backupTranslation));
    std::memcpy(pose.backupRotation,bone.ikBackup+3,sizeof(pose.backupRotation));
    pose.flags = physicsMode==3 && pose.hasRigidBody && !pose.edited ? MMS_POSE_READOUT_PHYSICS : 0;
}
}
