// Compile the actual reference getter independently from the host adapter.
#include <Windows.h>
#include <mmsystem.h>
#include MMS_MMD_REFERENCE_HEADER

extern "C" __declspec(dllexport) __declspec(noinline) void* ReferenceRoot() {
    return mmp::getMMDMainData();
}
extern "C" __declspec(dllexport) __declspec(noinline) void* ReferenceAccessoryMesh(unsigned slot) {
    const auto* root = mmp::getMMDMainData();
    if (!root || slot >= 255 || !root->object_list[slot]) return nullptr;
    return static_cast<const mmp::MMDAccessoryData*>(root->object_list[slot])->mesh;
}
extern "C" __declspec(dllexport) __declspec(noinline) int ReferenceFrame() {
    const auto* root = mmp::getMMDMainData();
    return root ? root->now_frame : -1;
}
extern "C" __declspec(dllexport) __declspec(noinline) bool ReferenceWriteFrame(int frame) {
    auto* root = mmp::getMMDMainData();
    if (!root) return false;
    root->now_frame = frame;
    return true;
}
extern "C" __declspec(dllexport) __declspec(noinline) bool ReferenceWriteCamera(const float* values) {
    auto* root = mmp::getMMDMainData();
    if (!root || !values) return false;
    root->camera_pos.x = values[0]; root->camera_pos.y = values[1]; root->camera_pos.z = values[2];
    root->camera_rot_x = values[3]; root->camera_rot_y = values[4]; root->camera_rot_z = values[5];
    root->camera_distance = values[6];
    return true;
}
extern "C" __declspec(dllexport) __declspec(noinline) bool ReferenceReadCamera(float* values) {
    const auto* root = mmp::getMMDMainData();
    if (!root || !values) return false;
    values[0] = root->camera_pos.x; values[1] = root->camera_pos.y; values[2] = root->camera_pos.z;
    values[3] = root->camera_rot_x; values[4] = root->camera_rot_y; values[5] = root->camera_rot_z;
    values[6] = root->camera_distance;
    return true;
}
extern "C" __declspec(dllexport) __declspec(noinline) HMODULE RealHostModule() {
    return GetModuleHandleW(nullptr);
}
extern "C" __declspec(dllexport) __declspec(noinline) HMODULE NamedModule() {
    return GetModuleHandleW(L"kernel32.dll");
}
extern "C" __declspec(dllexport) __declspec(noinline) decltype(&GetModuleHandleW) CachedModuleQuery() {
    return &GetModuleHandleW;
}
extern "C" __declspec(dllexport) __declspec(noinline) UINT_PTR UnrelatedOffset() {
    return reinterpret_cast<UINT_PTR>(GetModuleHandleW(nullptr)) + 0x123456;
}

extern "C" __declspec(dllexport) __declspec(noinline) bool ReferenceWriteBone(unsigned slot, unsigned index, const float* values, int dirty) {
    auto* root = mmp::getMMDMainData();
    if (!root || slot >= 255 || !values || !root->model_data[slot]) return false;
    auto& model = *root->model_data[slot];
    if (index >= unsigned(model.bone_count) || !model.bone_current_data || (dirty >= 0 && !model.bone_edited)) return false;
    auto& bone = model.bone_current_data[index];
    bone.keyframe_position = D3DXVECTOR3(values[0], values[1], values[2]);
    bone.keyframe_rotation = D3DXQUATERNION(values[3], values[4], values[5], values[6]);
    if (dirty >= 0) model.bone_edited[index] = char(dirty);
    return true;
}
extern "C" __declspec(dllexport) __declspec(noinline) bool ReferenceReadBone(unsigned slot, unsigned index, float* values, int* dirty) {
    auto* root = mmp::getMMDMainData();
    if (!root || slot >= 255 || !values || !dirty || !root->model_data[slot]) return false;
    const auto& model = *root->model_data[slot];
    if (index >= unsigned(model.bone_count) || !model.bone_current_data || !model.bone_edited) return false;
    const auto& bone = model.bone_current_data[index];
    values[0] = bone.keyframe_position.x; values[1] = bone.keyframe_position.y; values[2] = bone.keyframe_position.z;
    values[3] = bone.keyframe_rotation.x; values[4] = bone.keyframe_rotation.y;
    values[5] = bone.keyframe_rotation.z; values[6] = bone.keyframe_rotation.w;
    *dirty = model.bone_edited[index];
    return true;
}
