#include "mikumikustudio/modern_edit_tools.hpp"

#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/bone_key_pool.hpp"
#include "mikumikustudio/global_key_layout.hpp"
#include "mikumikustudio/key_pool.hpp"
#include "mikumikustudio/model.hpp"
#include "shared_history.hpp"

#include <cmath>
#include <cstring>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace mikumikustudio::plugins {
namespace {

bool Finite3(const float v[3]) noexcept {
    return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]);
}

bool Finite4(const float v[4]) noexcept {
    return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]) && std::isfinite(v[3]);
}

bool NormalizeQuat(const float in[4], float out[4]) noexcept {
    if (!Finite4(in)) return false;
    const double n2 = double(in[0]) * in[0] + double(in[1]) * in[1] +
                      double(in[2]) * in[2] + double(in[3]) * in[3];
    if (!(n2 > 1e-12) || !std::isfinite(n2)) return false;
    const double inv = 1.0 / std::sqrt(n2);
    out[0] = static_cast<float>(in[0] * inv);
    out[1] = static_cast<float>(in[1] * inv);
    out[2] = static_cast<float>(in[2] * inv);
    out[3] = static_cast<float>(in[3] * inv);
    return true;
}

void MulQuat(const float a[4], const float b[4], float out[4]) noexcept {
    const float x = a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1];
    const float y = a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0];
    const float z = a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3];
    const float w = a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2];
    out[0] = x; out[1] = y; out[2] = z; out[3] = w;
}

std::string FixedName(const char* src, size_t maxLen) {
    if (!src) return {};
    size_t n = 0;
    while (n < maxLen && src[n] != '\0') ++n;
    return std::string(src, n);
}

int32_t FindMatchingBone(const mdl::ModelRecord& sourceModel, int32_t sourceBoneIndex,
                         const mdl::ModelRecord& targetModel) noexcept {
    if (sourceBoneIndex < 0 || static_cast<uint32_t>(sourceBoneIndex) >= sourceModel.boneCount) return -1;
    if (!sourceModel.boneTable || !targetModel.boneTable || !targetModel.boneCount) return -1;
    const auto& src = sourceModel.boneTable[sourceBoneIndex];
    const std::string jp = FixedName(src.name, sizeof(src.name));
    const std::string en = FixedName(src.nameEn, sizeof(src.nameEn));
    if (!jp.empty()) {
        int32_t match = -1;
        for (uint32_t i = 0; i < targetModel.boneCount; ++i) {
            if (FixedName(targetModel.boneTable[i].name, sizeof(targetModel.boneTable[i].name)) == jp) {
                if (match >= 0) return -1;  // ambiguous duplicate name
                match = static_cast<int32_t>(i);
            }
        }
        if (match >= 0) return match;
    }
    if (!en.empty()) {
        int32_t match = -1;
        for (uint32_t i = 0; i < targetModel.boneCount; ++i) {
            if (FixedName(targetModel.boneTable[i].nameEn, sizeof(targetModel.boneTable[i].nameEn)) == en) {
                if (match >= 0) return -1;  // ambiguous duplicate name
                match = static_cast<int32_t>(i);
            }
        }
        if (match >= 0) return match;
    }
    return -1;
}

bool CreatesParentCycle(MMDApp& app, int32_t childSlot, int32_t candidateParentSlot) noexcept {
    if (childSlot == candidateParentSlot) return true;
    int32_t current = candidateParentSlot;
    for (unsigned depth = 0; depth < kModelSlotCount; ++depth) {
        if (current < 0 || static_cast<unsigned>(current) >= kModelSlotCount) return false;
        auto* raw = app.ModelSlot(static_cast<unsigned>(current));
        if (!raw) return false;
        const auto* model = mdl::Mdl(raw);
        if (!model || !model->boneOrderTable || !model->boneOrderCount) return false;
        const auto* table = static_cast<const mdl::BoneOrderEntry*>(model->boneOrderTable);
        int32_t next = -1;
        for (uint32_t i = 0; i < model->boneOrderCount; ++i) {
            if (table[i].linkedModel == childSlot) return true;
            if (table[i].linkedModel >= 0 && table[i].linkedModel < static_cast<int32_t>(kModelSlotCount))
                next = table[i].linkedModel;
        }
        if (next < 0) return false;
        current = next;
    }
    return true;
}

struct BoneKeyEntryEdit {
    size_t slot = 0;
    mdl::BoneKey before{};
    mdl::BoneKey after{};
};

struct BoneKeyBatchChange final : HistoryChange, std::enable_shared_from_this<BoneKeyBatchChange> {
    MMDApp& app;
    const DWORD thread = GetCurrentThreadId();
    const uint64_t scene;
    const unsigned modelSlot;
    const unsigned char* const modelPtr;
    const mdl::BoneKey* const poolPtr;
    const uint64_t poolIdentity;
    const size_t poolCapacity;
    const std::vector<BoneKeyEntryEdit> edits;
    uint64_t serial = 1;
    bool applied = false;

    BoneKeyBatchChange(MMDApp& a, unsigned slot, const unsigned char* mp, const mdl::BoneKey* pp,
                       uint64_t pid, size_t cap, std::vector<BoneKeyEntryEdit> e)
        : app(a), scene(a.SceneGeneration()), modelSlot(slot), modelPtr(mp), poolPtr(pp),
          poolIdentity(pid), poolCapacity(cap), edits(std::move(e)) {}

    bool Structure() const noexcept {
        if (thread != GetCurrentThreadId() || app.SceneGeneration() != scene) return false;
        auto* raw = app.ModelSlot(modelSlot);
        if (raw != modelPtr || !raw) return false;
        const auto* model = mdl::Mdl(raw);
        return model && model->boneKeys == poolPtr &&
            mdl::BoneKeyPoolIdentity(model->boneKeys) == poolIdentity &&
            mdl::BoneKeyCapacity(*model) == poolCapacity;
    }

    bool Current(bool expectedApplied) const noexcept {
        if (!Structure()) return false;
        const auto* model = mdl::Mdl(app.ModelSlot(modelSlot));
        for (const auto& edit : edits) {
            if (edit.slot >= poolCapacity) return false;
            const auto& want = expectedApplied ? edit.after : edit.before;
            if (std::memcmp(&model->boneKeys[edit.slot], &want, sizeof(want)) != 0) return false;
        }
        return true;
    }

    struct Candidate final : PreparedHistoryChange {
        std::shared_ptr<BoneKeyBatchChange> owner;
        const bool forward;
        const uint64_t serial;
        bool consumed = false;
        Candidate(std::shared_ptr<BoneKeyBatchChange> o, bool f)
            : owner(std::move(o)), forward(f), serial(owner->serial) {}
        bool IsCurrent() const noexcept override {
            return !consumed && owner->serial == serial && owner->applied != forward &&
                owner->Current(owner->applied);
        }
        void Publish() noexcept override {
            if (!IsCurrent()) std::terminate();
            consumed = true;
            auto* model = mdl::Mdl(owner->app.ModelSlot(owner->modelSlot));
            for (const auto& edit : owner->edits)
                model->boneKeys[edit.slot] = forward ? edit.after : edit.before;
            owner->applied = forward;
            ++owner->serial;
        }
    };

    MmsResult Prepare(bool forward, std::unique_ptr<PreparedHistoryChange>& out) noexcept override {
        out.reset();
        if (applied == forward || !Current(applied)) return MMS_E_STALE;
        try {
            out = std::make_unique<Candidate>(this->shared_from_this(), forward);
            return MMS_OK;
        } catch (...) { return MMS_E_MEMORY; }
    }
    uint64_t RetainedBytes() const noexcept override {
        return sizeof(*this) + edits.size() * sizeof(BoneKeyEntryEdit);
    }
    bool RequiresPhysicsReset() const noexcept override { return true; }
    HistoryEffects Effects() const noexcept override { return HistoryEffects::All; }
};

struct CameraKeyEntryEdit {
    size_t slot = 0;
    mdl::CameraKey before{};
    mdl::CameraKey after{};
};

struct CameraKeyBatchChange final : HistoryChange, std::enable_shared_from_this<CameraKeyBatchChange> {
    MMDApp& app;
    const DWORD thread = GetCurrentThreadId();
    const uint64_t scene;
    const mdl::CameraKey* const poolPtr;
    const uint64_t poolIdentity;
    const size_t poolCapacity;
    const std::vector<CameraKeyEntryEdit> edits;
    uint64_t serial = 1;
    bool applied = false;

    CameraKeyBatchChange(MMDApp& a, const mdl::CameraKey* pp, uint64_t pid, size_t cap,
                         std::vector<CameraKeyEntryEdit> e)
        : app(a), scene(a.SceneGeneration()), poolPtr(pp), poolIdentity(pid), poolCapacity(cap),
          edits(std::move(e)) {}

    bool Structure() const noexcept {
        return thread == GetCurrentThreadId() && app.SceneGeneration() == scene &&
            app.CameraKeys() == poolPtr &&
            mdl::KeyPoolIdentity(app.CameraKeys()) == poolIdentity &&
            mdl::KeyPoolCapacity(app.CameraKeys()) == poolCapacity;
    }

    bool Current(bool expectedApplied) const noexcept {
        if (!Structure()) return false;
        const auto* keys = app.CameraKeys();
        for (const auto& edit : edits) {
            if (edit.slot >= poolCapacity) return false;
            const auto& want = expectedApplied ? edit.after : edit.before;
            if (std::memcmp(&keys[edit.slot], &want, sizeof(want)) != 0) return false;
        }
        return true;
    }

    struct Candidate final : PreparedHistoryChange {
        std::shared_ptr<CameraKeyBatchChange> owner;
        const bool forward;
        const uint64_t serial;
        bool consumed = false;
        Candidate(std::shared_ptr<CameraKeyBatchChange> o, bool f)
            : owner(std::move(o)), forward(f), serial(owner->serial) {}
        bool IsCurrent() const noexcept override {
            return !consumed && owner->serial == serial && owner->applied != forward &&
                owner->Current(owner->applied);
        }
        void Publish() noexcept override {
            if (!IsCurrent()) std::terminate();
            consumed = true;
            auto* keys = owner->app.CameraKeys();
            for (const auto& edit : owner->edits)
                keys[edit.slot] = forward ? edit.after : edit.before;
            owner->applied = forward;
            ++owner->serial;
        }
    };

    MmsResult Prepare(bool forward, std::unique_ptr<PreparedHistoryChange>& out) noexcept override {
        out.reset();
        if (applied == forward || !Current(applied)) return MMS_E_STALE;
        try {
            out = std::make_unique<Candidate>(this->shared_from_this(), forward);
            return MMS_OK;
        } catch (...) { return MMS_E_MEMORY; }
    }
    uint64_t RetainedBytes() const noexcept override {
        return sizeof(*this) + edits.size() * sizeof(CameraKeyEntryEdit);
    }
    bool RequiresPhysicsReset() const noexcept override { return false; }
    HistoryEffects Effects() const noexcept override { return HistoryEffects::All; }
};

struct OrderEntryEdit {
    uint32_t index = 0;
    int32_t beforeModel = -1;
    int32_t beforeBone = -1;
    int32_t afterModel = -1;
    int32_t afterBone = -1;
};

struct SelectorStateEdit {
    size_t keySlot = 0;
    uint32_t entryIndex = 0;
    mdl::BoneReference before{-1, -1};
    mdl::BoneReference after{-1, -1};
};

struct ExternalParentTransferChange final : HistoryChange, std::enable_shared_from_this<ExternalParentTransferChange> {
    MMDApp& app;
    const DWORD thread = GetCurrentThreadId();
    const uint64_t scene;
    const unsigned childSlot;
    const unsigned char* const childPtr;
    const mdl::BoneOrderEntry* const orderPtr;
    const uint32_t orderCount;
    const mdl::DisplayKey* const displayPtr;
    const uint64_t displayIdentity;
    const size_t displayCapacity;
    const std::vector<OrderEntryEdit> orderEdits;
    const std::vector<SelectorStateEdit> keyEdits;
    uint64_t serial = 1;
    bool applied = false;

    ExternalParentTransferChange(MMDApp& a, unsigned slot, const unsigned char* cp,
                                 const mdl::BoneOrderEntry* op, uint32_t oc,
                                 const mdl::DisplayKey* dp, uint64_t did, size_t dcap,
                                 std::vector<OrderEntryEdit> oe, std::vector<SelectorStateEdit> ke)
        : app(a), scene(a.SceneGeneration()), childSlot(slot), childPtr(cp),
          orderPtr(op), orderCount(oc), displayPtr(dp), displayIdentity(did), displayCapacity(dcap),
          orderEdits(std::move(oe)), keyEdits(std::move(ke)) {}

    bool Structure() const noexcept {
        if (thread != GetCurrentThreadId() || app.SceneGeneration() != scene) return false;
        auto* raw = app.ModelSlot(childSlot);
        if (raw != childPtr || !raw) return false;
        const auto* model = mdl::Mdl(raw);
        if (!model) return false;
        if (!orderEdits.empty()) {
            if (static_cast<const mdl::BoneOrderEntry*>(model->boneOrderTable) != orderPtr ||
                model->boneOrderCount != orderCount)
                return false;
        }
        if (!keyEdits.empty()) {
            if (model->displayKeys != displayPtr ||
                mdl::KeyPoolIdentity(model->displayKeys) != displayIdentity ||
                mdl::KeyPoolCapacity(model->displayKeys) != displayCapacity)
                return false;
        }
        return true;
    }

    bool Current(bool expectedApplied) const noexcept {
        if (!Structure()) return false;
        const auto* model = mdl::Mdl(app.ModelSlot(childSlot));
        if (!orderEdits.empty()) {
            const auto* table = static_cast<const mdl::BoneOrderEntry*>(model->boneOrderTable);
            for (const auto& edit : orderEdits) {
                if (edit.index >= orderCount) return false;
                const int32_t wantM = expectedApplied ? edit.afterModel : edit.beforeModel;
                const int32_t wantB = expectedApplied ? edit.afterBone : edit.beforeBone;
                if (table[edit.index].linkedModel != wantM || table[edit.index].linkedBone != wantB)
                    return false;
            }
        }
        for (const auto& edit : keyEdits) {
            if (edit.keySlot >= displayCapacity) return false;
            const auto& key = model->displayKeys[edit.keySlot];
            if (!key.selectorStates) return false;
            const auto& want = expectedApplied ? edit.after : edit.before;
            if (key.selectorStates[edit.entryIndex].modelIndex != want.modelIndex ||
                key.selectorStates[edit.entryIndex].boneIndex != want.boneIndex)
                return false;
        }
        return true;
    }

    struct Candidate final : PreparedHistoryChange {
        std::shared_ptr<ExternalParentTransferChange> owner;
        const bool forward;
        const uint64_t serial;
        bool consumed = false;
        Candidate(std::shared_ptr<ExternalParentTransferChange> o, bool f)
            : owner(std::move(o)), forward(f), serial(owner->serial) {}
        bool IsCurrent() const noexcept override {
            return !consumed && owner->serial == serial && owner->applied != forward &&
                owner->Current(owner->applied);
        }
        void Publish() noexcept override {
            if (!IsCurrent()) std::terminate();
            consumed = true;
            auto* model = mdl::Mdl(owner->app.ModelSlot(owner->childSlot));
            if (!owner->orderEdits.empty()) {
                auto* table = static_cast<mdl::BoneOrderEntry*>(model->boneOrderTable);
                for (const auto& edit : owner->orderEdits) {
                    table[edit.index].linkedModel = forward ? edit.afterModel : edit.beforeModel;
                    table[edit.index].linkedBone = forward ? edit.afterBone : edit.beforeBone;
                }
            }
            for (const auto& edit : owner->keyEdits) {
                const auto& val = forward ? edit.after : edit.before;
                model->displayKeys[edit.keySlot].selectorStates[edit.entryIndex] = val;
            }
            owner->applied = forward;
            ++owner->serial;
        }
    };

    MmsResult Prepare(bool forward, std::unique_ptr<PreparedHistoryChange>& out) noexcept override {
        out.reset();
        if (applied == forward || !Current(applied)) return MMS_E_STALE;
        try {
            out = std::make_unique<Candidate>(this->shared_from_this(), forward);
            return MMS_OK;
        } catch (...) { return MMS_E_MEMORY; }
    }
    uint64_t RetainedBytes() const noexcept override {
        return sizeof(*this) + orderEdits.size() * sizeof(OrderEntryEdit) +
            keyEdits.size() * sizeof(SelectorStateEdit);
    }
    bool RequiresPhysicsReset() const noexcept override { return true; }
    HistoryEffects Effects() const noexcept override { return HistoryEffects::All; }
};

}  // namespace

MmsResult ApplySelectedBoneKeyAdjustment(MMDApp& app, SharedHistory& history,
                                         unsigned modelSlot,
                                         const BoneKeyAdjustment& adj,
                                         uint32_t* outCount) noexcept {
    if (outCount) *outCount = 0;
    try {
        if (modelSlot >= kModelSlotCount) return MMS_E_ARGUMENT;
        if (!Finite3(adj.positionDelta)) return MMS_E_ARGUMENT;
        float deltaQuat[4]{};
        if (!NormalizeQuat(adj.rotationDeltaQuat, deltaQuat)) return MMS_E_ARGUMENT;
        auto* raw = app.ModelSlot(modelSlot);
        if (!raw) return MMS_E_NOT_FOUND;
        const auto* model = mdl::Mdl(raw);
        if (!model || !model->boneKeys) return MMS_E_NOT_READY;
        const size_t capacity = mdl::BoneKeyCapacity(*model);
        const uint64_t poolIdentity = mdl::BoneKeyPoolIdentity(model->boneKeys);
        std::vector<BoneKeyEntryEdit> edits;
        for (size_t i = 0; i < capacity; ++i) {
            const auto& k = model->boneKeys[i];
            if (!k.allocated) continue;
            if (!Finite3(k.position) || !Finite4(k.rotation)) return MMS_E_ARGUMENT;
            mdl::BoneKey after = k;
            after.position[0] += adj.positionDelta[0];
            after.position[1] += adj.positionDelta[1];
            after.position[2] += adj.positionDelta[2];
            float rot[4]{};
            MulQuat(deltaQuat, k.rotation, rot);
            if (!NormalizeQuat(rot, after.rotation)) return MMS_E_ARGUMENT;
            if (std::memcmp(&k, &after, sizeof(k)) != 0)
                edits.push_back({i, k, after});
        }
        if (edits.empty()) return MMS_OK;
        const uint32_t count = static_cast<uint32_t>(edits.size());
        auto change = std::make_shared<BoneKeyBatchChange>(
            app, modelSlot, raw, model->boneKeys, poolIdentity, capacity, std::move(edits));
        std::unique_ptr<SharedHistory::NativeTransaction> tx;
        if (auto r = history.PrepareNative({"Batch adjust bone keys", HistoryKind::ModelKeys},
                                           std::move(change), tx, SharedHistory::NativeIntent::ExplicitCommit))
            return r;
        if (auto r = history.CommitNative(std::move(tx))) return r;
        if (outCount) *outCount = count;
        return MMS_OK;
    } catch (...) {
        return MMS_E_MEMORY;
    }
}

MmsResult ApplySelectedCameraKeyAdjustment(MMDApp& app, SharedHistory& history,
                                           const CameraKeyAdjustment& adj,
                                           uint32_t* outCount) noexcept {
    if (outCount) *outCount = 0;
    try {
        if (!Finite3(adj.eyeDelta) || !Finite3(adj.targetDelta) || !std::isfinite(adj.distanceDelta))
            return MMS_E_ARGUMENT;
        auto* keys = app.CameraKeys();
        if (!keys) return MMS_E_NOT_READY;
        const size_t capacity = mdl::KeyPoolCapacity(keys);
        const uint64_t poolIdentity = mdl::KeyPoolIdentity(keys);
        std::vector<CameraKeyEntryEdit> edits;
        for (size_t i = 0; i < capacity; ++i) {
            const auto& k = keys[i];
            if (!k.selected) continue;
            if (!Finite3(k.eye) || !Finite3(k.target) || !std::isfinite(k.distance)) return MMS_E_ARGUMENT;
            const int64_t nextFov = static_cast<int64_t>(k.fov) + static_cast<int64_t>(adj.fovDelta);
            if (nextFov < 1 || nextFov > 179) return MMS_E_ARGUMENT;
            mdl::CameraKey after = k;
            after.eye[0] += adj.eyeDelta[0];
            after.eye[1] += adj.eyeDelta[1];
            after.eye[2] += adj.eyeDelta[2];
            after.target[0] += adj.targetDelta[0];
            after.target[1] += adj.targetDelta[1];
            after.target[2] += adj.targetDelta[2];
            after.distance += adj.distanceDelta;
            after.fov = static_cast<int32_t>(nextFov);
            if (std::memcmp(&k, &after, sizeof(k)) != 0)
                edits.push_back({i, k, after});
        }
        if (edits.empty()) return MMS_OK;
        const uint32_t count = static_cast<uint32_t>(edits.size());
        auto change = std::make_shared<CameraKeyBatchChange>(
            app, keys, poolIdentity, capacity, std::move(edits));
        std::unique_ptr<SharedHistory::NativeTransaction> tx;
        if (auto r = history.PrepareNative({"Batch adjust camera keys", HistoryKind::GlobalKeys},
                                           std::move(change), tx, SharedHistory::NativeIntent::ExplicitCommit))
            return r;
        if (auto r = history.CommitNative(std::move(tx))) return r;
        if (outCount) *outCount = count;
        return MMS_OK;
    } catch (...) {
        return MMS_E_MEMORY;
    }
}

MmsResult TransferExternalParent(MMDApp& app, SharedHistory& history,
                                 const ExternalParentTransferRequest& req,
                                 ExternalParentTransferResult* out) noexcept {
    if (out) *out = {};
    try {
        if (req.childSlot < 0 || static_cast<unsigned>(req.childSlot) >= kModelSlotCount ||
            req.targetParentSlot < 0 || static_cast<unsigned>(req.targetParentSlot) >= kModelSlotCount)
            return MMS_E_ARGUMENT;
        if (req.childSlot == req.targetParentSlot) return MMS_E_ARGUMENT;
        auto* childRaw = app.ModelSlot(static_cast<unsigned>(req.childSlot));
        auto* targetRaw = app.ModelSlot(static_cast<unsigned>(req.targetParentSlot));
        if (!childRaw || !targetRaw) return MMS_E_NOT_FOUND;
        const auto* child = mdl::Mdl(childRaw);
        const auto* target = mdl::Mdl(targetRaw);
        if (!child || !target || !child->boneOrderTable || !child->boneOrderCount) return MMS_E_NOT_READY;
        if (CreatesParentCycle(app, req.childSlot, req.targetParentSlot)) {
            if (out) out->skippedCycle = 1;
            return MMS_E_ARGUMENT;
        }

        ExternalParentTransferResult stats{};
        std::unordered_map<uint64_t, int32_t> boneCache;
        const auto mapBone = [&](int32_t oldModel, int32_t oldBone) -> int32_t {
            if (oldModel < 0 || static_cast<unsigned>(oldModel) >= kModelSlotCount || oldModel == req.targetParentSlot)
                return -1;
            const uint64_t key = (static_cast<uint64_t>(static_cast<uint32_t>(oldModel)) << 32) |
                                 static_cast<uint32_t>(oldBone);
            if (auto it = boneCache.find(key); it != boneCache.end()) return it->second;
            auto* oldRaw = app.ModelSlot(static_cast<unsigned>(oldModel));
            const auto* oldM = oldRaw ? mdl::Mdl(oldRaw) : nullptr;
            const int32_t mapped = oldM ? FindMatchingBone(*oldM, oldBone, *target) : -1;
            boneCache.emplace(key, mapped);
            return mapped;
        };

        std::vector<OrderEntryEdit> orderEdits;
        const auto* orderTable = static_cast<const mdl::BoneOrderEntry*>(child->boneOrderTable);
        if (req.transferCurrent) {
            for (uint32_t i = 0; i < child->boneOrderCount; ++i) {
                const auto& entry = orderTable[i];
                if (entry.linkedModel < 0 || entry.linkedModel == req.targetParentSlot) continue;
                const int32_t mapped = mapBone(entry.linkedModel, entry.linkedBone);
                if (mapped < 0) { ++stats.skippedUnmatched; continue; }
                orderEdits.push_back({i, entry.linkedModel, entry.linkedBone, req.targetParentSlot, mapped});
                ++stats.currentUpdated;
            }
        }

        std::vector<SelectorStateEdit> keyEdits;
        uint64_t displayIdentity = 0;
        size_t displayCapacity = 0;
        if (req.transferKeys && child->displayKeys) {
            displayIdentity = mdl::KeyPoolIdentity(child->displayKeys);
            displayCapacity = mdl::KeyPoolCapacity(child->displayKeys);
            for (size_t k = 0; k < displayCapacity; ++k) {
                const auto& key = child->displayKeys[k];
                if (!key.allocated || !key.selectorStates) continue;
                for (uint32_t i = 0; i < child->boneOrderCount; ++i) {
                    const auto ref = key.selectorStates[i];
                    if (ref.modelIndex < 0 || ref.modelIndex == req.targetParentSlot) continue;
                    const int32_t mapped = mapBone(ref.modelIndex, ref.boneIndex);
                    if (mapped < 0) { ++stats.skippedUnmatched; continue; }
                    keyEdits.push_back({k, i, ref, {req.targetParentSlot, mapped}});
                    ++stats.keysUpdated;
                }
            }
        }

        if (orderEdits.empty() && keyEdits.empty()) {
            if (out) *out = stats;
            return MMS_OK;
        }

        auto change = std::make_shared<ExternalParentTransferChange>(
            app, static_cast<unsigned>(req.childSlot), childRaw,
            orderTable, child->boneOrderCount,
            child->displayKeys, displayIdentity, displayCapacity,
            std::move(orderEdits), std::move(keyEdits));
        std::unique_ptr<SharedHistory::NativeTransaction> tx;
        if (auto r = history.PrepareNative({"Transfer external parent", HistoryKind::Model},
                                           std::move(change), tx, SharedHistory::NativeIntent::ExplicitCommit))
            return r;
        if (auto r = history.CommitNative(std::move(tx))) return r;
        if (out) *out = stats;
        return MMS_OK;
    } catch (...) {
        return MMS_E_MEMORY;
    }
}

MmsResult TransferBoneExternalParentKeys(MMDApp& app, SharedHistory& history,
                                         unsigned childSlot, uint32_t orderIndex,
                                         int32_t targetModelSlot, int32_t targetBoneIndex,
                                         ExternalParentTransferResult* out) noexcept {
    if (out) *out = {};
    try {
        if (childSlot >= kModelSlotCount) return MMS_E_ARGUMENT;
        if (targetModelSlot == static_cast<int32_t>(childSlot)) return MMS_E_ARGUMENT;
        if (targetModelSlot >= static_cast<int32_t>(kModelSlotCount)) return MMS_E_ARGUMENT;
        if (targetModelSlot >= 0) {
            if (!app.ModelSlot(static_cast<unsigned>(targetModelSlot))) return MMS_E_NOT_FOUND;
            if (CreatesParentCycle(app, static_cast<int32_t>(childSlot), targetModelSlot)) {
                if (out) out->skippedCycle = 1;
                return MMS_E_ARGUMENT;
            }
        }
        unsigned char* childRaw = app.ModelSlot(static_cast<int>(childSlot));
        if (!childRaw) return MMS_E_NOT_FOUND;
        const auto* child = mdl::Mdl(childRaw);
        if (!child || !child->boneOrderTable || orderIndex >= child->boneOrderCount)
            return MMS_E_ARGUMENT;

        const int32_t resolvedBone = targetModelSlot >= 0 ? targetBoneIndex : 0;
        ExternalParentTransferResult stats{};
        std::vector<OrderEntryEdit> orderEdits;
        const auto* orderTable = static_cast<const mdl::BoneOrderEntry*>(child->boneOrderTable);
        const auto& cur = orderTable[orderIndex];
        if (cur.linkedModel != targetModelSlot || cur.linkedBone != resolvedBone) {
            orderEdits.push_back({orderIndex, cur.linkedModel, cur.linkedBone, targetModelSlot, resolvedBone});
            stats.currentUpdated = 1;
        }

        std::vector<SelectorStateEdit> keyEdits;
        uint64_t displayIdentity = 0;
        size_t displayCapacity = 0;
        if (child->displayKeys) {
            displayIdentity = mdl::KeyPoolIdentity(child->displayKeys);
            displayCapacity = mdl::KeyPoolCapacity(child->displayKeys);
            for (size_t k = 0; k < displayCapacity; ++k) {
                const auto& key = child->displayKeys[k];
                if (!key.allocated || !key.selectorStates) continue;
                const auto ref = key.selectorStates[orderIndex];
                if (ref.modelIndex == targetModelSlot && ref.boneIndex == resolvedBone) continue;
                keyEdits.push_back({k, orderIndex, ref, {targetModelSlot, resolvedBone}});
                ++stats.keysUpdated;
            }
        }

        if (orderEdits.empty() && keyEdits.empty()) {
            if (out) *out = stats;
            return MMS_OK;
        }

        auto change = std::make_shared<ExternalParentTransferChange>(
            app, childSlot, childRaw,
            orderTable, child->boneOrderCount,
            child->displayKeys, displayIdentity, displayCapacity,
            std::move(orderEdits), std::move(keyEdits));
        std::unique_ptr<SharedHistory::NativeTransaction> tx;
        if (auto r = history.PrepareNative({"Transfer bone external parent keys", HistoryKind::Model},
                                           std::move(change), tx, SharedHistory::NativeIntent::ExplicitCommit))
            return r;
        if (auto r = history.CommitNative(std::move(tx))) return r;
        if (out) *out = stats;
        return MMS_OK;
    } catch (...) {
        return MMS_E_MEMORY;
    }
}

}  // namespace mikumikustudio::plugins
