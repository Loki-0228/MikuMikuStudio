#include <windows.h>
#include <mmsystem.h>
#define MMDPLUGIN_D3DX9_HOOK
#include "../../../refs/mmd_plugin.h"
#include "legacy_callback_worker_scene.hpp"

namespace {
__declspec(noinline) mmp::MMDMainData* ReferenceRoot() { return mmp::getMMDMainData(); }
}

extern "C" __declspec(dllexport) bool __cdecl MMSFixtureSetSceneCamera(float value) {
    auto* root = ReferenceRoot();
    if (!root) return false;
    root->camera_pos.x = value;
    return true;
}

extern "C" __declspec(dllexport) void __cdecl MMSFixtureReadWorkerScene(WorkerSceneSample* sample, bool write) {
    *sample = {};
    auto* root = ReferenceRoot();
    sample->root = root;
    if (!root) return;
    sample->frame = root->now_frame;
    sample->globalRows = unsigned(root->camera_row_enabled) | (unsigned(root->light_row_enabled) << 1) |
        (unsigned(root->selfshadow_row_enabled) << 2) | (unsigned(root->gravity_row_enabled) << 3);
    sample->camera = root->camera_pos.x;
    auto* accessory = static_cast<mmp::MMDAccessoryData*>(root->object_list[1]);
    sample->accessory = accessory;
    if (accessory) sample->mesh = accessory->mesh;
    auto* model = root->model_data[1];
    sample->model = model;
    if (!model || model->bone_count != 1 || !model->bone_current_data || !model->bone_keyframe_pool) return;
    sample->bones = model->bone_current_data;
    sample->keys = model->bone_keyframe_pool;
    sample->bone = model->bone_current_data[0].keyframe_position.x;
    sample->key = model->bone_keyframe_pool[1].position[0];
    sample->keyFrame = model->bone_keyframe_pool[1].frame_no;
    // The native pool has four registered slots, with only 0 and 1 in use.
    sample->spareKeyFrame = model->bone_keyframe_pool[3].frame_no;
    if (write) {
        root->camera_pos.x = 420;
        model->bone_current_data[0].keyframe_position.x = 421;
        model->bone_keyframe_pool[1].position[0] = 422;
        model->bone_keyframe_pool[3].frame_no = 423;
    }
}
