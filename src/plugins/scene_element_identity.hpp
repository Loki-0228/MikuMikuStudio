#pragma once
#include <mms/scene.h>

namespace mikumikustudio::plugins {
// Recheck an already resolved index. Never register or allocate an identity.
// The caller checks table bounds and the generation of the owning object.
bool FindSceneElementIdentity(const void* token, uint32_t channel, uint32_t index, MmsId& out) noexcept;
}
