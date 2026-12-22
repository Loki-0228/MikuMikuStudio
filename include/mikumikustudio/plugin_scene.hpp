#pragma once
#include <memory>
#include <vector>
#include <mms/scene.h>
namespace mikumikustudio {
class MMDApp;
namespace pmm_extension { struct Document; }
namespace plugins {
class SceneStore;
class EvaluationStore;
std::shared_ptr<SceneStore> CreateSceneStore(MMDApp*);
std::shared_ptr<EvaluationStore> CreateEvaluationStore(MMDApp*);
void ForgetSceneObject(const void*);
// On the owner thread, after a bind-source edit commits. Does not register
// missing objects or allocate. Motion/pose changes do not affect bind data.
void InvalidateSceneBind(const void* token, uint64_t channels) noexcept;
// Validate an already registered model without creating a scene lease.
// Return the live generation from the same lookup, or zero if not registered or stale.
uint64_t ReadSkinBindingRevision(const void* token, MmsObjectRef expected, uint64_t& value) noexcept;
// Draw ranks can depend on the opposite object kind. Update the two counts
// after a committed slot change, never during tentative import or staging.
void RefreshSceneBindCounts(const MMDApp&) noexcept;
MmsObjectRef SceneObjectIdentity(const void*);
// Inspect an existing live identity without creating one or allocating.
// Failure leaves the caller's output unchanged.
bool FindSceneObjectIdentity(const void*, MmsObjectRef&) noexcept;
// Resolve an already-published element without registering identities or allocating.
// Failure preserves sourceIndex. The caller validates the current object/table.
bool FindSceneElementIndex(const void*, uint32_t channel, MmsId element, uint32_t& sourceIndex) noexcept;
MmsObjectRef CreateAbsentSceneObject(const void*);
bool SceneObjectPresent(const void*, MmsId) noexcept;
void ResetSceneIdentity();
void SaveSceneIdentity(const MMDApp&, pmm_extension::Document&);
void LoadSceneIdentity(MMDApp&, const pmm_extension::Document&,
                       const std::vector<int>& adaptedModelSlots = {});
}
}
