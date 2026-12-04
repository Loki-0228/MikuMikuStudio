#include "native_accessory_attachment_edit.hpp"
#if !MMD_ORIGINAL_PROFILE
#include "common.hpp"
#include "history_runtime.hpp"
#include "native_accessory_parent_history.hpp"
#include "mikumikustudio/accessory_layout.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/plugin_scene.hpp"
#include <limits>

namespace mikumikustudio::plugins {
namespace {
bool EmptyId(MmsId value) noexcept { return !value.lo && !value.hi; }
bool Equal(MmsObjectRef a, MmsObjectRef b) noexcept {
    return a.id.lo == b.id.lo && a.id.hi == b.id.hi && a.generation == b.generation;
}
bool ValidObject(MmsObjectRef value) noexcept { return !EmptyId(value.id) && value.generation; }
const void* ObjectAt(MMDApp& app, bool model, unsigned slot) noexcept {
    return model ? static_cast<const void*>(app.ModelSlot(slot)) : app.AccessorySlot(slot);
}
MmsResult Resolve(MMDApp& app, MmsObjectRef expected, bool model, unsigned& slot) noexcept {
    bool found = false;
    unsigned candidate = 0;
    for (unsigned index = 0; index < kModelSlotCount; ++index) {
        MmsObjectRef current{};
        const auto* object = ObjectAt(app, model, index);
        if (!object || !FindSceneObjectIdentity(object, current) || !Equal(current, expected)) continue;
        if (found) return MMS_E_CONFLICT;
        candidate = index; found = true;
    }
    if (found) { slot = candidate; return MMS_OK; }
    for (unsigned index = 0; index < kModelSlotCount; ++index) {
        MmsObjectRef current{};
        const auto* object = ObjectAt(app, !model, index);
        if (object && FindSceneObjectIdentity(object, current) && Equal(current, expected)) return MMS_E_UNSUPPORTED;
    }
    return MMS_E_STALE;
}
}
MmsResult SetAccessoryAttachmentFromPlugin(MMDApp& app, const MmsAccessoryAttachmentEditV1& request) noexcept {
    return Boundary([&]() -> MmsResult {
        if (!Valid(&request) || !ValidObject(request.child)) return MMS_E_ARGUMENT;
        const bool detached = EmptyId(request.parentObject.id);
        if (detached ? (request.parentObject.generation || !EmptyId(request.parentBone)) :
                       (!ValidObject(request.parentObject) || EmptyId(request.parentBone))) return MMS_E_ARGUMENT;
        auto* history = NativeHistory(&app);
        if (!history || !app.WindowLayoutReady() || app.sceneRecoveryPending) return MMS_E_NOT_READY;
        if (auto result = history->CheckNativeNavigation()) return result;
        if (auto result = history->CheckNativeEdit()) return result;
        unsigned child = 0;
        if (auto result = Resolve(app, request.child, false, child)) return result;
        auto* object = app.AccessorySlot(child);
        // An unbound bone field is dormant. Detaching keeps that private value,
        // matching ordinary model selection without inventing a bone identity.
        AccessoryAttachmentValue target{-1, object->parentBone};
        if (!detached) {
            unsigned parent = 0;
            if (auto result = Resolve(app, request.parentObject, true, parent)) return result;
            const auto* source = app.ModelSlot(parent);
            const auto* model = mdl::Mdl(source);
            uint32_t bone = 0;
            if (!FindSceneElementIndex(source, MMS_CHANNEL_BONES, request.parentBone, bone)) return MMS_E_NOT_FOUND;
            if (!model || !model->boneTable || bone >= model->boneCount ||
                bone > uint32_t((std::numeric_limits<int32_t>::max)())) return MMS_E_STALE;
            target = {int32_t(parent), int32_t(bone)};
        }
        bool changed = false;
        return ApplyAccessoryAttachment(app, *history, child, target, changed,
                                        SharedHistory::NativeIntent::ExplicitCommit);
    });
}
MmsResult SetAccessoryAttachmentsFromPlugin(MMDApp& app, const MmsAccessoryAttachmentBatchEditV1& request,
    const std::shared_ptr<SceneEditSourceProof>& sourceProof) noexcept {
    return Boundary([&]() -> MmsResult {
        if (!Valid(&request) || request.reserved || (request.count && !request.edits) ||
            request.count > (1024u * 1024u) / sizeof(MmsAccessoryAttachmentEditV1)) return MMS_E_ARGUMENT;
        if (bool(request.source) != bool(sourceProof)) return MMS_E_STALE;
        if (sourceProof) {
            MmsSceneEditSourceV1 source{{sizeof(source), 1, 0}};
            if (auto result = sourceProof->Query(source)) return result;
            if (source.source != request.source || source.kind != MMS_SCENE_EDIT_SOURCE_HOST_COMMAND ||
                !(source.flags & MMS_SCENE_EDIT_SOURCE_WRITABLE)) return MMS_E_STALE;
        }
        auto* history = NativeHistory(&app);
        if (!history || !app.WindowLayoutReady() || app.sceneRecoveryPending) return MMS_E_NOT_READY;
        if (auto result = history->CheckNativeNavigation()) return result;
        if (auto result = history->CheckNativeEdit()) return result;
        std::vector<AccessoryAttachmentTarget> targets;
        targets.reserve(request.count);
        for (uint32_t index = 0; index < request.count; ++index) {
            const auto& row = request.edits[index];
            if (!Valid(&row) || !ValidObject(row.child)) return MMS_E_ARGUMENT;
            const bool detached = EmptyId(row.parentObject.id);
            if (detached ? (row.parentObject.generation || !EmptyId(row.parentBone)) :
                (!ValidObject(row.parentObject) || EmptyId(row.parentBone))) return MMS_E_ARGUMENT;
            unsigned child = 0;
            if (auto result = Resolve(app, row.child, false, child)) return result;
            const auto* object = app.AccessorySlot(child);
            AccessoryAttachmentValue target{-1, object->parentBone};
            if (!detached) {
                unsigned parent = 0;
                if (auto result = Resolve(app, row.parentObject, true, parent)) return result;
                const auto* raw = app.ModelSlot(parent);
                const auto* model = mdl::Mdl(raw);
                uint32_t bone = 0;
                if (!FindSceneElementIndex(raw, MMS_CHANNEL_BONES, row.parentBone, bone)) return MMS_E_NOT_FOUND;
                if (!model || !model->boneTable || bone >= model->boneCount ||
                    bone > uint32_t((std::numeric_limits<int32_t>::max)())) return MMS_E_STALE;
                target = {int32_t(parent), int32_t(bone)};
            }
            targets.push_back({child, target});
        }
        bool changed = false;
        return ApplyAccessoryAttachments(app, *history, targets, changed, sourceProof);
    });
}
}
#endif
