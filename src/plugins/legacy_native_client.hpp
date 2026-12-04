#pragma once
#include <Windows.h>
#include <mms/plugin.h>
#include "scene_edit_source.hpp"
#include "../legacy_adapter/parent_projection.hpp"

namespace mikumikustudio::plugins {
// Trusted host registration of the already loaded compatibility module. Its
// native client uses the same service tables and retirement as other plugins.
MmsResult AttachFacadeNativeClient(HMODULE) noexcept;
// destination is owned legacy projection storage, never the live host state.
MmsResult MMS_CALL ProjectFacadeEditorFlags(void* destination, uint64_t bytes) noexcept;
std::unique_ptr<ScopedHostSceneEditSource> EnterFacadeEditSource(std::shared_ptr<SceneEditSourceProof>);
MmsResult CaptureFacadeAccessoryParents(const facade_native::ParentProjectionInput&, MmsHandle&) noexcept;
MmsResult ApplyFacadeAccessoryParents(MmsHandle, const facade_native::ParentProjectionBlock*,
    uint32_t count, uint32_t& changed) noexcept;
MmsResult CancelFacadeAccessoryParents(MmsHandle) noexcept;
MmsResult ReleaseFacadeAccessoryParents(MmsHandle) noexcept;
}
