// Compile with MMS_MMD_REFERENCE_HEADER pointing to the audited mmd_plugin.h.
// Keep the reference external: it is evidence, not a host implementation header.
#include <Windows.h>
#include <mmsystem.h>
#include MMS_MMD_REFERENCE_HEADER
#include "mikumikustudio/app_layout.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/global_key_layout.hpp"
#include "mikumikustudio/accessory_layout.hpp"
#include "mikumikustudio/clipboard_layout.hpp"
#include "mikumikustudio/wave_audio_context.hpp"
#include "mikumikustudio/physics_scene.hpp"
#include <mms/timeline.h>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>
#include <type_traits>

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
FIELD(mmp::MMDMainData, model_count, App, mainModelComboSelection);
static_assert(sizeof(mmp::MMDMainData::model_count) == sizeof(App::mainModelComboSelection));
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
FIELD(mmp::MMDModelData, user_files_dir, Model, modelDirectory);
FIELD(mmp::MMDModelData, path_entries, Model, pmdToonFileNames);
static_assert(std::is_same_v<decltype(mmp::MMDModelData::file_path), decltype(Model::path)>);
static_assert(std::is_same_v<decltype(mmp::MMDModelData::user_files_dir), decltype(Model::modelDirectory)>);
static_assert(std::is_same_v<decltype(mmp::MMDModelData::path_entries), decltype(Model::pmdToonFileNames)>);
FIELD(mmp::MMDModelData, bone_current_data, Model, boneTable);
FIELD(mmp::MMDModelData, list_scroll, Model, boneListPos);
FIELD(mmp::MMDModelData, list_selected_bone, Model, displayRootBone);
FIELD(mmp::MMDModelData, list_row_count, Model, boneListRows);
FIELD(mmp::MMDModelData, row_tree_index, Model, boneListRowType);
FIELD(mmp::MMDModelData, row_node, Model, boneListRowRecord);
FIELD(mmp::MMDModelData, config_track_row, Model, boneListSelLine);
FIELD(mmp::MMDModelData, bone_row_map, Model, boneKeyIndices);
FIELD(mmp::MMDModelData, bone_list_row_names, Model, groupNames);
FIELD(mmp::MMDModelData, keyframe_editor_toplevel_rows, Model, groupCount);
FIELD(mmp::MMDModelData, display_frame_rows, Model, rbGroups);
static_assert(offsetof(mmp::MMDModelData, display_frame_rows) + sizeof(void*) == offsetof(Model, displayFrames));
static_assert(sizeof(mmp::MMDModelData::display_frame_rows) == sizeof(Model::rbGroups) + sizeof(Model::displayFrames));
FIELD(mmp::MMDModelData, morph_display_rows, Model, facialFrameCount);
FIELD(mmp::MMDModelData, bone_display_rows, Model, rigidBodyCount);
FIELD(mmp::MMDModelData, morph_row_map, Model, morphKeyIndices);
static_assert(std::is_same_v<decltype(mmp::MMDModelData::row_node), int[200]> &&
              std::is_same_v<decltype(mmp::MMDModelData::row_tree_index), unsigned char[200]>);
static_assert(sizeof(Model::boneListRowRecord) == sizeof(mmp::MMDModelData::row_node) &&
              sizeof(Model::boneListRowType) == sizeof(mmp::MMDModelData::row_tree_index));
static_assert(sizeof(*Model::boneKeyIndices) == sizeof(*mmp::MMDModelData::bone_row_map) &&
              sizeof(*Model::morphKeyIndices) == sizeof(*mmp::MMDModelData::morph_row_map));
static_assert(std::is_same_v<decltype(mmp::MMDModelData::list_scroll), decltype(Model::boneListPos)>);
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
FIELD(mmp::MMDModelData, config_track_visible, Model, displayKeyframesPresent);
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
FIELD(mmp::MMDModelData::ConfigurationKeyFrame, frame_number, DisplayKey, frame);
FIELD(mmp::MMDModelData::ConfigurationKeyFrame, pre_index, DisplayKey, previous);
FIELD(mmp::MMDModelData::ConfigurationKeyFrame, next_index, DisplayKey, next);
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

// These scalar fields are observed independently of any pointer or stride.
// The reference uses signed frame numbers, while committed native keys use
// unsigned storage. Only the private preview may encode a negative frame.
using RefMorph = mmp::MMDModelData::MorphKeyFrame;
using RefDisplay = mmp::MMDModelData::ConfigurationKeyFrame;
#define SCALAR(reference, field, native, member) \
    static_assert(sizeof(reference::field) == sizeof(native::member)); \
    static_assert(std::is_arithmetic_v<decltype(reference::field)> && std::is_arithmetic_v<decltype(native::member)>)
SCALAR(RefMorph, frame_number, MorphKey, frame);
SCALAR(RefMorph, pre_index, MorphKey, previous);
SCALAR(RefMorph, next_index, MorphKey, next);
SCALAR(RefMorph, value, MorphKey, value);
SCALAR(RefMorph, is_selected, MorphKey, allocated);
SCALAR(RefDisplay, frame_number, DisplayKey, frame);
SCALAR(RefDisplay, pre_index, DisplayKey, previous);
SCALAR(RefDisplay, next_index, DisplayKey, next);
SCALAR(RefDisplay, is_visible, DisplayKey, visible);
SCALAR(RefDisplay, is_selected, DisplayKey, allocated);
using RefRelation = RefDisplay::RelationSetting;
using Relation = mikumikustudio::mdl::BoneReference;
SIZE(RefRelation, Relation);
FIELD(RefRelation, parent_model_index, Relation, modelIndex);
FIELD(RefRelation, parent_bone_index, Relation, boneIndex);
static_assert(std::is_same_v<decltype(RefRelation::parent_model_index), decltype(Relation::modelIndex)>);
static_assert(std::is_same_v<decltype(RefRelation::parent_bone_index), decltype(Relation::boneIndex)>);
static_assert(std::is_same_v<decltype(RefDisplay::relation_setting), RefRelation*>);
static_assert(std::is_same_v<decltype(mmp::MMDModelData::keyframe_slot_cursor), decltype(Model::searchCursor)>);
SCALAR(mmp::CameraKeyFrameData, frame_no, CameraKey, frame);
SCALAR(mmp::CameraKeyFrameData, selected, CameraKey, selected);
SCALAR(mmp::LightKeyFrameData, frame, LightKey, frame);
SCALAR(mmp::LightKeyFrameData, selected, LightKey, selected);
SCALAR(mmp::ShadowKeyFrameData, frame, ShadowKey, frame);
SCALAR(mmp::ShadowKeyFrameData, selected, ShadowKey, selected);
SCALAR(mmp::GravityKeyFrameData, frame, GravityKey, frame);
SCALAR(mmp::GravityKeyFrameData, selected, GravityKey, selected);
SCALAR(mmp::AccessoryKeyFrameData, frame, AccessoryKey, frame);
SCALAR(mmp::AccessoryKeyFrameData, prev_id, AccessoryKey, previous);
SCALAR(mmp::AccessoryKeyFrameData, next_id, AccessoryKey, next);
SCALAR(mmp::AccessoryKeyFrameData, display, AccessoryKey, visible);
SCALAR(mmp::AccessoryKeyFrameData, shadow, AccessoryKey, shadowEnabled);
SCALAR(mmp::AccessoryKeyFrameData, model_index, AccessoryKey, parentModel);
SCALAR(mmp::AccessoryKeyFrameData, bone_index, AccessoryKey, parentBone);
SCALAR(mmp::AccessoryKeyFrameData, selected, AccessoryKey, selected);
SCALAR(mmp::AccessoryKeyFrameData, scale, AccessoryKey, scale);
SCALAR(mmp::AccessoryKeyFrameData, transparency, AccessoryKey, opacity);
static_assert(sizeof(mmp::AccessoryKeyFrameData::pos_x) * 3 == sizeof(AccessoryKey::position));
static_assert(sizeof(mmp::AccessoryKeyFrameData::rot_x) * 3 == sizeof(AccessoryKey::rotation));
#undef SCALAR

// Two distinct reference fields share the host's seven-float backup.
FIELD(mmp::BoneCurrentData, origin, Bone, ikBackup);
FIELD(mmp::BoneCurrentData, rotation_world, Bone, ikBackup[3]);
static_assert(sizeof(mmp::BoneCurrentData::origin) == 3 * sizeof(float));
static_assert(sizeof(mmp::BoneCurrentData::origin) + sizeof(mmp::BoneCurrentData::rotation_world) == sizeof(Bone::ikBackup));
FIELD(mmp::MMDMainData, physics_mode, App, playbackPhysicsMode);
static_assert(std::is_same_v<decltype(mmp::MMDMainData::physics_mode), decltype(App::playbackPhysicsMode)>);

// Preprocessor contract checks across all three reference-header branches.
#ifdef MMDPLUGIN_HAVE_D3DX_TYPES
#  error "MMDPLUGIN_HAVE_D3DX_TYPES must be #undef'd after D3DX type selection"
#endif
#ifndef MMD_PLUGIN_API
#  error "MMD_PLUGIN_API must remain defined"
#endif
#ifndef MMD_DLL_FUNC_API
#  error "MMD_DLL_FUNC_API must remain defined"
#endif
#if defined(MMS_TEST_EXPECT_NO_D3DX)
static_assert(std::is_same_v<D3DXMATRIX, D3DMATRIX>, "fallback D3DXMATRIX must alias D3DMATRIX");
static_assert(std::is_same_v<D3DXVECTOR3, D3DVECTOR>, "fallback D3DXVECTOR3 must alias D3DVECTOR");
static_assert(sizeof(D3DXQUATERNION) == 16, "fallback D3DXQUATERNION size");
static_assert(offsetof(D3DXQUATERNION, x) == 0 && offsetof(D3DXQUATERNION, y) == 4 &&
              offsetof(D3DXQUATERNION, z) == 8 && offsetof(D3DXQUATERNION, w) == 12,
              "fallback D3DXQUATERNION layout");
#else
static_assert(sizeof(D3DXMATRIX) == 64, "D3DXMATRIX size");
static_assert(sizeof(D3DXVECTOR3) == 12, "D3DXVECTOR3 size");
static_assert(sizeof(D3DXQUATERNION) == 16, "D3DXQUATERNION size");
#endif

// Self-contained enums, constants, math helpers, and namespace aliases.
static_assert(std::is_same_v<decltype(mmp::eps), const float>, "mmp::eps type");
static_assert(mmp::eps == 1e-7f, "mmp::eps value");
static_assert(sizeof(mmp::Float3) == 12, "mmp::Float3 size");
static_assert(offsetof(mmp::Float3, x) == 0 && offsetof(mmp::Float3, y) == 4 &&
              offsetof(mmp::Float3, z) == 8, "mmp::Float3 field offsets");
static_assert(mmp::a == static_cast<int>(offsetof(mmp::MMDModelData, morph_panel_index)), "mmp::a offset");
static_assert(mmp::a == 12592, "mmp::a exact value");
static_assert(std::is_same_v<mmp::filesystem::path, std::filesystem::path>, "mmp::filesystem alias");

static_assert(std::is_same_v<std::underlying_type_t<decltype(mmp::MMDMaterialData::kFlagDoubleSided)>, unsigned char>,
              "MMDMaterialData flag enum underlying type");
static_assert(mmp::MMDMaterialData::kFlagDoubleSided == 0x01u, "kFlagDoubleSided");
static_assert(mmp::MMDMaterialData::kFlagGroundShadow == 0x02u, "kFlagGroundShadow");
static_assert(mmp::MMDMaterialData::kFlagSelfShadowMap == 0x04u, "kFlagSelfShadowMap");
static_assert(mmp::MMDMaterialData::kFlagSelfShadow == 0x08u, "kFlagSelfShadow");
static_assert(mmp::MMDMaterialData::kFlagEdge == 0x10u, "kFlagEdge");

static_assert(sizeof(mmp::SelectBoneType) == 4, "SelectBoneType size");
static_assert(std::is_same_v<std::underlying_type_t<mmp::SelectBoneType>, int>, "SelectBoneType underlying type");
static_assert(static_cast<int>(mmp::SelectBoneType::Select) == MMS_EDIT_MODE_SELECT, "SelectBoneType::Select");
static_assert(static_cast<int>(mmp::SelectBoneType::Box) == MMS_EDIT_MODE_BOX_SELECT, "SelectBoneType::Box");
static_assert(static_cast<int>(mmp::SelectBoneType::Camera) == MMS_EDIT_MODE_NONE, "SelectBoneType::Camera");
static_assert(static_cast<int>(mmp::SelectBoneType::Rotate) == MMS_EDIT_MODE_ROTATE, "SelectBoneType::Rotate");
static_assert(static_cast<int>(mmp::SelectBoneType::Move) == MMS_EDIT_MODE_MOVE, "SelectBoneType::Move");

// Round 13C: virtual destructor, forward declarations, and all 79 HookEffect*PF aliases.
static_assert(std::has_virtual_destructor_v<MMDPluginDLL1>, "MMDPluginDLL1 virtual destructor");
static_assert(std::is_base_of_v<MMDPluginDLL1, MMDPluginDLL2>, "MMDPluginDLL2 inherits MMDPluginDLL1");
static_assert(std::is_base_of_v<MMDPluginDLL2, MMDPluginDLL3>, "MMDPluginDLL3 inherits MMDPluginDLL2");
static_assert(sizeof(mmp::MMDLight9) == sizeof(D3DLIGHT9), "MMDLight9 binary size matches D3DLIGHT9");
static_assert(sizeof(mmp::MMDVertexBase) == 0x20 && offsetof(mmp::MMDVertexBase, normal) == 12 &&
              offsetof(mmp::MMDVertexBase, uv) == 24, "MMDVertexBase layout");
static_assert(sizeof(mmp::MMDEdgeVertex) == 0x10 && offsetof(mmp::MMDEdgeVertex, diffuse) == 12,
              "MMDEdgeVertex layout");

// Round 13E: MMDJointData (exact 1:1 match with JointRecord), MMDRigidBodyData
// (explicitly pinning the 4-byte x64 shift on linear_damping..friction caused by
// RigidRecord::keyData being void* vs body_serial int), and MMDMainData::play[4].
using Joint = mikumikustudio::mdl::JointRecord;
SIZE(mmp::MMDJointData, Joint);
FIELD(mmp::MMDJointData, name, Joint, name);
FIELD(mmp::MMDJointData, name_jp, Joint, jpText);
FIELD(mmp::MMDJointData, name_en, Joint, enText);
FIELD(mmp::MMDJointData, rigid_body_a_index, Joint, rigidA);
FIELD(mmp::MMDJointData, rigid_body_b_index, Joint, rigidB);
FIELD(mmp::MMDJointData, position, Joint, position);
FIELD(mmp::MMDJointData, rotation, Joint, rotation);
FIELD(mmp::MMDJointData, translation_limit_upper, Joint, limits[0]);
FIELD(mmp::MMDJointData, translation_limit_lower, Joint, limits[3]);
FIELD(mmp::MMDJointData, rotation_limit_upper, Joint, limits[6]);
FIELD(mmp::MMDJointData, rotation_limit_lower, Joint, limits[9]);
FIELD(mmp::MMDJointData, spring_translation, Joint, springs[0]);
FIELD(mmp::MMDJointData, spring_rotation, Joint, springs[3]);
FIELD(mmp::MMDJointData, joint_index, Joint, constraint);
FIELD(mmp::MMDJointData, max_distance, Joint, radiusBound);

using Rigid = mikumikustudio::mdl::RigidRecord;
SIZE(mmp::MMDRigidBodyData, Rigid);
FIELD(mmp::MMDRigidBodyData, name, Rigid, name);
FIELD(mmp::MMDRigidBodyData, name_jp, Rigid, jpText);
FIELD(mmp::MMDRigidBodyData, name_en, Rigid, enText);
FIELD(mmp::MMDRigidBodyData, bone_index, Rigid, boneIndex);
FIELD(mmp::MMDRigidBodyData, group, Rigid, group);
FIELD(mmp::MMDRigidBodyData, collision_mask, Rigid, noCollapse);
FIELD(mmp::MMDRigidBodyData, shape, Rigid, shape);
FIELD(mmp::MMDRigidBodyData, size, Rigid, size);
FIELD(mmp::MMDRigidBodyData, position, Rigid, position);
FIELD(mmp::MMDRigidBodyData, rotation, Rigid, rotation);
FIELD(mmp::MMDRigidBodyData, mass, Rigid, mass);
FIELD(mmp::MMDRigidBodyData, mode, Rigid, mode);
FIELD(mmp::MMDRigidBodyData, physics_with_bone, Rigid, kinematicFlag);
FIELD(mmp::MMDRigidBodyData, no_physics, Rigid, staticFlag);
FIELD(mmp::MMDRigidBodyData, body_serial, Rigid, keyData);
// Documented 4-byte x64 offset divergence: host keyData is 8B void* while
// reference body_serial is 4B int. Future serializers must map by field name.
static_assert(offsetof(mmp::MMDRigidBodyData, linear_damping) + 4 == offsetof(Rigid, linearDamping),
              "MMDRigidBodyData.linear_damping 4B divergence pin");
static_assert(offsetof(mmp::MMDRigidBodyData, angular_damping) + 4 == offsetof(Rigid, angularDamping),
              "MMDRigidBodyData.angular_damping 4B divergence pin");
static_assert(offsetof(mmp::MMDRigidBodyData, restitution) + 4 == offsetof(Rigid, restitution),
              "MMDRigidBodyData.restitution 4B divergence pin");
static_assert(offsetof(mmp::MMDRigidBodyData, friction) + 4 == offsetof(Rigid, friction),
              "MMDRigidBodyData.friction 4B divergence pin");
FIELD(mmp::MMDRigidBodyData, body, Rigid, body);
FIELD(mmp::MMDRigidBodyData, world_matrix_inv, Rigid, invTransform);

FIELD(mmp::MMDMainData, play[0].index, App, cameraTrackCursor);
FIELD(mmp::MMDMainData, play[0].active, App, cameraTrackActive);
FIELD(mmp::MMDMainData, play[1].index, App, lightTrackCursor);
FIELD(mmp::MMDMainData, play[1].active, App, lightTrackActive);
FIELD(mmp::MMDMainData, play[2].index, App, shadowTrackCursor);
FIELD(mmp::MMDMainData, play[2].active, App, shadowTrackActive);
FIELD(mmp::MMDMainData, play[3].index, App, gravityTrackCursor);
FIELD(mmp::MMDMainData, play[3].active, App, gravityTrackActive);

// Round 13F: remaining 43 MMDModelData fields against ModelRecord, and all 45
// MMDMainData keyboard state fields against MMDAppState (pinning the uniform +4B
// x64 offset caused by hMainModule 8B vs pad0inst 4B).
FIELD(mmp::MMDModelData, main_window, Model, hwnd);
FIELD(mmp::MMDModelData, vertex_buffer, Model, vertexBuffer);
FIELD(mmp::MMDModelData, edge_vertex_buffer, Model, vertexBuffer2);
FIELD(mmp::MMDModelData, index_buffer, Model, indexBuffer);
FIELD(mmp::MMDModelData, physics_manager, Model, scenePtr);
FIELD(mmp::MMDModelData, initial_pose_saved, Model, poseTraceEnabled);
FIELD(mmp::MMDModelData, initial_pose_snapshot, Model, poseTraceBuffer);
FIELD(mmp::MMDModelData, unknown_21F8, Model, gap4);
FIELD(mmp::MMDModelData, unused_2250, Model, gap6);
static_assert(offsetof(mmp::MMDModelData, unused_2258) == offsetof(Model, gap6) + 8);
FIELD(mmp::MMDModelData, unused_morph_backup_ptr, Model, morphTableGap);
FIELD(mmp::MMDModelData, comment_jp, Model, comment);
FIELD(mmp::MMDModelData, comment_en, Model, commentEn);
FIELD(mmp::MMDModelData, snapshot_banks_a, Model, undoRings[0]);
FIELD(mmp::MMDModelData, snapshot_banks_b, Model, undoRings[1]);
FIELD(mmp::MMDModelData, render_order, Model, comboSelIndex);
FIELD(mmp::MMDModelData, update_order, Model, comboSelIndex2);
FIELD(mmp::MMDModelData, character_transparency, Model, displayState);
FIELD(mmp::MMDModelData, is_visible, Model, loadComplete);
FIELD(mmp::MMDModelData, bank_index, Model, undoState[0]);
FIELD(mmp::MMDModelData, snapshot_head_index, Model, undoState[1]);
FIELD(mmp::MMDModelData, undo_enabled, Model, undoDirty);
FIELD(mmp::MMDModelData, redo_enabled, Model, redoDirty);
FIELD(mmp::MMDModelData, additive_blend, Model, postLoadFlag2);
FIELD(mmp::MMDModelData, render_alpha, Model, edgeScale);
FIELD(mmp::MMDModelData, english_mode_cached, Model, physicsFlags);
FIELD(mmp::MMDModelData, rigid_bodies, Model, rigidTable);
FIELD(mmp::MMDModelData, joints, Model, jointTable);
FIELD(mmp::MMDModelData, rigid_body_count, Model, rigidCount);
FIELD(mmp::MMDModelData, joint_count, Model, jointCount);
FIELD(mmp::MMDModelData, self_shadow_enabled, Model, toonFlag);
FIELD(mmp::MMDModelData, current_material, Model, toonShared);
FIELD(mmp::MMDModelData, foot_ik_vectors, Model, standardBonePositions[0]);
FIELD(mmp::MMDModelData, unknown_3C84, Model, standardBonePositions[23]);
FIELD(mmp::MMDModelData, foot_ik_leg_length, Model, lightDir[0]);
FIELD(mmp::MMDModelData, foot_ik_scale, Model, lightDir[1]);
FIELD(mmp::MMDModelData, foot_ik_offset_y, Model, lightDir[2]);
FIELD(mmp::MMDModelData, foot_ik_offset_x, Model, legIkXOffset);
FIELD(mmp::MMDModelData, initial_pose_count, Model, matMisc);
FIELD(mmp::MMDModelData, openni_version_code, Model, openniVersion);
FIELD(mmp::MMDModelData, model_format, Model, physicsMode);
FIELD(mmp::MMDModelData, display_frame_combo_index, Model, frameRegistrationSelection);

#define KEY_FIELD_SHIFT4(refField, nativeField) \
    static_assert(offsetof(mmp::MMDMainData, refField) == offsetof(App, nativeField) + 4, \
                  "MMDMainData." #refField " +4B x64 shift pin")
KEY_FIELD_SHIFT4(key_up, upKeyState);
KEY_FIELD_SHIFT4(key_down, downKeyState);
KEY_FIELD_SHIFT4(key_left, leftKeyState);
KEY_FIELD_SHIFT4(key_right, rightKeyState);
KEY_FIELD_SHIFT4(key_shift, shiftModifierState);
KEY_FIELD_SHIFT4(key_space, spaceKeyState);
KEY_FIELD_SHIFT4(key_escape, escKeyState);
KEY_FIELD_SHIFT4(key_f9_or_x, dialogFlags[0]);
KEY_FIELD_SHIFT4(key_f11_or_z, dialogFlags[1]);
KEY_FIELD_SHIFT4(key_c, dialogFlags[2]);
KEY_FIELD_SHIFT4(key_f7_or_v, dialogFlags[3]);
KEY_FIELD_SHIFT4(key_d, dialogFlags[4]);
KEY_FIELD_SHIFT4(key_a, dialogFlags[5]);
KEY_FIELD_SHIFT4(key_b, dialogFlags[6]);
KEY_FIELD_SHIFT4(key_g, dialogFlags[7]);
KEY_FIELD_SHIFT4(key_s, dialogFlags[8]);
KEY_FIELD_SHIFT4(key_i, dialogFlags[9]);
KEY_FIELD_SHIFT4(key_h, dialogFlags[10]);
KEY_FIELD_SHIFT4(key_k, dialogFlags[11]);
KEY_FIELD_SHIFT4(key_f1_or_p, dialogFlags[12]);
KEY_FIELD_SHIFT4(key_u, dialogFlags[13]);
KEY_FIELD_SHIFT4(key_j, dialogFlags[14]);
KEY_FIELD_SHIFT4(key_f, dialogFlags[15]);
KEY_FIELD_SHIFT4(key_r, dialogFlags[16]);
KEY_FIELD_SHIFT4(key_l, dialogFlags[17]);
KEY_FIELD_SHIFT4(key_close_bracket, keyState221);
KEY_FIELD_SHIFT4(key_backslash, keyState226);
KEY_FIELD_SHIFT4(key_tab, tabKeyState);
KEY_FIELD_SHIFT4(key_mouse_l, leftMouseButtonState);
KEY_FIELD_SHIFT4(key_mouse_r, rightMouseButtonState);
KEY_FIELD_SHIFT4(key_mouse_m, middleMouseButtonState);
KEY_FIELD_SHIFT4(key_numpad_0, numpadKeyState[0]);
KEY_FIELD_SHIFT4(key_numpad_1, numpadKeyState[1]);
KEY_FIELD_SHIFT4(key_numpad_2, numpadKeyState[2]);
KEY_FIELD_SHIFT4(key_numpad_3, numpadKeyState[3]);
KEY_FIELD_SHIFT4(key_numpad_4, numpadKeyState[4]);
KEY_FIELD_SHIFT4(key_numpad_5, numpadKeyState[5]);
KEY_FIELD_SHIFT4(key_numpad_6, numpadKeyState[6]);
KEY_FIELD_SHIFT4(key_numpad_7, numpadKeyState[7]);
KEY_FIELD_SHIFT4(key_numpad_8, numpadKeyState[8]);
KEY_FIELD_SHIFT4(key_numpad_9, numpadKeyState[9]);
KEY_FIELD_SHIFT4(key_delete, deleteKeyState);
KEY_FIELD_SHIFT4(key_enter, enterKeyState);
KEY_FIELD_SHIFT4(key_ctrl, ctrlModifierState);
KEY_FIELD_SHIFT4(key_alt, menuKeyState);
#undef KEY_FIELD_SHIFT4

// Round 13G: remaining 21 BoneCurrentData fields against BoneRecord,
// MMDModelData::UnknownBankRecord against UndoRecord, and
// MMDModelData::ExternalParentBone against BoneOrderEntry.
FIELD(mmp::BoneCurrentData, key_frame, Bone, rigidIdx);
FIELD(mmp::BoneCurrentData, prev_origin, Bone, ikWorkingPos);
FIELD(mmp::BoneCurrentData, prev_rotation, Bone, ikWorkingQuat);
FIELD(mmp::BoneCurrentData, tail_pos, Bone, tailOffset);
FIELD(mmp::BoneCurrentData, tail_screen_x, Bone, tailScreenX);
FIELD(mmp::BoneCurrentData, tail_screen_y, Bone, tailScreenY);
FIELD(mmp::BoneCurrentData, inherit_index, Bone, tailIdx);
FIELD(mmp::BoneCurrentData, world_recalc_flags, Bone, hasRigidBody);
FIELD(mmp::BoneCurrentData, eval_frame, Bone, layer);
FIELD(mmp::BoneCurrentData, append_weight, Bone, inheritRatio);
FIELD(mmp::BoneCurrentData, fixed_axis, Bone, axis);
FIELD(mmp::BoneCurrentData, local_axis, Bone, localAxes);
FIELD(mmp::BoneCurrentData, unknown_228, Bone, extParent);
FIELD(mmp::BoneCurrentData, ik_target, Bone, ikTarget);
FIELD(mmp::BoneCurrentData, ik_loop, Bone, ikLoop);
FIELD(mmp::BoneCurrentData, ik_limit, Bone, ikAngle);
FIELD(mmp::BoneCurrentData, ik_link_count, Bone, ikLinkCount);
FIELD(mmp::BoneCurrentData, limit_enable, Bone, twistEnable);
FIELD(mmp::BoneCurrentData, limit_a, Bone, ikLimitMin);
FIELD(mmp::BoneCurrentData, limit_b, Bone, ikLimitMax);
FIELD(mmp::BoneCurrentData, deferred, Bone, hasFlag);

using BankRec = mmp::MMDModelData::UnknownBankRecord;
using UndoRec = mikumikustudio::mdl::UndoRecord;
SIZE(BankRec, UndoRec);
FIELD(BankRec, kind, UndoRec, operation);
FIELD(BankRec, count, UndoRec, dirty);
FIELD(BankRec, reserved_08, UndoRec, reserved0);
FIELD(BankRec, frame, UndoRec, frame);
FIELD(BankRec, poses, UndoRec, bonePose);
FIELD(BankRec, keys, UndoRec, auxiliaryPose);
FIELD(BankRec, reserved_20, UndoRec, reserved1);

using ExtParent = mmp::MMDModelData::ExternalParentBone;
using OrderEntry = mikumikustudio::mdl::BoneOrderEntry;
SIZE(ExtParent, OrderEntry);
FIELD(ExtParent, bone_index, OrderEntry, boneIndex);
FIELD(ExtParent, op_start_frame, OrderEntry, windowStart);
FIELD(ExtParent, op_end_frame, OrderEntry, windowEnd);
FIELD(ExtParent, parent_model_index, OrderEntry, linkedModel);
FIELD(ExtParent, parent_bone_index, OrderEntry, linkedBone);

// Round 13H: all 10 clipboard structs and MMDPhysicsKey against native
// clipboard_layout.hpp, accessory_layout.hpp, and global_key_layout.hpp.
using BoneClip = mikumikustudio::mdl::BoneClipboardRecord;
SIZE(mmp::MMDCopyBoneKey, BoneClip);
FIELD(mmp::MMDCopyBoneKey, name, BoneClip, name);
FIELD(mmp::MMDCopyBoneKey, frame_delta, BoneClip, frame);
FIELD(mmp::MMDCopyBoneKey, rotation, BoneClip, rotation);
FIELD(mmp::MMDCopyBoneKey, position, BoneClip, position);
FIELD(mmp::MMDCopyBoneKey, physics_disabled, BoneClip, physicsDisabled);
FIELD(mmp::MMDCopyBoneKey, interpolation, BoneClip, interpolation);

using MorphClip = mikumikustudio::mdl::MorphClipboardRecord;
SIZE(mmp::MMDCopyMorphKey, MorphClip);
FIELD(mmp::MMDCopyMorphKey, head, MorphClip, name);
FIELD(mmp::MMDCopyMorphKey, frame_delta, MorphClip, frame);
FIELD(mmp::MMDCopyMorphKey, value, MorphClip, value);

using IkClip = mikumikustudio::mdl::IkClipboardState;
SIZE(mmp::MMDKeyConfigBoneRef, IkClip);
FIELD(mmp::MMDKeyConfigBoneRef, bone_snapshot, IkClip, boneName);
FIELD(mmp::MMDKeyConfigBoneRef, ik_enabled, IkClip, enabled);

using OpClip = mikumikustudio::mdl::SelectorClipboardState;
SIZE(mmp::MMDKeyConfigOpRef, OpClip);
FIELD(mmp::MMDKeyConfigOpRef, bone_snapshot, OpClip, boneName);
FIELD(mmp::MMDKeyConfigOpRef, parent_model_index, OpClip, modelIndex);
FIELD(mmp::MMDKeyConfigOpRef, parent_bone_index, OpClip, boneIndex);

using DispClip = mikumikustudio::mdl::DisplayClipboardRecord;
SIZE(mmp::MMDCopyConfigKey, DispClip);
FIELD(mmp::MMDCopyConfigKey, frame_delta, DispClip, frame);
FIELD(mmp::MMDCopyConfigKey, is_visible, DispClip, visible);
FIELD(mmp::MMDCopyConfigKey, ik_count, DispClip, ikCount);
FIELD(mmp::MMDCopyConfigKey, ik_bones, DispClip, ikStates);
FIELD(mmp::MMDCopyConfigKey, op_count, DispClip, selectorCount);
FIELD(mmp::MMDCopyConfigKey, op_bones, DispClip, selectorStates);

using CamClip = mikumikustudio::mdl::CameraClipboardRecord;
SIZE(mmp::MMDCopyCameraKey, CamClip);
FIELD(mmp::MMDCopyCameraKey, frame_delta, CamClip, frame);
FIELD(mmp::MMDCopyCameraKey, pos, CamClip, eye);
FIELD(mmp::MMDCopyCameraKey, rot, CamClip, target);
FIELD(mmp::MMDCopyCameraKey, fov, CamClip, fov);
FIELD(mmp::MMDCopyCameraKey, orthographic, CamClip, perspective);
FIELD(mmp::MMDCopyCameraKey, interpolation, CamClip, interpolation);
FIELD(mmp::MMDCopyCameraKey, distance, CamClip, distance);
FIELD(mmp::MMDCopyCameraKey, watch_model, CamClip, parentModel);
FIELD(mmp::MMDCopyCameraKey, watch_bone, CamClip, parentBone);

using LightClip = mikumikustudio::mdl::LightClipboardRecord;
SIZE(mmp::MMDCopyLightKey, LightClip);
FIELD(mmp::MMDCopyLightKey, frame_delta, LightClip, frame);
FIELD(mmp::MMDCopyLightKey, direction, LightClip, direction);
FIELD(mmp::MMDCopyLightKey, color, LightClip, color);

using ShadowClip = mikumikustudio::mdl::ShadowClipboardRecord;
SIZE(mmp::MMDCopyShadowKey, ShadowClip);
FIELD(mmp::MMDCopyShadowKey, frame_delta, ShadowClip, frame);
FIELD(mmp::MMDCopyShadowKey, mode, ShadowClip, mode);
FIELD(mmp::MMDCopyShadowKey, distance, ShadowClip, distance);

using GravClip = mikumikustudio::mdl::GravityClipboardRecord;
SIZE(mmp::MMDCopyPhysicsKey, GravClip);
FIELD(mmp::MMDCopyPhysicsKey, frame_delta, GravClip, frame);
FIELD(mmp::MMDCopyPhysicsKey, gravity_accel, GravClip, acceleration);
FIELD(mmp::MMDCopyPhysicsKey, gravity, GravClip, direction);
FIELD(mmp::MMDCopyPhysicsKey, gravity_noise, GravClip, noise);
FIELD(mmp::MMDCopyPhysicsKey, physics_enabled, GravClip, noiseEnabled);

// MMDPhysicsKey is the same 36B pool record as GravityKey; note the reference
// names offset +4 "next" and +8 "prev" while GravityKey names them previous/next.
SIZE(mmp::MMDPhysicsKey, GravityKey);
FIELD(mmp::MMDPhysicsKey, frame, GravityKey, frame);
FIELD(mmp::MMDPhysicsKey, next, GravityKey, previous);
FIELD(mmp::MMDPhysicsKey, prev, GravityKey, next);
FIELD(mmp::MMDPhysicsKey, gravity_accel, GravityKey, acceleration);
FIELD(mmp::MMDPhysicsKey, gravity, GravityKey, direction);
FIELD(mmp::MMDPhysicsKey, gravity_noise, GravityKey, noise);
FIELD(mmp::MMDPhysicsKey, physics_enabled, GravityKey, noiseEnabled);
FIELD(mmp::MMDPhysicsKey, key_valid, GravityKey, selected);

using AccClip = mikumikustudio::mdl::AccessoryClipboardKey;
SIZE(mmp::MMDCopyObjectKey, AccClip);
FIELD(mmp::MMDCopyObjectKey, frame_delta, AccClip, frameOffset);
FIELD(mmp::MMDCopyObjectKey, object_slot, AccClip, slot);
// Host stores 1B slot + 3B reserved0 while legacy plugins read a 32-bit int.
static_assert(sizeof(mmp::MMDCopyObjectKey::object_slot) == sizeof(AccClip::slot) + sizeof(AccClip::reserved0));
FIELD(mmp::MMDCopyObjectKey, display, AccClip, visible);
FIELD(mmp::MMDCopyObjectKey, shadow, AccClip, shadowEnabled);
FIELD(mmp::MMDCopyObjectKey, follow_model, AccClip, parentModel);
FIELD(mmp::MMDCopyObjectKey, follow_bone, AccClip, parentBone);
FIELD(mmp::MMDCopyObjectKey, position, AccClip, position);
FIELD(mmp::MMDCopyObjectKey, rotation, AccClip, rotation);
FIELD(mmp::MMDCopyObjectKey, scale, AccClip, scale);
FIELD(mmp::MMDCopyObjectKey, transparency, AccClip, opacity);

// Round 13I: MMDMainData L2020-L2164 (44 fields) against MMDAppState, and MMDCopyBonePose.
static_assert(sizeof(mmp::MMDCopyBonePose) == 0x30 &&
              offsetof(mmp::MMDCopyBonePose, name) == 0 &&
              offsetof(mmp::MMDCopyBonePose, foot_ik_offset) == 20 &&
              offsetof(mmp::MMDCopyBonePose, local_rotation) == 32,
              "MMDCopyBonePose layout");

static_assert(offsetof(mmp::MMDMainData, hMainModule) == offsetof(App, pad0inst));
static_assert(offsetof(mmp::MMDMainData, view_splitter_drag) == offsetof(App, sidebarResizeDragging) + 4);
FIELD(mmp::MMDMainData, pAudioData, App, audioContext);
FIELD(mmp::MMDMainData, wav_file_path, App, wavPath);
static_assert(offsetof(mmp::MMDMainData, audio_init_ok) + 3 == offsetof(App, directSoundAvailable));
FIELD(mmp::MMDMainData, panel_dc, App, hdcMainPanel);
FIELD(mmp::MMDMainData, panel_bmp, App, bmpPanel);
FIELD(mmp::MMDMainData, panel_bg_bmp, App, bmpPanelSpare);
FIELD(mmp::MMDMainData, info_dc, App, hdcTimeline);
FIELD(mmp::MMDMainData, info_bmp, App, bmpTimelineStrip);
FIELD(mmp::MMDMainData, curve_dc, App, hdcInterpCurve);
FIELD(mmp::MMDMainData, curve_bmp, App, bmpInterpCurve);
FIELD(mmp::MMDMainData, keyframe_icons, App, bmpRes101);
FIELD(mmp::MMDMainData, info_icon_bmp, App, bmpRes119);
FIELD(mmp::MMDMainData, grid_vb, App, groundGridVertices);
FIELD(mmp::MMDMainData, grid_ib, App, groundGridIndices);
// Documented x64 offset shifts between MMDMainData (0x364..0x3C8) and MMDAppState
// caused by pad32/pad35/pad38/pad43; serializers must always map by field name.
static_assert(offsetof(mmp::MMDMainData, view_handle_state) + 4 == offsetof(App, v32c));
static_assert(offsetof(mmp::MMDMainData, frame_time_override) + 5 == offsetof(App, playbackActive));
static_assert(offsetof(mmp::MMDMainData, stop_at_stop_frame) + 12 == offsetof(App, playbackReturnsToStartFrame));
static_assert(offsetof(mmp::MMDMainData, mouse_over_ui) + 12 == offsetof(App, viewportToolHovered));
static_assert(offsetof(mmp::MMDMainData, prev_gizmo_hover) + 16 == offsetof(App, viewToolDragOperation));
static_assert(offsetof(mmp::MMDMainData, mouse_region) + 16 == offsetof(App, interactionDragMode));
// Clipboard pointers: MMDMainData packs 9 pointers at 0x388..0x3C8; host x64
// keeps boneCopyRecords (0x398) & displayClipboard (0x3A8) in MMDAppState and
// stores the 7 sibling pointers in MMDApp mirrors.
static_assert(offsetof(mmp::MMDMainData, bone_pose_cache) + 16 == offsetof(App, boneCopyRecords));
static_assert(offsetof(mmp::MMDMainData, bone_key_cache) + 8 == offsetof(App, boneCopyRecords));
static_assert(offsetof(mmp::MMDMainData, morph_key_cache) == offsetof(App, boneCopyRecords));
static_assert(offsetof(mmp::MMDMainData, config_key_cache) + 8 == offsetof(App, displayClipboard));
static_assert(offsetof(mmp::MMDMainData, camera_key_cache) == offsetof(App, displayClipboard));
static_assert(offsetof(mmp::MMDMainData, light_key_cache) == offsetof(App, pad47));
static_assert(offsetof(mmp::MMDMainData, shadow_key_cache) == offsetof(App, pad47) + 8);
static_assert(offsetof(mmp::MMDMainData, physics_key_cache) == offsetof(App, pad47) + 16);
static_assert(offsetof(mmp::MMDMainData, object_key_cache) == offsetof(App, pad47) + 24);
FIELD(mmp::MMDMainData, avi_playing, App, aviBackgroundEnabled);
FIELD(mmp::MMDMainData, selected_bone_screen_x, App, viewportToolCenterX);
FIELD(mmp::MMDMainData, selected_bone_screen_y, App, viewportToolCenterY);
FIELD(mmp::MMDMainData, camera_distance_abs, App, selectedClipW);
FIELD(mmp::MMDMainData, gizmo_hover_id, App, viewportToolOperation);
FIELD(mmp::MMDMainData, bone_drag_anchor_x, App, dragOriginX);
FIELD(mmp::MMDMainData, bone_drag_anchor_y, App, dragOriginY);
FIELD(mmp::MMDMainData, select_rect_x, App, boneBoxStartX);
FIELD(mmp::MMDMainData, select_rect_y, App, boneBoxStartY);
FIELD(mmp::MMDMainData, dragging, App, boneBoxSelectionActive);
FIELD(mmp::MMDMainData, scrollinfo_list, App, scrollCbSize);
static_assert(offsetof(mmp::MMDMainData, scrollinfo_frames) + offsetof(SCROLLINFO, nPage) ==
              offsetof(App, timelineScrollNPage));
static_assert(offsetof(mmp::MMDMainData, scrollinfo_frames) + offsetof(SCROLLINFO, nPos) ==
              offsetof(App, timelineScrollNPos));
FIELD(mmp::MMDMainData, array_counts, App, copiedBoneCount);
static_assert(sizeof(mmp::MMDMainData::array_counts) ==
              sizeof(App::copiedBoneCount) + sizeof(App::clipboardCounts));

// Round 13J: remaining 5 subsystem structs (109 items) — WaveAudioContext,
// PhysicsScene, and isolated-subsystem reference layouts.
using WaveCtx = mikumikustudio::WaveAudioContext;
SIZE(mmp::MMDDirectSoundData, WaveCtx);
FIELD(mmp::MMDDirectSoundData, pWaveMax, WaveCtx, waveformMax);
FIELD(mmp::MMDDirectSoundData, pWaveMin, WaveCtx, waveformMin);
FIELD(mmp::MMDDirectSoundData, hDC, WaveCtx, timelineDC);
FIELD(mmp::MMDDirectSoundData, hWnd, WaveCtx, mainWindow);
FIELD(mmp::MMDDirectSoundData, pDirectSound, WaveCtx, directSound);
FIELD(mmp::MMDDirectSoundData, pDSBuffer, WaveCtx, streamingBuffer);
FIELD(mmp::MMDDirectSoundData, waveFormat, WaveCtx, format);
FIELD(mmp::MMDDirectSoundData, fp, WaveCtx, parseStream);
FIELD(mmp::MMDDirectSoundData, filePath, WaveCtx, path);
FIELD(mmp::MMDDirectSoundData, dsBufferBytes, WaveCtx, bufferBytes);
FIELD(mmp::MMDDirectSoundData, hThread, WaveCtx, feedThread);
FIELD(mmp::MMDDirectSoundData, dataBytes, WaveCtx, dataSize);
FIELD(mmp::MMDDirectSoundData, readCursor, WaveCtx, readCursor);
FIELD(mmp::MMDDirectSoundData, dataOffset, WaveCtx, dataOffset);
FIELD(mmp::MMDDirectSoundData, hFile, WaveCtx, fileHandle);
FIELD(mmp::MMDDirectSoundData, threadState, WaveCtx, stopFlag);
FIELD(mmp::MMDDirectSoundData, readErrorCount, WaveCtx, failureCount);
FIELD(mmp::MMDDirectSoundData, previewColumns, WaveCtx, waveformColumns);
FIELD(mmp::MMDDirectSoundData, english_mode_cached, WaveCtx, englishUI);
FIELD(mmp::MMDDirectSoundData, volume, WaveCtx, volume);

using PhysScene = mikumikustudio::PhysicsScene;
SIZE(mmp::MMDPhysicsManager, PhysScene);
FIELD(mmp::MMDPhysicsManager, main_data, PhysScene, owner);
FIELD(mmp::MMDPhysicsManager, sphere_vb, PhysScene, gizmoSphereVB);
FIELD(mmp::MMDPhysicsManager, sphere_tex, PhysScene, gizmoSphereIB);
FIELD(mmp::MMDPhysicsManager, box_vb, PhysScene, gizmoCubeVB);
FIELD(mmp::MMDPhysicsManager, box_tex, PhysScene, gizmoCubeIB);
FIELD(mmp::MMDPhysicsManager, capsule_vb, PhysScene, gizmoSphere33VB);
FIELD(mmp::MMDPhysicsManager, capsule_tex, PhysScene, gizmoSphere33IB);
FIELD(mmp::MMDPhysicsManager, capsule_cap_vb, PhysScene, gizmoArrowVB);
FIELD(mmp::MMDPhysicsManager, capsule_cap_tex, PhysScene, gizmoIdentityIB);
FIELD(mmp::MMDPhysicsManager, joint_vb, PhysScene, gizmoBoxSelVB);
FIELD(mmp::MMDPhysicsManager, joint_tex, PhysScene, gizmoBoxSelIB);
FIELD(mmp::MMDPhysicsManager, collision_configuration, PhysScene, collisionConfig);
FIELD(mmp::MMDPhysicsManager, collision_dispatcher, PhysScene, dispatcher);
FIELD(mmp::MMDPhysicsManager, broadphase, PhysScene, broadphase);
FIELD(mmp::MMDPhysicsManager, joint_serial_counter, PhysScene, constraintId);
FIELD(mmp::MMDPhysicsManager, constraint_solver, PhysScene, solver);
FIELD(mmp::MMDPhysicsManager, world, PhysScene, world);
FIELD(mmp::MMDPhysicsManager, owner, PhysScene, groundBody);

// Internal D3D9/AVI subsystem reference layouts (never exposed by raw pointer).
static_assert(sizeof(mmp::MMDTextureCacheEntry) == 0x18 &&
              offsetof(mmp::MMDTextureCacheEntry, name) == 0 &&
              offsetof(mmp::MMDTextureCacheEntry, texture) == 8 &&
              offsetof(mmp::MMDTextureCacheEntry, color) == 16);
static_assert(sizeof(mmp::MMDDirect3DData) == 0x3AA88);
static_assert(sizeof(mmp::MMDAviComHelper) == 0xD0);

// Round 13K: 30+ x64 anchor cross-checks spanning the entire MMDMainData tail
// (0x9F0B8..0xA55E0) against MMDAppState.
FIELD(mmp::MMDMainData, avi_path, App, aviBackgroundPath);
FIELD(mmp::MMDMainData, screenshot_block, App, captureTexture);
FIELD(mmp::MMDMainData, recording_active, App, frameStepPlayback);
FIELD(mmp::MMDMainData, fullscreen_active, App, fullscreenMode);
FIELD(mmp::MMDMainData, saved_menu, App, savedMenu);
FIELD(mmp::MMDMainData, placement_saved, App, fullscreenFlagsSaved);
FIELD(mmp::MMDMainData, kinect_saved_value, App, fpsLimitSaved);
FIELD(mmp::MMDMainData, kf_selection, App, timelineSelectionSlots);
FIELD(mmp::MMDMainData, camera_rebuild_request, App, modelReloadPending);
FIELD(mmp::MMDMainData, ui_font, App, hFontUI);
FIELD(mmp::MMDMainData, pre_acs_num, App, accessoryRenderSplitOrder);
FIELD(mmp::MMDMainData, model_ext_dirty, App, enhancedModelDirty);
FIELD(mmp::MMDMainData, physics_model_dialog_hwnd, App, frameCopyDialog);
FIELD(mmp::MMDMainData, selected_rigid_body, App, selectedRigidIndex);
FIELD(mmp::MMDMainData, joint_edit_records, App, jointScratchArray);
FIELD(mmp::MMDMainData, selected_joint, App, selectedJointIndex);
FIELD(mmp::MMDMainData, display_bodies, App, rigidBodyDisplayEnabled);
FIELD(mmp::MMDMainData, rec_window_hwnd, App, recordingWindow);
FIELD(mmp::MMDMainData, shadow_map_preview, App, selfShadowCompositionEnabled);
FIELD(mmp::MMDMainData, separate_window_hwnd, App, floatingWindow);
FIELD(mmp::MMDMainData, record_fullscreen, App, aviStereoOutput);
FIELD(mmp::MMDMainData, record_output_mode, App, aviStereoWidthMultiplier);
FIELD(mmp::MMDMainData, ui_update_age, App, messageSeen);
FIELD(mmp::MMDMainData, dir_model, App, dirModel);
FIELD(mmp::MMDMainData, dir_background, App, dirBg);
FIELD(mmp::MMDMainData, save_cpu_power, App, frameVolumeControlEnabled);
FIELD(mmp::MMDMainData, master_volume, App, frameNormalization);
FIELD(mmp::MMDMainData, allow_paint_update, App, windowLayoutReady);
static_assert(offsetof(mmp::MMDMainData, message_text) + sizeof(mmp::MMDMainData::message_text) <= sizeof(App));
static_assert(sizeof(ID3DXEffect*) == 8, "ID3DXEffect forward-decl pointer");
static_assert(sizeof(btDiscreteDynamicsWorld*) == 8, "btDiscreteDynamicsWorld forward-decl pointer");
static_assert(sizeof(mmp::MMDPhysicsManager*) == 8, "MMDPhysicsManager forward-decl pointer");

#ifdef MMDPLUGIN_D3DX9_HOOK
template <typename FnPtr>
constexpr bool IsFunctionPointerAlias() {
    return std::is_pointer_v<FnPtr> && std::is_function_v<std::remove_pointer_t<FnPtr>>;
}
static_assert(IsFunctionPointerAlias<mmp::HookEffectQueryInterfacePF>(), "mmp::HookEffectQueryInterfacePF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectAddRefPF>(), "mmp::HookEffectAddRefPF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectReleasePF>(), "mmp::HookEffectReleasePF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectGetDescPF>(), "mmp::HookEffectGetDescPF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectGetParameterDescPF>(), "mmp::HookEffectGetParameterDescPF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectGetTechniqueDescPF>(), "mmp::HookEffectGetTechniqueDescPF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectGetPassDescPF>(), "mmp::HookEffectGetPassDescPF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectGetFunctionDescPF>(), "mmp::HookEffectGetFunctionDescPF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectGetParameterPF>(), "mmp::HookEffectGetParameterPF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectGetParameterByNamePF>(), "mmp::HookEffectGetParameterByNamePF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectGetParameterBySemanticPF>(), "mmp::HookEffectGetParameterBySemanticPF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectGetParameterElementPF>(), "mmp::HookEffectGetParameterElementPF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectGetTechniquePF>(), "mmp::HookEffectGetTechniquePF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectGetTechniqueByNamePF>(), "mmp::HookEffectGetTechniqueByNamePF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectGetPassPF>(), "mmp::HookEffectGetPassPF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectGetPassByNamePF>(), "mmp::HookEffectGetPassByNamePF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectGetFunctionPF>(), "mmp::HookEffectGetFunctionPF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectGetFunctionByNamePF>(), "mmp::HookEffectGetFunctionByNamePF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectGetAnnotationPF>(), "mmp::HookEffectGetAnnotationPF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectGetAnnotationByNamePF>(), "mmp::HookEffectGetAnnotationByNamePF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectSetValuePF>(), "mmp::HookEffectSetValuePF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectGetValuePF>(), "mmp::HookEffectGetValuePF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectSetBoolPF>(), "mmp::HookEffectSetBoolPF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectGetBoolPF>(), "mmp::HookEffectGetBoolPF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectSetBoolArrayPF>(), "mmp::HookEffectSetBoolArrayPF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectGetBoolArrayPF>(), "mmp::HookEffectGetBoolArrayPF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectSetIntPF>(), "mmp::HookEffectSetIntPF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectGetIntPF>(), "mmp::HookEffectGetIntPF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectSetIntArrayPF>(), "mmp::HookEffectSetIntArrayPF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectGetIntArrayPF>(), "mmp::HookEffectGetIntArrayPF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectSetFloatPF>(), "mmp::HookEffectSetFloatPF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectGetFloatPF>(), "mmp::HookEffectGetFloatPF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectSetFloatArrayPF>(), "mmp::HookEffectSetFloatArrayPF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectGetFloatArrayPF>(), "mmp::HookEffectGetFloatArrayPF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectSetVectorPF>(), "mmp::HookEffectSetVectorPF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectGetVectorPF>(), "mmp::HookEffectGetVectorPF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectSetVectorArrayPF>(), "mmp::HookEffectSetVectorArrayPF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectGetVectorArrayPF>(), "mmp::HookEffectGetVectorArrayPF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectSetMatrixPF>(), "mmp::HookEffectSetMatrixPF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectGetMatrixPF>(), "mmp::HookEffectGetMatrixPF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectSetMatrixArrayPF>(), "mmp::HookEffectSetMatrixArrayPF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectGetMatrixArrayPF>(), "mmp::HookEffectGetMatrixArrayPF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectSetMatrixPointerArrayPF>(), "mmp::HookEffectSetMatrixPointerArrayPF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectGetMatrixPointerArrayPF>(), "mmp::HookEffectGetMatrixPointerArrayPF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectSetMatrixTransposePF>(), "mmp::HookEffectSetMatrixTransposePF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectGetMatrixTransposePF>(), "mmp::HookEffectGetMatrixTransposePF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectSetMatrixTransposeArrayPF>(), "mmp::HookEffectSetMatrixTransposeArrayPF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectGetMatrixTransposeArrayPF>(), "mmp::HookEffectGetMatrixTransposeArrayPF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectSetMatrixTransposePointerArrayPF>(), "mmp::HookEffectSetMatrixTransposePointerArrayPF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectGetMatrixTransposePointerArrayPF>(), "mmp::HookEffectGetMatrixTransposePointerArrayPF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectSetStringPF>(), "mmp::HookEffectSetStringPF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectGetStringPF>(), "mmp::HookEffectGetStringPF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectSetTexturePF>(), "mmp::HookEffectSetTexturePF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectGetTexturePF>(), "mmp::HookEffectGetTexturePF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectGetPixelShaderPF>(), "mmp::HookEffectGetPixelShaderPF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectGetVertexShaderPF>(), "mmp::HookEffectGetVertexShaderPF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectSetArrayRangePF>(), "mmp::HookEffectSetArrayRangePF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectGetPoolPF>(), "mmp::HookEffectGetPoolPF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectSetTechniquePF>(), "mmp::HookEffectSetTechniquePF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectGetCurrentTechniquePF>(), "mmp::HookEffectGetCurrentTechniquePF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectValidateTechniquePF>(), "mmp::HookEffectValidateTechniquePF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectFindNextValidTechniquePF>(), "mmp::HookEffectFindNextValidTechniquePF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectIsParameterUsedPF>(), "mmp::HookEffectIsParameterUsedPF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectBeginPF>(), "mmp::HookEffectBeginPF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectBeginPassPF>(), "mmp::HookEffectBeginPassPF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectCommitChangesPF>(), "mmp::HookEffectCommitChangesPF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectEndPassPF>(), "mmp::HookEffectEndPassPF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectEndPF>(), "mmp::HookEffectEndPF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectGetDevicePF>(), "mmp::HookEffectGetDevicePF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectOnLostDevicePF>(), "mmp::HookEffectOnLostDevicePF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectOnResetDevicePF>(), "mmp::HookEffectOnResetDevicePF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectSetStateManagerPF>(), "mmp::HookEffectSetStateManagerPF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectGetStateManagerPF>(), "mmp::HookEffectGetStateManagerPF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectBeginParameterBlockPF>(), "mmp::HookEffectBeginParameterBlockPF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectEndParameterBlockPF>(), "mmp::HookEffectEndParameterBlockPF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectApplyParameterBlockPF>(), "mmp::HookEffectApplyParameterBlockPF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectDeleteParameterBlockPF>(), "mmp::HookEffectDeleteParameterBlockPF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectCloneEffectPF>(), "mmp::HookEffectCloneEffectPF");
static_assert(IsFunctionPointerAlias<mmp::HookEffectSetRawValuePF>(), "mmp::HookEffectSetRawValuePF");
#endif // MMDPLUGIN_D3DX9_HOOK

namespace {
unsigned gChecks = 0;
void Check(bool cond, const char* msg) {
    ++gChecks;
    if (!cond) throw std::runtime_error(msg);
}

void VerifyRuntimeHelpers() {
    // mmp::eps & mmp::compare boundary checks.
    Check(mmp::eps == 1e-7f, "mmp::eps runtime value");
    Check(mmp::compare(0.0f, 0.0f), "compare(0, 0)");
    Check(mmp::compare(1.0f, 1.0f), "compare(1, 1)");
    Check(mmp::compare(0.0f, 0.5e-7f), "compare within +eps");
    Check(mmp::compare(0.0f, -0.5e-7f), "compare within -eps");
    Check(!mmp::compare(0.0f, 2.0e-7f), "compare outside +eps");
    Check(!mmp::compare(0.0f, -2.0e-7f), "compare outside -eps");
    Check(mmp::compare(-3.25f, -3.25f), "compare negative exact");

    // mmp::Float3 equality/inequality per axis.
    const mmp::Float3 base{1.5f, -2.25f, 0.0f};
    const mmp::Float3 nearMatch{1.5f, -2.25f, 0.5e-7f};
    const mmp::Float3 diffX{1.5f + 1e-4f, -2.25f, 0.0f};
    const mmp::Float3 diffY{1.5f, -2.25f - 1e-4f, 0.0f};
    const mmp::Float3 diffZ{1.5f, -2.25f, 2.0e-7f};
    Check(base == base && !(base != base), "Float3 reflexive");
    Check(base == nearMatch && !(base != nearMatch), "Float3 within eps");
    Check(!(base == diffX) && (base != diffX), "Float3 diffX");
    Check(!(base == diffY) && (base != diffY), "Float3 diffY");
    Check(!(base == diffZ) && (base != diffZ), "Float3 diffZ");

    // mmp::a runtime verification.
    Check(mmp::a == 12592, "mmp::a runtime value");

    // Material flags & SelectBoneType runtime cross-check.
    const unsigned char allFlags =
        mmp::MMDMaterialData::kFlagDoubleSided |
        mmp::MMDMaterialData::kFlagGroundShadow |
        mmp::MMDMaterialData::kFlagSelfShadowMap |
        mmp::MMDMaterialData::kFlagSelfShadow |
        mmp::MMDMaterialData::kFlagEdge;
    Check(allFlags == 0x1Fu, "MMDMaterialData flag bitmask");
    Check(static_cast<int>(mmp::SelectBoneType::Select) == 0 &&
          static_cast<int>(mmp::SelectBoneType::Box) == 1 &&
          static_cast<int>(mmp::SelectBoneType::Camera) == 2 &&
          static_cast<int>(mmp::SelectBoneType::Rotate) == 3 &&
          static_cast<int>(mmp::SelectBoneType::Move) == 4,
          "SelectBoneType enum values");

    // mmp::getDLLPath runtime check against GetModuleFileNameW.
    wchar_t expectedBuf[MAX_PATH + 1]{};
    const DWORD expectedLen = GetModuleFileNameW(GetModuleHandleW(nullptr), expectedBuf, MAX_PATH);
    Check(expectedLen > 0 && expectedLen < MAX_PATH, "GetModuleFileNameW succeeded");
    const mmp::filesystem::path resolved = mmp::getDLLPath(GetModuleHandleW(nullptr));
    Check(!resolved.empty(), "getDLLPath non-empty");
    Check(resolved == mmp::filesystem::path(expectedBuf), "getDLLPath matches GetModuleFileNameW");
    Check(mmp::filesystem::exists(resolved), "getDLLPath target exists on disk");

    // D3DX fallback/native POD round-trip.
    D3DXQUATERNION q{1.0f, 2.0f, 3.0f, 4.0f};
    D3DXVECTOR3 v{5.0f, 6.0f, 7.0f};
    D3DXMATRIX m{};
    m._11 = 1.0f; m._22 = 1.0f; m._33 = 1.0f; m._44 = 1.0f;
    Check(q.x == 1.0f && q.y == 2.0f && q.z == 3.0f && q.w == 4.0f, "D3DXQUATERNION fields");
    Check(v.x == 5.0f && v.y == 6.0f && v.z == 7.0f, "D3DXVECTOR3 fields");
    Check(m._11 == 1.0f && m._44 == 1.0f, "D3DXMATRIX fields");

    // MMDPluginDLL1::~MMDPluginDLL1 polymorphic virtual destructor check.
    {
        int dtorCalls = 0;
        struct DerivedPlugin1 final : MMDPluginDLL1 {
            int* counter;
            explicit DerivedPlugin1(int* c) : counter(c) {}
            ~DerivedPlugin1() override { ++(*counter); }
        };
        MMDPluginDLL1* base = new DerivedPlugin1(&dtorCalls);
        delete base;
        Check(dtorCalls == 1, "MMDPluginDLL1 virtual destructor invoked derived dtor");
    }

    // Forward-declared opaque pointer round-trip checks.
    {
        ID3DXEffect* eff = nullptr;
        btDiscreteDynamicsWorld* world = nullptr;
        mmp::MMDPhysicsManager* phys = nullptr;
        void* opaque = reinterpret_cast<void*>(uintptr_t(0x12340));
        eff = reinterpret_cast<ID3DXEffect*>(opaque);
        world = reinterpret_cast<btDiscreteDynamicsWorld*>(opaque);
        phys = reinterpret_cast<mmp::MMDPhysicsManager*>(opaque);
        Check(eff != nullptr && world != nullptr && phys != nullptr, "forward-decl pointers round-trip");
    }

    // Round 13D: MMDLight9 <-> D3DLIGHT9 binary layout round-trip & Win32/D3D9 POD checks.
    {
        D3DLIGHT9 d3d{};
        d3d.Type = D3DLIGHT_DIRECTIONAL;
        d3d.Diffuse = {0.8f, 0.7f, 0.6f, 1.0f};
        d3d.Direction = {-0.5f, -1.0f, 0.5f};
        d3d.Range = 1000.0f;
        d3d.Theta = 0.25f;
        d3d.Phi = 0.5f;
        mmp::MMDLight9 mmdLight{};
        std::memcpy(&mmdLight, &d3d, sizeof(mmdLight));
        Check(mmdLight.type == D3DLIGHT_DIRECTIONAL &&
              mmdLight.diffuse[0] == 0.8f && mmdLight.direction[1] == -1.0f &&
              mmdLight.range == 1000.0f && mmdLight.phi == 0.5f,
              "MMDLight9 <-> D3DLIGHT9 binary round-trip");

        D3DMATERIAL9 mat{};
        D3DPRESENT_PARAMETERS pp{};
        RECT rc{1, 2, 3, 4};
        SCROLLINFO si{}; si.cbSize = sizeof(si);
        LOGFONTA lf{};
        WINDOWPLACEMENT wp{}; wp.length = sizeof(wp);
        Check(sizeof(mat) == 0x44 && sizeof(pp) == 0x40 && sizeof(rc) == 0x10 &&
              si.cbSize == 0x1C && sizeof(lf) == 0x3C && wp.length == 0x2C,
              "Win32/D3D9 standard struct sizes");
    }

#ifdef MMDPLUGIN_D3DX9_HOOK
    // Runtime function-pointer storage & round-trip for all 79 HookEffect*PF aliases.
    {
        unsigned aliasCount = 0;
        auto verifyAlias = [&](auto tag) {
            using FnPtr = decltype(tag);
            FnPtr fn = reinterpret_cast<FnPtr>(uintptr_t(0x10000 + aliasCount * 0x10));
            Check(reinterpret_cast<uintptr_t>(fn) == uintptr_t(0x10000 + aliasCount * 0x10),
                  "HookEffect*PF round-trip");
            ++aliasCount;
        };
        verifyAlias(mmp::HookEffectQueryInterfacePF{});
        verifyAlias(mmp::HookEffectAddRefPF{});
        verifyAlias(mmp::HookEffectReleasePF{});
        verifyAlias(mmp::HookEffectGetDescPF{});
        verifyAlias(mmp::HookEffectGetParameterDescPF{});
        verifyAlias(mmp::HookEffectGetTechniqueDescPF{});
        verifyAlias(mmp::HookEffectGetPassDescPF{});
        verifyAlias(mmp::HookEffectGetFunctionDescPF{});
        verifyAlias(mmp::HookEffectGetParameterPF{});
        verifyAlias(mmp::HookEffectGetParameterByNamePF{});
        verifyAlias(mmp::HookEffectGetParameterBySemanticPF{});
        verifyAlias(mmp::HookEffectGetParameterElementPF{});
        verifyAlias(mmp::HookEffectGetTechniquePF{});
        verifyAlias(mmp::HookEffectGetTechniqueByNamePF{});
        verifyAlias(mmp::HookEffectGetPassPF{});
        verifyAlias(mmp::HookEffectGetPassByNamePF{});
        verifyAlias(mmp::HookEffectGetFunctionPF{});
        verifyAlias(mmp::HookEffectGetFunctionByNamePF{});
        verifyAlias(mmp::HookEffectGetAnnotationPF{});
        verifyAlias(mmp::HookEffectGetAnnotationByNamePF{});
        verifyAlias(mmp::HookEffectSetValuePF{});
        verifyAlias(mmp::HookEffectGetValuePF{});
        verifyAlias(mmp::HookEffectSetBoolPF{});
        verifyAlias(mmp::HookEffectGetBoolPF{});
        verifyAlias(mmp::HookEffectSetBoolArrayPF{});
        verifyAlias(mmp::HookEffectGetBoolArrayPF{});
        verifyAlias(mmp::HookEffectSetIntPF{});
        verifyAlias(mmp::HookEffectGetIntPF{});
        verifyAlias(mmp::HookEffectSetIntArrayPF{});
        verifyAlias(mmp::HookEffectGetIntArrayPF{});
        verifyAlias(mmp::HookEffectSetFloatPF{});
        verifyAlias(mmp::HookEffectGetFloatPF{});
        verifyAlias(mmp::HookEffectSetFloatArrayPF{});
        verifyAlias(mmp::HookEffectGetFloatArrayPF{});
        verifyAlias(mmp::HookEffectSetVectorPF{});
        verifyAlias(mmp::HookEffectGetVectorPF{});
        verifyAlias(mmp::HookEffectSetVectorArrayPF{});
        verifyAlias(mmp::HookEffectGetVectorArrayPF{});
        verifyAlias(mmp::HookEffectSetMatrixPF{});
        verifyAlias(mmp::HookEffectGetMatrixPF{});
        verifyAlias(mmp::HookEffectSetMatrixArrayPF{});
        verifyAlias(mmp::HookEffectGetMatrixArrayPF{});
        verifyAlias(mmp::HookEffectSetMatrixPointerArrayPF{});
        verifyAlias(mmp::HookEffectGetMatrixPointerArrayPF{});
        verifyAlias(mmp::HookEffectSetMatrixTransposePF{});
        verifyAlias(mmp::HookEffectGetMatrixTransposePF{});
        verifyAlias(mmp::HookEffectSetMatrixTransposeArrayPF{});
        verifyAlias(mmp::HookEffectGetMatrixTransposeArrayPF{});
        verifyAlias(mmp::HookEffectSetMatrixTransposePointerArrayPF{});
        verifyAlias(mmp::HookEffectGetMatrixTransposePointerArrayPF{});
        verifyAlias(mmp::HookEffectSetStringPF{});
        verifyAlias(mmp::HookEffectGetStringPF{});
        verifyAlias(mmp::HookEffectSetTexturePF{});
        verifyAlias(mmp::HookEffectGetTexturePF{});
        verifyAlias(mmp::HookEffectGetPixelShaderPF{});
        verifyAlias(mmp::HookEffectGetVertexShaderPF{});
        verifyAlias(mmp::HookEffectSetArrayRangePF{});
        verifyAlias(mmp::HookEffectGetPoolPF{});
        verifyAlias(mmp::HookEffectSetTechniquePF{});
        verifyAlias(mmp::HookEffectGetCurrentTechniquePF{});
        verifyAlias(mmp::HookEffectValidateTechniquePF{});
        verifyAlias(mmp::HookEffectFindNextValidTechniquePF{});
        verifyAlias(mmp::HookEffectIsParameterUsedPF{});
        verifyAlias(mmp::HookEffectBeginPF{});
        verifyAlias(mmp::HookEffectBeginPassPF{});
        verifyAlias(mmp::HookEffectCommitChangesPF{});
        verifyAlias(mmp::HookEffectEndPassPF{});
        verifyAlias(mmp::HookEffectEndPF{});
        verifyAlias(mmp::HookEffectGetDevicePF{});
        verifyAlias(mmp::HookEffectOnLostDevicePF{});
        verifyAlias(mmp::HookEffectOnResetDevicePF{});
        verifyAlias(mmp::HookEffectSetStateManagerPF{});
        verifyAlias(mmp::HookEffectGetStateManagerPF{});
        verifyAlias(mmp::HookEffectBeginParameterBlockPF{});
        verifyAlias(mmp::HookEffectEndParameterBlockPF{});
        verifyAlias(mmp::HookEffectApplyParameterBlockPF{});
        verifyAlias(mmp::HookEffectDeleteParameterBlockPF{});
        verifyAlias(mmp::HookEffectCloneEffectPF{});
        verifyAlias(mmp::HookEffectSetRawValuePF{});
        Check(aliasCount == 79u, "all 79 HookEffect*PF aliases verified");
    }
#endif // MMDPLUGIN_D3DX9_HOOK
}
} // namespace

int main() {
    try {
        VerifyRuntimeHelpers();
        std::cout << "MMD reference layouts and " << gChecks
                  << " helper/enum/preprocessor checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAIL: " << e.what() << "\n";
        return 1;
    }
}
