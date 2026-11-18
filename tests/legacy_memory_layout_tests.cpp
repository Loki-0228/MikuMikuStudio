// Compile with MMS_MMD_REFERENCE_HEADER pointing to the audited mmd_plugin.h.
// Keep the reference external: it is evidence, not a host implementation header.
#include <Windows.h>
#include <mmsystem.h>
#include MMS_MMD_REFERENCE_HEADER
#include "mikumikustudio/app_layout.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/global_key_layout.hpp"
#include "mikumikustudio/accessory_layout.hpp"
#include <iostream>

using App = mikumikustudio::MMDAppState;
using Model = mikumikustudio::mdl::ModelRecord;
using Bone = mikumikustudio::mdl::BoneRecord;
using BoneKey = mikumikustudio::mdl::BoneKey;
using MorphKey = mikumikustudio::mdl::MorphKey;
using DisplayKey = mikumikustudio::mdl::DisplayKey;
#define FIELD(Reference, reference, Native, native) \
    static_assert(offsetof(Reference, reference) == offsetof(Native, native), #Reference "." #reference)
#define SIZE(Reference, Native) static_assert(sizeof(Reference) == sizeof(Native), #Reference " size")
SIZE(mmp::MMDMainData, App);
SIZE(mmp::MMDModelData, Model);
SIZE(mmp::BoneCurrentData, Bone);
SIZE(mmp::BoneKeyFrameData, BoneKey);
SIZE(mmp::MMDModelData::MorphKeyFrame, MorphKey);
SIZE(mmp::MMDModelData::ConfigurationKeyFrame, DisplayKey);
FIELD(mmp::MMDMainData, model_data, App, modelSlots);
FIELD(mmp::MMDMainData, select_model, App, slotIdx);
FIELD(mmp::MMDMainData, select_bone_type, App, editMode);
FIELD(mmp::MMDMainData, now_frame, App, currentFrame);
FIELD(mmp::MMDMainData, view_left_frame, App, timelineStartFrame);
FIELD(mmp::MMDMainData, camera_key_frame, App, cameraKeyTrack);
FIELD(mmp::MMDMainData, light_keyframe_list, App, lightKeyTrack);
FIELD(mmp::MMDMainData, shadow_keyframe_list, App, selfShadowKeyTrack);
FIELD(mmp::MMDMainData, gravity_keyframe_list, App, gravityKeyTrack);
FIELD(mmp::MMDMainData, accessory_keyframe_lists, App, accKeyTracks);
FIELD(mmp::MMDModelData, name_jp, Model, name);
FIELD(mmp::MMDModelData, name_en, Model, nameEn);
FIELD(mmp::MMDModelData, file_path, Model, path);
FIELD(mmp::MMDModelData, bone_current_data, Model, boneTable);
FIELD(mmp::MMDModelData, bone_keyframe_pool, Model, boneKeys);
FIELD(mmp::MMDModelData, morph_keyframe, Model, morphKeys);
FIELD(mmp::MMDModelData, configuration_keyframe, Model, displayKeys);
FIELD(mmp::MMDModelData, bone_count, Model, boneCount);
FIELD(mmp::MMDModelData, morph_count, Model, morphCount);
FIELD(mmp::MMDModelData, ik_count, Model, ikChainCount);
FIELD(mmp::MMDModelData, selected_bone, Model, selectedBone);
FIELD(mmp::MMDModelData, bone_selected, Model, boneSelection);
FIELD(mmp::MMDModelData, bone_edited, Model, bonePhysicsState);
FIELD(mmp::MMDModelData, morph_panel_index, Model, selectedMorphs);
FIELD(mmp::MMDModelData, max_keyframe_frame, Model, maxFrame);
FIELD(mmp::MMDModelData, external_parent_bones, Model, boneOrderTable);
FIELD(mmp::MMDModelData, external_parent_bone_count, Model, boneOrderCount);
FIELD(mmp::MMDModelData, center_bone_index, Model, centerBone);
FIELD(mmp::BoneCurrentData, name, Bone, name);
FIELD(mmp::BoneCurrentData, name_en, Bone, nameEn);
FIELD(mmp::BoneCurrentData, name_utf16, Bone, jpText);
FIELD(mmp::BoneCurrentData, name_en_utf16, Bone, enText);
FIELD(mmp::BoneCurrentData, parent_index, Bone, parent);
FIELD(mmp::BoneCurrentData, matrix_world, Bone, matInit);
FIELD(mmp::BoneCurrentData, matrix_local, Bone, matLocal);
FIELD(mmp::BoneCurrentData, matrix_parent, Bone, matWorld);
FIELD(mmp::BoneCurrentData, matrix_publish, Bone, matExtra);
FIELD(mmp::BoneCurrentData, position, Bone, position);
FIELD(mmp::BoneCurrentData, keyframe_position, Bone, trans);
FIELD(mmp::BoneCurrentData, keyframe_rotation, Bone, rotQuat);
FIELD(mmp::BoneCurrentData, ik_rotation_accum, Bone, rotQuat2);
FIELD(mmp::BoneCurrentData, translate, Bone, physicsOffset);
FIELD(mmp::BoneCurrentData, rotation, Bone, physicsQuat);
FIELD(mmp::BoneCurrentData, screen_x, Bone, selState);
FIELD(mmp::BoneCurrentData, screen_y, Bone, selState2);
FIELD(mmp::BoneCurrentData, tail_bone_index, Bone, tailBone);
FIELD(mmp::BoneCurrentData, bone_type, Bone, type);
FIELD(mmp::BoneCurrentData, kf_flag, Bone, physicsDisabled);
FIELD(mmp::BoneCurrentData, pmx_flags, Bone, flags);
FIELD(mmp::BoneCurrentData, ik_link_array, Bone, ikLinks);
FIELD(mmp::BoneCurrentData, extern_parent, Bone, slotIndex);
FIELD(mmp::BoneKeyFrameData, frame_no, BoneKey, frame);
FIELD(mmp::BoneKeyFrameData, prev, BoneKey, previous);
FIELD(mmp::BoneKeyFrameData, next, BoneKey, next);
FIELD(mmp::BoneKeyFrameData, interpolation, BoneKey, interpolation);
FIELD(mmp::BoneKeyFrameData, position, BoneKey, position);
FIELD(mmp::BoneKeyFrameData, rotation, BoneKey, rotation);
FIELD(mmp::BoneKeyFrameData, selected, BoneKey, allocated);
FIELD(mmp::BoneKeyFrameData, physics_disabled, BoneKey, physicsDisabled);
FIELD(mmp::MMDModelData::MorphKeyFrame, frame_number, MorphKey, frame);
FIELD(mmp::MMDModelData::MorphKeyFrame, pre_index, MorphKey, previous);
FIELD(mmp::MMDModelData::MorphKeyFrame, next_index, MorphKey, next);
FIELD(mmp::MMDModelData::MorphKeyFrame, value, MorphKey, value);
FIELD(mmp::MMDModelData::MorphKeyFrame, is_selected, MorphKey, allocated);
FIELD(mmp::MMDModelData::ConfigurationKeyFrame, is_visible, DisplayKey, visible);
FIELD(mmp::MMDModelData::ConfigurationKeyFrame, ik_enabled_flags, DisplayKey, ikStates);
FIELD(mmp::MMDModelData::ConfigurationKeyFrame, is_selected, DisplayKey, allocated);
FIELD(mmp::MMDModelData::ConfigurationKeyFrame, relation_setting, DisplayKey, selectorStates);
FIELD(mmp::MMDModelData, vertex_count, Model, vertexCount);
FIELD(mmp::MMDModelData, index_count, Model, indexCount);
FIELD(mmp::MMDModelData, index_array, Model, indices);
FIELD(mmp::MMDModelData, material_count, Model, materialCount);
FIELD(mmp::MMDModelData, materials, Model, materials);
FIELD(mmp::MMDModelData, pmd_vertex_source, Model, rawVertices);
FIELD(mmp::MMDModelData, pmx_vertex_records, Model, pmxVertices);
FIELD(mmp::MMDModelData, text_encoding, Model, pmxTextEncoding);
FIELD(mmp::MMDModelData, extra_uv_count, Model, pmxAdditionalUvCount);
FIELD(mmp::MMDModelData, vertex_index_size, Model, pmxVertexIndexSize);
FIELD(mmp::MMDModelData, texture_index_size, Model, pmxTextureIndexSize);
FIELD(mmp::MMDModelData, bone_index_size, Model, pmxBoneIndexSize);
// Destination storage positions: material and morph meanings must be swapped
// by the serializer, as independently checked by legacy_scene_geometry.
FIELD(mmp::MMDModelData, material_index_size, Model, pmxMorphIndexSize);
FIELD(mmp::MMDModelData, morph_index_size, Model, pmxMaterialIndexSize);
FIELD(mmp::MMDModelData, rigid_body_index_size, Model, pmxRigidIndexSize);
FIELD(mmp::MMDModelData, pmx_name_jp_utf16, Model, pmxTextBuffers[0]);
FIELD(mmp::MMDModelData, pmx_name_en_utf16, Model, pmxTextBuffers[1]);
FIELD(mmp::MMDModelData, pmx_comment_jp_utf16, Model, pmxTextBuffers[2]);
FIELD(mmp::MMDModelData, pmx_comment_en_utf16, Model, pmxTextBuffers[3]);
FIELD(mmp::MMDModelData, bone_default_pose, Model, localTransforms);
FIELD(mmp::MMDModelData, foot_ik_history, Model, poseHistory);
FIELD(mmp::MMDModelData, bone_layer_max, Model, maxBoneLayer);
FIELD(mmp::MMDModelData, keyframe_slot_cursor, Model, searchCursor);
FIELD(mmp::MMDModelData, bone_kf_node_indices, Model, boneKeyCursors);
FIELD(mmp::MMDModelData, bone_kf_valid, Model, boneTrackActive);
FIELD(mmp::MMDModelData, morph_keyframe_cursor, Model, morphKeyCursors);
FIELD(mmp::MMDModelData, morph_chain_active_flags, Model, morphTrackActive);
FIELD(mmp::MMDModelData, display_keyframe_cursor, Model, displayKeyCursor);
FIELD(mmp::MMDModelData, config_kf_scan_pending, Model, displayTrackActive);
FIELD(mmp::MMDModelData, ik_chains, Model, ikChains);
FIELD(mmp::MMDModelData, morph_data, Model, morphs);
FIELD(mmp::MMDModelData, morph_vertex_count, Model, morph0Count);
FIELD(mmp::MMDModelData, morph_bone_count, Model, boneMorphCount);
FIELD(mmp::MMDModelData, morph_uv_count, Model, uvMorphCounts.byFamily[0]);
FIELD(mmp::MMDModelData, morph_uv_add_count, Model, uvMorphCounts.byFamily[1]);
FIELD(mmp::MMDModelData, morph_vertex_backup, Model, morph0Table);
FIELD(mmp::MMDModelData, morph_bone_accum, Model, boneMorphTable);
FIELD(mmp::MMDModelData, morph_uv_backup, Model, uvMorphTables.byFamily[0]);
FIELD(mmp::MMDModelData, morph_uv_add_backup, Model, uvMorphTables.byFamily[1]);
FIELD(mmp::MMDModelData, material_morph_orig, Model, materialMorphPools.base);
FIELD(mmp::MMDModelData, material_morph_delta, Model, materialMorphPools.additive);
FIELD(mmp::MMDModelData, material_morph_value, Model, materialMorphPools.multiplicative);
static_assert(offsetof(mmp::MMDModelData, morph_material_count) == offsetof(Model, gap6) + 4);
using Material = mikumikustudio::mdl::ModelMaterialRecord;
SIZE(mmp::MMDMaterialData, Material);
FIELD(mmp::MMDMaterialData, material, Material, diffuse);
FIELD(mmp::MMDMaterialData, texture_path, Material, texturePath);
FIELD(mmp::MMDMaterialData, sphere_path, Material, spherePath);
FIELD(mmp::MMDMaterialData, face_index_count, Material, faceVertexCount);
FIELD(mmp::MMDMaterialData, toon_index, Material, toonReference);
FIELD(mmp::MMDMaterialData, edge_enabled, Material, doubleSided);
FIELD(mmp::MMDMaterialData, edge_color, Material, edgeColor);
FIELD(mmp::MMDMaterialData, edge_size, Material, edgeSize);
FIELD(mmp::MMDMaterialData, toon_path, Material, toonPath);
FIELD(mmp::MMDMaterialData, material_flag, Material, flags);
FIELD(mmp::MMDMaterialData, sphere_mode, Material, sphereMode);

// All global timeline records are also exposed by the memory snapshot. Check
// their reference offsets independently of the host's own layout assertions.
using CameraKey = mikumikustudio::mdl::CameraKey;
using LightKey = mikumikustudio::mdl::LightKey;
using ShadowKey = mikumikustudio::mdl::SelfShadowKey;
using GravityKey = mikumikustudio::mdl::GravityKey;
using AccessoryKey = mikumikustudio::mdl::AccessoryKey;
SIZE(mmp::CameraKeyFrameData, CameraKey);
SIZE(mmp::LightKeyFrameData, LightKey);
SIZE(mmp::ShadowKeyFrameData, ShadowKey);
SIZE(mmp::GravityKeyFrameData, GravityKey);
SIZE(mmp::AccessoryKeyFrameData, AccessoryKey);
FIELD(mmp::CameraKeyFrameData, frame_no, CameraKey, frame);
FIELD(mmp::CameraKeyFrameData, prev, CameraKey, previous);
FIELD(mmp::CameraKeyFrameData, next, CameraKey, next);
FIELD(mmp::CameraKeyFrameData, distance, CameraKey, distance);
FIELD(mmp::CameraKeyFrameData, pos, CameraKey, eye);
FIELD(mmp::CameraKeyFrameData, rot, CameraKey, target);
FIELD(mmp::CameraKeyFrameData, interpolation, CameraKey, interpolation);
FIELD(mmp::CameraKeyFrameData, orthographic, CameraKey, perspective);
FIELD(mmp::CameraKeyFrameData, fov, CameraKey, fov);
FIELD(mmp::CameraKeyFrameData, selected, CameraKey, selected);
FIELD(mmp::CameraKeyFrameData, watch_model, CameraKey, parentModel);
FIELD(mmp::CameraKeyFrameData, watch_bone, CameraKey, parentBone);
FIELD(mmp::LightKeyFrameData, frame, LightKey, frame);
FIELD(mmp::LightKeyFrameData, prev_id, LightKey, previous);
FIELD(mmp::LightKeyFrameData, next_id, LightKey, next);
FIELD(mmp::LightKeyFrameData, dir_x, LightKey, direction[0]);
FIELD(mmp::LightKeyFrameData, dir_y, LightKey, direction[1]);
FIELD(mmp::LightKeyFrameData, dir_z, LightKey, direction[2]);
FIELD(mmp::LightKeyFrameData, color_r, LightKey, color[0]);
FIELD(mmp::LightKeyFrameData, color_g, LightKey, color[1]);
FIELD(mmp::LightKeyFrameData, color_b, LightKey, color[2]);
FIELD(mmp::LightKeyFrameData, selected, LightKey, selected);
FIELD(mmp::ShadowKeyFrameData, frame, ShadowKey, frame);
FIELD(mmp::ShadowKeyFrameData, prev_id, ShadowKey, previous);
FIELD(mmp::ShadowKeyFrameData, next_id, ShadowKey, next);
FIELD(mmp::ShadowKeyFrameData, shadow_mode, ShadowKey, mode);
// The host stores one byte, but old plugins read a 32-bit integer. The
// snapshot must zero the following three bytes; an equal offset is not enough.
static_assert(sizeof(mmp::ShadowKeyFrameData::shadow_mode) == sizeof(ShadowKey::mode) + sizeof(ShadowKey::reserved0));
FIELD(mmp::ShadowKeyFrameData, shadow_param, ShadowKey, distance);
FIELD(mmp::ShadowKeyFrameData, selected, ShadowKey, selected);
FIELD(mmp::GravityKeyFrameData, frame, GravityKey, frame);
FIELD(mmp::GravityKeyFrameData, prev_id, GravityKey, previous);
FIELD(mmp::GravityKeyFrameData, next_id, GravityKey, next);
FIELD(mmp::GravityKeyFrameData, gravity, GravityKey, acceleration);
FIELD(mmp::GravityKeyFrameData, dir_x, GravityKey, direction[0]);
FIELD(mmp::GravityKeyFrameData, dir_y, GravityKey, direction[1]);
FIELD(mmp::GravityKeyFrameData, dir_z, GravityKey, direction[2]);
FIELD(mmp::GravityKeyFrameData, noise_value, GravityKey, noise);
FIELD(mmp::GravityKeyFrameData, noise_enable, GravityKey, noiseEnabled);
FIELD(mmp::GravityKeyFrameData, selected, GravityKey, selected);
FIELD(mmp::AccessoryKeyFrameData, frame, AccessoryKey, frame);
FIELD(mmp::AccessoryKeyFrameData, prev_id, AccessoryKey, previous);
FIELD(mmp::AccessoryKeyFrameData, next_id, AccessoryKey, next);
FIELD(mmp::AccessoryKeyFrameData, display, AccessoryKey, visible);
FIELD(mmp::AccessoryKeyFrameData, shadow, AccessoryKey, shadowEnabled);
FIELD(mmp::AccessoryKeyFrameData, model_index, AccessoryKey, parentModel);
FIELD(mmp::AccessoryKeyFrameData, bone_index, AccessoryKey, parentBone);
FIELD(mmp::AccessoryKeyFrameData, selected, AccessoryKey, selected);
FIELD(mmp::AccessoryKeyFrameData, pos_x, AccessoryKey, position[0]);
FIELD(mmp::AccessoryKeyFrameData, pos_y, AccessoryKey, position[1]);
FIELD(mmp::AccessoryKeyFrameData, pos_z, AccessoryKey, position[2]);
FIELD(mmp::AccessoryKeyFrameData, rot_x, AccessoryKey, rotation[0]);
FIELD(mmp::AccessoryKeyFrameData, rot_y, AccessoryKey, rotation[1]);
FIELD(mmp::AccessoryKeyFrameData, rot_z, AccessoryKey, rotation[2]);
FIELD(mmp::AccessoryKeyFrameData, scale, AccessoryKey, scale);
FIELD(mmp::AccessoryKeyFrameData, transparency, AccessoryKey, opacity);

int main() { std::cout << "MMD reference layouts match the native x64 scene records\n"; }
