#pragma once
#include "mikumikustudio/build_profile.hpp"
#if !MMD_ORIGINAL_PROFILE
#include <mms/scene.h>
#include "scene_edit_source.hpp"
namespace mikumikustudio { class MMDApp; }
namespace mikumikustudio::plugins {
MmsResult SetAccessoryAttachmentFromPlugin(MMDApp&, const MmsAccessoryAttachmentEditV1&) noexcept;
MmsResult SetAccessoryAttachmentsFromPlugin(MMDApp&, const MmsAccessoryAttachmentBatchEditV1&,
    const std::shared_ptr<SceneEditSourceProof>&) noexcept;
}
#endif
