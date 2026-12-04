#pragma once
#include "../../sdk/mms/include/mms/scene.h"
#include <cstdint>

namespace mikumikustudio::facade_native {
// Internal transport for owned mmd_plugin.h projection images. These indices
// belong only to the old virtual layout; they never enter the native ABI.
struct ParentProjectionModel {
    std::int32_t slot;
    std::uint32_t reserved;
};
struct ParentProjectionAccessory {
    std::int32_t slot;
    std::uint32_t reserved;
    MmsBytes image;
};
struct ParentProjectionInput {
    MmsHeader h;
    std::uint32_t modelCount, accessoryCount;
    const ParentProjectionModel* models;
    const ParentProjectionAccessory* accessories;
};
inline constexpr std::uint32_t parentProjectionAccessoryBlock = 1;
struct ParentProjectionBlock {
    MmsHeader h;
    std::uint32_t kind;
    std::int32_t slot;
    MmsBytes before, after;
};
using CaptureAccessoryParentsFn = MmsResult (MMS_CALL*)(const ParentProjectionInput*, MmsHandle*);
using ApplyAccessoryParentsFn = MmsResult (MMS_CALL*)(MmsHandle, const ParentProjectionBlock*, std::uint32_t, std::uint32_t*);
using CancelAccessoryParentsFn = MmsResult (MMS_CALL*)(MmsHandle);
using ReleaseAccessoryParentsFn = MmsResult (MMS_CALL*)(MmsHandle);
static_assert(sizeof(ParentProjectionInput) == 32 && sizeof(ParentProjectionBlock) == 48,
              "Facade private projection transport layout");
}

extern "C" MmsResult MMS_CALL MMSFacadeCaptureAccessoryParents(
    const mikumikustudio::facade_native::ParentProjectionInput*, MmsHandle*);
extern "C" MmsResult MMS_CALL MMSFacadeApplyAccessoryParents(
    MmsHandle, const mikumikustudio::facade_native::ParentProjectionBlock*, std::uint32_t, std::uint32_t*);
extern "C" MmsResult MMS_CALL MMSFacadeCancelAccessoryParents(MmsHandle);
extern "C" MmsResult MMS_CALL MMSFacadeReleaseAccessoryParents(MmsHandle);
