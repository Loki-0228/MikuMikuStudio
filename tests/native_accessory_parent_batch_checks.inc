// Include after native_accessory_parent_history_checks.inc. These component
// tests use the explicit bound fixture; ordinary ABI dispatch is a host probe.
#include "../src/plugins/scene_edit_source.hpp"
#include <functional>
namespace accessory_parent_batch_checks {
using namespace accessory_parent_checks;
struct Source final : SceneEditSourceProof {
    bool available = true;
    std::uint32_t flags = MMS_SCENE_EDIT_SOURCE_READABLE | MMS_SCENE_EDIT_SOURCE_WRITABLE;
    MmsHandle handle = 17;
    mutable unsigned queries = 0, afterMeasurement = 0;
    mutable bool measured = false;
    unsigned* total = nullptr;
    bool* destroyed = nullptr;
    std::uint64_t charge = 512;
    std::function<void()> inspect;
    ~Source() { if (destroyed) *destroyed = true; }
    MmsResult Query(MmsSceneEditSourceV1& out) const noexcept override {
        ++queries; if (total) ++*total; if (measured) ++afterMeasurement;
        // Host-only test state; no plugin/UI callbacks or message pumping.
        try { if (inspect) inspect(); }
        catch (const std::bad_alloc&) { return MMS_E_MEMORY; }
        catch (...) { return MMS_E_FAILED; }
        if (!available) return MMS_E_STALE;
        out = {Header<MmsSceneEditSourceV1>(), handle, MMS_SCENE_EDIT_SOURCE_HOST_COMMAND, flags};
        return MMS_OK;
    }
    std::uint64_t RetainedBytes() const noexcept override { measured = true; return charge; }
};
bool Pair8(const Scene& f, int model, int bone) { return f.other.parentModel == model && f.other.parentBone == bone; }
struct Unrelated {
    std::array<mdl::AccessoryRecord, 2> objects;
    std::array<std::vector<mdl::AccessoryKey>, 2> keys;
    std::array<std::uint64_t, 2> pools;
    std::uint64_t first, second;
    NumpadView camera;
    unsigned selected, model;
    int frame;
    explicit Unrelated(Scene& f) : objects{f.accessory, f.other},
        keys{GlobalRegistrationKeys(f.app->AccessoryKeys(7)), GlobalRegistrationKeys(f.app->AccessoryKeys(8))},
        pools{mdl::KeyPoolIdentity(f.app->AccessoryKeys(7)), mdl::KeyPoolIdentity(f.app->AccessoryKeys(8))},
        first(f.first.Digest()), second(f.second.Digest()), camera(NumpadRead(*f.app)),
        selected(f.app->SelectedAccessorySlot()), model(f.app->SelectedModelSlot()), frame(f.app->CurrentFrame()) {}
    void CheckCurrent(Scene& f) const {
        std::array<mdl::AccessoryRecord, 2> actual{f.accessory, f.other};
        for (unsigned i = 0; i < actual.size(); ++i) { actual[i].parentModel = objects[i].parentModel; actual[i].parentBone = objects[i].parentBone; }
        Check(AccessoryHudSame(actual[0], objects[0]) && AccessoryHudSame(actual[1], objects[1]) &&
            GlobalRegistrationSame(f.app->AccessoryKeys(7), keys[0]) && GlobalRegistrationSame(f.app->AccessoryKeys(8), keys[1]) &&
            mdl::KeyPoolIdentity(f.app->AccessoryKeys(7)) == pools[0] && mdl::KeyPoolIdentity(f.app->AccessoryKeys(8)) == pools[1] &&
            f.first.Digest() == first && f.second.Digest() == second && NumpadSame(camera, NumpadRead(*f.app)) &&
            f.app->SelectedAccessorySlot() == selected && f.app->SelectedModelSlot() == model && f.app->CurrentFrame() == frame,
            "batch changes only complete parent pairs, preserving every key, local pose, selection and frame");
    }
};
std::vector<AccessoryAttachmentTarget> Two() { return {{7, {1, 1}}, {8, {0, 1}}}; }
void CohortAndSourceRetirement() {
    Scene f; NativePoseTestBinding binding(*f.app, f.history);
    Check(f.history.SetMode(Mode::ExplicitOnly) == MMS_OK, "batch is explicit with adjustment recording disabled");
    unsigned queries = 0; bool destroyed = false; auto proof = std::make_shared<Source>();
    proof->total = &queries; proof->destroyed = &destroyed;
    Unrelated unrelated(f); bool changed = false;
    Check(ApplyAccessoryAttachments(*f.app, f.history, Two(), changed, proof) == MMS_OK && changed &&
        Pair(f, 1, 1) && Pair8(f, 0, 1) && f.history.UndoCount() == 1,
        "two native parent pairs publish as one explicit cohort and one Undo node");
    unrelated.CheckCurrent(f);
    const auto before = queries; proof.reset();
    Check(destroyed, "batch history keeps no strong reference to the expired host input scope");
    Check(f.history.History(false) == MMS_OK && Pair(f, 0, 0) && Pair8(f, -1, 0) &&
        f.history.History(true) == MMS_OK && Pair(f, 1, 1) && Pair8(f, 0, 1) && queries == before,
        "whole-cohort Undo and Redo survive scope retirement without querying the old proof");
    unrelated.CheckCurrent(f);
}
void NoopsAndRefusals() {
    Scene f; NativePoseTestBinding binding(*f.app, f.history); bool changed = false;
    ComboWrites models(f.models), bones(f.bones);
    Check(ApplyAccessoryAttachments(*f.app, f.history, {{7, {0, 0}}, {8, {0, 1}}}, changed) == MMS_OK && changed &&
        Pair(f, 0, 0) && Pair8(f, 0, 1) && !models.writes && !bones.writes && f.history.UndoCount() == 1,
        "a selected NoOp row does not refresh its combos when only the other accessory changed");
    ForgetSceneObject(&f.accessory); SceneObjectIdentity(&f.accessory);
    Check(f.history.History(false) == MMS_OK && Pair8(f, -1, 0) && f.history.History(true) == MMS_OK && Pair8(f, 0, 1),
        "a batch's initial-only NoOp identity does not become a permanent dependency of its changed rows");
    Check(f.history.History(false) == MMS_OK, "seed batch redo before all-NoOp inputs");
    f.app->SceneModified() = f.app->RecordedFrameCountByte1() = 0;
    std::uint64_t before = 0, after = 0; Check(f.history.Revision(before) == MMS_OK, "capture batch NoOp revision");
    for (const auto& rows : {std::vector<AccessoryAttachmentTarget>{}, std::vector<AccessoryAttachmentTarget>{{7, {0, 0}}, {8, {-1, 0}}}}) {
        changed = true;
        Check(ApplyAccessoryAttachments(*f.app, f.history, rows, changed) == MMS_OK && !changed && f.history.RedoCount() == 1 &&
            f.history.Revision(after) == MMS_OK && after == before && !f.app->SceneModified() && !f.app->RecordedFrameCountByte1() &&
            !models.writes && !bones.writes, "empty and all-NoOp batches preserve redo, revision, flags and unrelated controls");
    }
    for (const auto& rows : {std::vector<AccessoryAttachmentTarget>{{7, {1, 1}}, {7, {0, 1}}},
        std::vector<AccessoryAttachmentTarget>{{7, {1, 1}}, {8, {0, 2}}}}) {
        changed = true;
        Check(ApplyAccessoryAttachments(*f.app, f.history, rows, changed) == MMS_E_ARGUMENT && !changed &&
            Pair(f, 0, 0) && Pair8(f, -1, 0) && f.history.RedoCount() == 1,
            "duplicate children and a later invalid parent bone reject every row before publication");
    }
    auto proof = std::make_shared<Source>(); proof->flags = MMS_SCENE_EDIT_SOURCE_READABLE;
    changed = true;
    Check(ApplyAccessoryAttachments(*f.app, f.history, {}, changed, proof) != MMS_OK && !changed && f.history.RedoCount() == 1,
        "even an empty batch requires a readable and writable nonzero host source");
    proof->flags |= MMS_SCENE_EDIT_SOURCE_WRITABLE; proof->charge = UINT64_MAX;
    Check(ApplyAccessoryAttachments(*f.app, f.history, Two(), changed, proof) == MMS_E_MEMORY && !changed &&
        Pair(f, 0, 0) && Pair8(f, -1, 0) && f.history.RedoCount() == 1, "an unmeasurable weak source allocation refuses the entire batch");
}
void AdmissionAndPostQueryProofs() {
    Scene f; StorageStore storage; auto proof = std::make_shared<Source>(); bool canceled = false;
    SharedHistory journal(storage, [&] {
        if (proof->afterMeasurement) { proof->available = false; canceled = true; }
        return MMS_OK;
    });
    NativePoseTestBinding binding(*f.app, journal); bool changed = true;
    Check(ApplyAccessoryAttachments(*f.app, journal, Two(), changed, proof) != MMS_OK && canceled && !changed &&
        Pair(f, 0, 0) && Pair8(f, -1, 0) && !journal.UndoCount(),
        "source cancellation by the later journal admission gate invalidates the complete prepared cohort");
    proof->available = true; proof->measured = false; proof->afterMeasurement = 0;
    proof->inspect = [&] { if (proof->measured) f.other.parentBone = 1; };
    changed = true;
    Check(ApplyAccessoryAttachments(*f.app, journal, Two(), changed, proof) != MMS_OK && !changed && Pair(f, 0, 0) &&
        Pair8(f, -1, 1) && !journal.UndoCount(), "native sources are revalidated after a source query and foreign changes are never overwritten");
    proof->inspect = {}; f.other.parentBone = 0;
}
void BudgetAndAllocationFailures() {
    Scene f; NativePoseTestBinding binding(*f.app, f.history); bool changed = true;
    Check(f.history.Configure(Mode::ExplicitOnly, 32, 1) == MMS_OK &&
        ApplyAccessoryAttachments(*f.app, f.history, Two(), changed) == MMS_E_MEMORY && !changed &&
        Pair(f, 0, 0) && Pair8(f, -1, 0) && !f.history.UndoCount(), "batch resource admission rejects a too-small common budget before either parent changes");
    Check(f.history.Configure(Mode::ExplicitOnly, 32, 256ull * 1024 * 1024) == MMS_OK, "restore complete batch resource budget");
    bool completed = false;
    for (int failure = 0; failure < 512; ++failure) {
        Check(f.history.Reset() == MMS_OK, "reset the batch allocation fixture outside injection"); f.history.Collect();
        f.accessory.parentModel = 0; f.accessory.parentBone = 0; f.other.parentModel = -1; f.other.parentBone = 0;
        f.app->SceneModified() = f.app->RecordedFrameCountByte1() = 0;
        const auto rows = Two(); changed = false; failAfter = failure;
        const auto result = ApplyAccessoryAttachments(*f.app, f.history, rows, changed); const auto remaining = failAfter; failAfter = -1;
        if (result == MMS_OK) {
            Check(changed && Pair(f, 1, 1) && Pair8(f, 0, 1) && f.history.UndoCount() == 1,
                "post-publication UI failure cannot partially undo or duplicate a batch");
            if (remaining > 0) { completed = true; break; }
        } else Check(!changed && Pair(f, 0, 0) && Pair8(f, -1, 0) && !f.history.UndoCount() &&
            !f.app->SceneModified() && !f.app->RecordedFrameCountByte1(), "every batch allocation failure preserves both parent pairs and the journal");
    }
    Check(completed, "whole-batch allocation sweep reaches uninjected completion");
}
void NoAllocationCohortPublication() {
    Scene f; NativePoseTestBinding binding(*f.app, f.history); auto proof = std::make_shared<Source>(); bool injected = false;
    proof->inspect = [&] {
        // First measured query validates Prepare; the next is Commit's final
        // query under the journal gate. Everything after it must publish
        // without allocation, even if the later best-effort UI cannot refresh.
        if (proof->measured && proof->afterMeasurement == 2) { failAfter = 0; injected = true; }
    };
    const auto rows = Two(); bool changed = false;
    const auto result = ApplyAccessoryAttachments(*f.app, f.history, rows, changed, proof); failAfter = -1;
    Check(injected && result == MMS_OK && changed && Pair(f, 1, 1) && Pair8(f, 0, 1) && f.history.UndoCount() == 1,
        "the complete cohort publishes without allocation after its final source and native validation");
}
}
void NativeAccessoryParentBatchChecks() {
    accessory_parent_batch_checks::CohortAndSourceRetirement();
    accessory_parent_batch_checks::NoopsAndRefusals();
    accessory_parent_batch_checks::AdmissionAndPostQueryProofs();
    accessory_parent_batch_checks::BudgetAndAllocationFailures();
    accessory_parent_batch_checks::NoAllocationCohortPublication();
}
