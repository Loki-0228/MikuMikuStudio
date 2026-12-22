#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/bone_key_pool.hpp"
#include "mikumikustudio/global_key_layout.hpp"
#include "mikumikustudio/key_pool.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/modern_edit_tools.hpp"
#include "../src/plugins/shared_history.hpp"
#include "../src/plugins/storage_store.hpp"

#include <cmath>
#include <cstring>
#include <iostream>
#include <limits>
#include <memory>
#include <stdexcept>
#include <vector>

using namespace mikumikustudio;
using namespace mikumikustudio::plugins;

namespace {
void Check(bool ok, const char* msg) {
    if (!ok) throw std::runtime_error(msg);
}

bool Near(float a, float b, float eps = 1e-4f) {
    return std::fabs(a - b) <= eps;
}

struct OwnedModel {
    std::vector<unsigned char> storage;
    std::vector<mdl::BoneRecord> bones;
    std::vector<mdl::BoneOrderEntry> order;
    std::vector<std::vector<mdl::BoneReference>> selectors;
    mdl::BoneKey* boneKeys = nullptr;
    mdl::DisplayKey* displayKeys = nullptr;

    OwnedModel(uint32_t boneCount, size_t boneKeyCap, size_t displayKeyCap)
        : storage(sizeof(mdl::ModelRecord), 0), bones(boneCount) {
        auto* m = mdl::Mdl(storage.data());
        m->boneTable = bones.data();
        m->boneCount = boneCount;
        if (boneKeyCap) {
            boneKeys = mdl::BoneKeyPoolCreate(boneKeyCap);
            m->boneKeys = boneKeys;
        }
        if (displayKeyCap) {
            displayKeys = mdl::KeyPoolCreate<mdl::DisplayKey>(displayKeyCap);
            m->displayKeys = displayKeys;
        }
    }

    ~OwnedModel() {
        if (boneKeys) mdl::BoneKeyPoolDestroy(boneKeys);
        if (displayKeys) mdl::KeyPoolDestroy(displayKeys);
    }

    mdl::ModelRecord& Record() { return *mdl::Mdl(storage.data()); }

    void SetOrder(std::vector<mdl::BoneOrderEntry> entries) {
        order = std::move(entries);
        Record().boneOrderTable = order.data();
        Record().boneOrderCount = static_cast<uint32_t>(order.size());
    }
};

void TestSelectedBoneKeyAdjustment() {
    auto app = std::make_unique<MMDApp>();
    StorageStore storage;
    SharedHistory history{storage};
    OwnedModel model(2, 4, 0);
    app->ModelSlot(0) = model.storage.data();

    // Key 0: selected, Key 1: unselected, Key 2: selected
    auto& k0 = model.boneKeys[0];
    k0.frame = 0; k0.allocated = 1;
    k0.position[0] = 1.0f; k0.position[1] = 2.0f; k0.position[2] = 3.0f;
    k0.rotation[3] = 1.0f;

    auto& k1 = model.boneKeys[1];
    k1.frame = 5; k1.allocated = 0;
    k1.position[0] = 10.0f; k1.position[1] = 20.0f; k1.position[2] = 30.0f;
    k1.rotation[3] = 1.0f;

    auto& k2 = model.boneKeys[2];
    k2.frame = 10; k2.allocated = 1;
    k2.position[0] = -1.0f; k2.position[1] = 0.0f; k2.position[2] = 4.0f;
    k2.rotation[3] = 1.0f;

    // 90-degree rotation around Y: (0, sin(pi/4), 0, cos(pi/4))
    const float s = std::sqrt(0.5f);
    BoneKeyAdjustment adj{};
    adj.positionDelta[0] = 2.0f;
    adj.positionDelta[1] = -0.5f;
    adj.positionDelta[2] = 1.5f;
    adj.rotationDeltaQuat[1] = s;
    adj.rotationDeltaQuat[3] = s;

    uint32_t adjusted = 0;
    Check(ApplySelectedBoneKeyAdjustment(*app, history, 0, adj, &adjusted) == MMS_OK && adjusted == 2,
          "adjust exactly 2 selected bone keys");
    Check(Near(k0.position[0], 3.0f) && Near(k0.position[1], 1.5f) && Near(k0.position[2], 4.5f) &&
          Near(k0.rotation[1], s) && Near(k0.rotation[3], s), "key 0 adjusted");
    Check(Near(k1.position[0], 10.0f) && Near(k1.rotation[3], 1.0f), "unselected key 1 untouched");
    Check(Near(k2.position[0], 1.0f) && Near(k2.position[1], -0.5f) && Near(k2.position[2], 5.5f),
          "key 2 adjusted");
    Check(history.LastPublicationRequiresPhysicsReset(), "bone key adjustment requests physics reset");

    // Single undo restores both keys exactly; single redo reapplies both.
    Check(history.History(false) == MMS_OK &&
          Near(k0.position[0], 1.0f) && Near(k0.rotation[1], 0.0f) && Near(k0.rotation[3], 1.0f) &&
          Near(k2.position[0], -1.0f) && Near(k2.position[2], 4.0f),
          "single undo restores selected bone keys");
    Check(history.History(true) == MMS_OK &&
          Near(k0.position[0], 3.0f) && Near(k2.position[0], 1.0f),
          "single redo reapplies selected bone keys");

    // Invalid inputs rejected cleanly.
    BoneKeyAdjustment badNan = adj;
    badNan.positionDelta[0] = std::numeric_limits<float>::quiet_NaN();
    Check(ApplySelectedBoneKeyAdjustment(*app, history, 0, badNan) == MMS_E_ARGUMENT, "reject NaN delta");
    BoneKeyAdjustment badQuat = adj;
    badQuat.rotationDeltaQuat[0] = badQuat.rotationDeltaQuat[1] = badQuat.rotationDeltaQuat[2] = badQuat.rotationDeltaQuat[3] = 0.0f;
    Check(ApplySelectedBoneKeyAdjustment(*app, history, 0, badQuat) == MMS_E_ARGUMENT, "reject zero quaternion");
    Check(ApplySelectedBoneKeyAdjustment(*app, history, 5, adj) == MMS_E_NOT_FOUND, "reject missing model slot");

    history.Reset();
    app->ModelSlot(0) = nullptr;
    std::cout << "PASS selected bone key batch adjustment & single undo/redo\n";
}

void TestSelectedCameraKeyAdjustment() {
    auto app = std::make_unique<MMDApp>();
    StorageStore storage;
    SharedHistory history{storage};
    app->CameraKeys() = mdl::KeyPoolCreate<mdl::CameraKey>(4);
    struct Guard {
        MMDApp* app;
        SharedHistory* history;
        ~Guard() { history->Reset(); mdl::KeyPoolDestroy(app->CameraKeys()); app->CameraKeys() = nullptr; }
    } guard{app.get(), &history};

    auto& c0 = app->CameraKeys()[0];
    c0.frame = 0; c0.selected = 1;
    c0.eye[0] = 1.0f; c0.eye[1] = 2.0f; c0.eye[2] = 3.0f;
    c0.target[0] = 0.0f; c0.target[1] = 10.0f; c0.target[2] = 0.0f;
    c0.distance = -30.0f; c0.fov = 30;

    auto& c1 = app->CameraKeys()[1];
    c1.frame = 10; c1.selected = 0;
    c1.distance = -50.0f; c1.fov = 45;

    CameraKeyAdjustment adj{};
    adj.eyeDelta[0] = 0.5f; adj.targetDelta[1] = -2.0f; adj.distanceDelta = 5.0f; adj.fovDelta = 10;

    uint32_t count = 0;
    Check(ApplySelectedCameraKeyAdjustment(*app, history, adj, &count) == MMS_OK && count == 1,
          "adjust 1 selected camera key");
    Check(!history.LastPublicationRequiresPhysicsReset(), "camera adjustment skips physics reset");
    Check(Near(c0.eye[0], 1.5f) && Near(c0.target[1], 8.0f) && Near(c0.distance, -25.0f) && c0.fov == 40,
          "camera key 0 adjusted");
    Check(Near(c1.distance, -50.0f) && c1.fov == 45, "unselected camera key 1 untouched");

    Check(history.History(false) == MMS_OK && Near(c0.distance, -30.0f) && c0.fov == 30,
          "camera undo");
    Check(history.History(true) == MMS_OK && Near(c0.distance, -25.0f) && c0.fov == 40,
          "camera redo");

    CameraKeyAdjustment badFov = adj;
    badFov.fovDelta = 160;  // 40 + 160 = 200 > 179
    Check(ApplySelectedCameraKeyAdjustment(*app, history, badFov) == MMS_E_ARGUMENT, "reject out-of-range FOV");
    std::cout << "PASS selected camera key batch adjustment & single undo/redo\n";
}

void TestExternalParentTransfer() {
    auto app = std::make_unique<MMDApp>();
    StorageStore storage;
    SharedHistory history{storage};
    OwnedModel child(2, 0, 2);
    OwnedModel oldParent(2, 0, 0);
    OwnedModel newParent(2, 0, 0);

    std::strcpy(oldParent.bones[0].name, "hand");
    std::strcpy(oldParent.bones[1].name, "unmatched");
    std::strcpy(newParent.bones[0].name, "other");
    std::strcpy(newParent.bones[1].name, "hand");  // different index!

    child.SetOrder({
        {0, 0, 0, 1, 0},  // matches oldParent[0]="hand" -> newParent[1]="hand"
        {1, 0, 0, 1, 1},  // unmatched
    });
    child.selectors.resize(1);
    child.selectors[0] = {{1, 0}, {1, 1}};
    child.displayKeys[0].frame = 0;
    child.displayKeys[0].allocated = 1;
    child.displayKeys[0].selectorStates = child.selectors[0].data();

    app->ModelSlot(0) = child.storage.data();
    app->ModelSlot(1) = oldParent.storage.data();
    app->ModelSlot(2) = newParent.storage.data();

    ExternalParentTransferResult res{};
    Check(TransferExternalParent(*app, history, {0, 2, true, true}, &res) == MMS_OK,
          "transfer external parent from slot 1 to slot 2");
    Check(res.currentUpdated == 1 && res.keysUpdated == 1 && res.skippedUnmatched == 2 && res.skippedCycle == 0,
          "transfer counts match");
    Check(child.order[0].linkedModel == 2 && child.order[0].linkedBone == 1 &&
          child.order[1].linkedModel == 1 && child.order[1].linkedBone == 1 &&
          child.selectors[0][0].modelIndex == 2 && child.selectors[0][0].boneIndex == 1 &&
          child.selectors[0][1].modelIndex == 1 && child.selectors[0][1].boneIndex == 1,
          "matched bone remapped by name; unmatched kept");

    // Undo / redo restores both active table and display key selectorStates atomically.
    Check(history.History(false) == MMS_OK &&
          child.order[0].linkedModel == 1 && child.order[0].linkedBone == 0 &&
          child.selectors[0][0].modelIndex == 1 && child.selectors[0][0].boneIndex == 0,
          "external parent undo");
    Check(history.History(true) == MMS_OK &&
          child.order[0].linkedModel == 2 && child.order[0].linkedBone == 1 &&
          child.selectors[0][0].modelIndex == 2 && child.selectors[0][0].boneIndex == 1,
          "external parent redo");

    // Reject self-parent and cycle (newParent -> child).
    Check(TransferExternalParent(*app, history, {0, 0, true, true}) == MMS_E_ARGUMENT, "reject self parent");
    newParent.SetOrder({{0, 0, 0, 0, 0}});
    Check(TransferExternalParent(*app, history, {0, 2, true, true}, &res) == MMS_E_ARGUMENT && res.skippedCycle == 1,
          "reject circular parent chain");

    history.Reset();
    app->ModelSlot(0) = app->ModelSlot(1) = app->ModelSlot(2) = nullptr;
    std::cout << "PASS external parent transfer, name matching, cycle rejection & single undo/redo\n";
}

void TestBoneExternalParentKeys() {
    auto app = std::make_unique<MMDApp>();
    StorageStore storage;
    SharedHistory history{storage};
    OwnedModel child(2, 0, 2);
    OwnedModel target(2, 0, 0);

    child.SetOrder({
        {0, 0, 0, -1, 0},
        {1, 0, 0, -1, 0},
    });
    child.selectors.resize(1);
    child.selectors[0] = {{-1, 0}, {-1, 0}};
    child.displayKeys[0].frame = 0;
    child.displayKeys[0].allocated = 1;
    child.displayKeys[0].selectorStates = child.selectors[0].data();

    app->ModelSlot(0) = child.storage.data();
    app->ModelSlot(1) = target.storage.data();

    // Transfer only orderIndex 1 to (model=1, bone=1); orderIndex 0 must stay untouched.
    ExternalParentTransferResult res{};
    Check(TransferBoneExternalParentKeys(*app, history, 0, 1, 1, 1, &res) == MMS_OK &&
          res.currentUpdated == 1 && res.keysUpdated == 1 &&
          child.order[0].linkedModel == -1 && child.order[1].linkedModel == 1 && child.order[1].linkedBone == 1 &&
          child.selectors[0][0].modelIndex == -1 && child.selectors[0][1].modelIndex == 1 && child.selectors[0][1].boneIndex == 1,
          "bone-scoped external parent transfer");
    Check(history.History(false) == MMS_OK &&
          child.order[1].linkedModel == -1 && child.selectors[0][1].modelIndex == -1,
          "bone-scoped undo");
    Check(history.History(true) == MMS_OK &&
          child.order[1].linkedModel == 1 && child.selectors[0][1].modelIndex == 1,
          "bone-scoped redo");

    // Allow ground (-2) and none (-1) sentinels; boneIndex normalized to 0.
    Check(TransferBoneExternalParentKeys(*app, history, 0, 1, -2, 7, &res) == MMS_OK &&
          child.order[1].linkedModel == -2 && child.order[1].linkedBone == 0 &&
          child.selectors[0][1].modelIndex == -2 && child.selectors[0][1].boneIndex == 0,
          "bone-scoped ground sentinel");

    // Reject self-parent & out-of-range orderIndex.
    Check(TransferBoneExternalParentKeys(*app, history, 0, 1, 0, 0) == MMS_E_ARGUMENT, "reject self-parent");
    Check(TransferBoneExternalParentKeys(*app, history, 0, 5, 1, 0) == MMS_E_ARGUMENT, "reject bad orderIndex");

    history.Reset();
    app->ModelSlot(0) = app->ModelSlot(1) = nullptr;
    std::cout << "PASS bone-scoped external parent key transfer & undo/redo\n";
}
}  // namespace

int main() {
    try {
        TestSelectedBoneKeyAdjustment();
        TestSelectedCameraKeyAdjustment();
        TestExternalParentTransfer();
        TestBoneExternalParentKeys();
        std::cout << "PASS modern_edit_tools_tests\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAIL: " << e.what() << '\n';
        return 1;
    }
}
