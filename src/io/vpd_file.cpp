#include "mikumikustudio/legacy_undo_cursor.hpp"
#include "mikumikustudio/ui_translation.hpp"
#include "mikumikustudio/undo_storage.hpp"
// ===========================================================================
// VA 0x00418750 - SaveVpdFile  (0x2B2 bytes)
// VA 0x00418A10 - LoadVpdFile  (0x95C bytes)
// ===========================================================================
// Both are __thiscall(app, path) on the app block; the port keeps the
// free-function shape used by the file-dialog command layer (g_Block), the
// same convention as LoadVmdFile (src/model/vmd_load.cpp).
//
// SAVE (0x418750): _wfopen(path, L"wt") then a fixed fprintf sequence with
// byte-exact .rdata formats (0x52BBDC..0x52BC6C):
//   "Vocaloid Pose Data file\n\n"
//   "%s.osm;\t\t// <SJIS 親ファイル名>"   arg = model+0x2248 name
//   "%d;\t\t\t\t// <SJIS 総ポーズボーン数>" arg = count of selected bones
//   per selected bone i (ModelRecord selection bitmap/count/BoneRecord table):
//     "Bone%d{%s\n"      running selected index, bone name at record +0
//     pose source pick (0x418860): bone->hasRigidBody != 0 && bone->physicsDisabled == 0 &&
//         physMode(app+0xA0CC4) >= 2  ->  physics pose
//         (+0x188 trans / +0x194 quat), else raw pose
//         (+0x140 trans / +0x14C quat)
//     "  %f,%f,%f;\t\t\t\t// trans x,y,z\n"
//     "  %f,%f,%f,%f;\t\t// Quaternion x,y,z,w\n"
//     "}\n\n"
//   fclose.  (floats are promoted to double by varargs, as in the original)
//
// LOAD (0x418A10): _wfopen_s(&fp, path, L"r"); 3 discarded fgets (header,
// blank, model line); fscanf(fp, "%d;", &count); 2 more discarded fgets
// (count-line comment tail + blank).  UI: EnableWindow(400,true)/
// EnableWindow(401,false) like the VMD loader.  Undo ring at model+0x31B4
// (30 slots of 0x1C at model+0x26EC; slot+0 = type 1 (pose), slot+4 = count,
// slot+16 = new(0x24*count) snapshot {int boneIdx, float3 pos, quat, flag}).
// Per VPD record: fgets(name line), strstr "{", sprintf_s(name),
// strchr(name,'\n')->0, fscanf "  %f,%f,%f;" (trans), fgets (comment tail),
// fscanf "  %f,%f,%f,%f;" (quat), then 3 discarded fgets (comment/}/blank).
// Name matched byte-wise against every model bone; on hit: snapshot the old
// pose into undo, twist-correct type-8 / type-4+0x400 bones exactly like the
// key registrar 0x49D880 (axis = PMX bone->axis / PMD tail-bone rest delta),
// write trans -> bone->trans, quat -> bone->rotQuat, and set both the
// selection and physics-state bytes to 1.
//
// MMS addition: native bone scale in a tail extension (vpd_scale_io.hpp).
// The standard text and the position where the original reader stops are
// untouched - the writer keeps the byte-exact fprintf sequence above and
// appends the extension after it, the loader reads it only after the standard
// segment has been parsed.  A VPD without the tail keeps the stock behavior
// (every bone the pose touches falls back to the default identity scale, so a
// load never inherits the previous pose's residual scale), and a tail that
// fails any of its checks is refused as a whole with a runtime log entry.
// =========================================================================//
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "mikumikustudio/bone_scale.hpp"
#include <Windows.h>

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <utility>
#include <vector>
#include <fcntl.h>
#include <io.h>
#include <share.h>
#include <sys/stat.h>

#include "mikumikustudio/d3dx_dyn.hpp"
#include "mikumikustudio/bone_key_pool.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/globals.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/panel_controls.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/runtime_log.hpp"
#include "mikumikustudio/update_coordinator.hpp"
#include "mikumikustudio/vpd_scale_io.hpp"
#include "mikumikustudio/original_file_encoding.hpp"
#include "mikumikustudio/original_import.hpp"
#include "mikumikustudio/native_edit_history.hpp"
#include "../plugins/native_vpd_import.hpp"

namespace mikumikustudio {
namespace {

// Active model = slot array at this+0x780 indexed by byte this+0x910.
unsigned char* ActiveModel(MMDApp* app) {
    return app->SelectedModel();
}

// ---- byte-exact .rdata strings --------------------------------------------
const char kHdr[] = "Vocaloid Pose Data file\n\n";               // 0x52BC6C
const char kModelFmt[] =                                         // 0x52BC50
    "%s.osm;\t\t// \x90\x65\x83\x74\x83\x40\x83\x43\x83\x8b\x96\xbc\n";
const char kCountFmt[] =                                         // 0x52BC30
    "%d;\t\t\t\t// \x91\x8d\x83\x7c\x81\x5b\x83\x59\x83\x7b\x81\x5b\x83"
    "\x93\x90\x94\n\n";
const char kBoneFmt[] = "Bone%d{%s\n";                           // 0x52BC24
const char kTransFmt[] =                                         // 0x52BC04
    "  %f,%f,%f;\t\t\t\t// trans x,y,z\n";
const char kQuatFmt[] =                                          // 0x52BBDC
    "  %f,%f,%f,%f;\t\t// Quaternion x,y,z,w\n";
const char kCloseFmt[] = "}\n\n";                                // 0x52BBD8
const wchar_t kModeWrite[] = L"wt";                              // 0x52BC88
const wchar_t kModeRead[] = L"r";                                // 0x52BCB4
const char kCountScan[] = "%d;";                                 // 0x52BCB0
const char kBrace[] = "{";                                       // 0x52BCAC
const char kTransScan[] = "  %f,%f,%f;";                         // 0x52BCA0
const char kQuatScan[] = "  %f,%f,%f,%f;";                       // 0x52BC90

}  // namespace

// ---- VA 0x00418750 --------------------------------------------------------
void SaveVpdFile(const wchar_t* path) {
    MMDApp* app = g_Block;
    if (app == nullptr) return;
    unsigned char* const model = ActiveModel(app);
    if (model == nullptr) return;

    mdl::ModelRecord& modelRecord = *mdl::Mdl(model);
    FILE* fp = nullptr;
    if (_wfopen_s(&fp, path, kModeWrite) != 0 || fp == nullptr) return;

    std::fprintf(fp, "%s", kHdr);
    std::fprintf(fp, kModelFmt, modelRecord.name);

    const int boneCnt = modelRecord.boneCount;
    unsigned char* const selBits = modelRecord.boneSelection;
    int selected = 0;
    for (int i = 0; i < boneCnt; ++i)
        if (selBits[i] != 0) ++selected;
    std::fprintf(fp, kCountFmt, selected);

    mikumikustudio::mdl::BoneRecord* const bones = mikumikustudio::mdl::Bones(model);
    const int physMode = app->PlaybackPhysicsMode();
    // MMS addition: the pose scales of the exported bones ride in the tail
    // extension (vpd_scale_io.hpp).  One entry per selected bone whose pose
    // scale is a real, non-identity matrix; the identity scale is the default
    // every loaded bone falls back to anyway.
    std::vector<vpd_scale_io::Entry> scaleEntries;
    int running = 0;
    for (int i = 0; i < boneCnt; ++i) {
        if (selBits[i] == 0) continue;
        mikumikustudio::mdl::BoneRecord* const bone = bones + i;
        std::fprintf(fp, kBoneFmt, running, bone->name);
        ++running;
        // 0x418860: physics-pose source only for flagged bones with the
        // physics mode >= 2; raw kinematic pose otherwise.
        const float* trans;
        const float* quat;
        if (bone->hasRigidBody != 0 && bone->physicsDisabled == 0 && physMode >= 2) {
            trans = bone->ikBackup;
            quat = bone->ikBackup + 3;
        } else {
            trans = bone->trans;
            quat = bone->rotQuat;
        }
        std::fprintf(fp, kTransFmt, trans[0], trans[1], trans[2]);
        std::fprintf(fp, kQuatFmt, quat[0], quat[1], quat[2], quat[3]);
        std::fprintf(fp, "%s", kCloseFmt);

        const bone_scale::Matrix scale = bone_scale::Pose(model, i);
        if (bone_scale::Valid(scale) && !bone_scale::Identity(scale)) {
            vpd_scale_io::Entry entry;
            entry.bone = i;
            std::memcpy(entry.name.data(), bone->name, entry.name.size());
            entry.scale = scale;
            scaleEntries.push_back(entry);
        }
    }
    std::fclose(fp);
    // The standard text above is complete and unchanged at this point; the
    // extension is appended after it, behind the reader's end position.  With
    // no scale to export no tail is written at all.
    if (vpd_scale_io::AppendTail(path, scaleEntries) == vpd_scale_io::TailSave::Failed)
        runtime_log::Write(
            "bone scale: the VPD scale extension could not be appended to the "
            "pose file; the saved pose carries no scale");
}

// ---- VA 0x00418A10 --------------------------------------------------------
void LoadVpdFile(const wchar_t* path) {
    MMDApp* app = g_Block;
    if (app == nullptr) return;
    if (plugins::TryLoadBoundVpd(app, path)) return;
    unsigned char* const model = ActiveModel(app);
    if (model == nullptr) return;

    FILE* fp = nullptr;
    if (_wfopen_s(&fp, path, kModeRead) != 0 || fp == nullptr) return;
    std::unique_ptr<FILE, decltype(&std::fclose)> file(fp, &std::fclose);


    char line[256], name[256], tail[256];
    std::fgets(line, 0x100, fp);   // "Vocaloid Pose Data file"
    std::fgets(line, 0x100, fp);   // blank
    std::fgets(line, 0x100, fp);   // "<model>.osm;..."
    int count = 0;
    std::fscanf(fp, kCountScan, &count);
    // Deliberate hardening: the original VPD loader (0x418A10) reads this
    // count directly from the file and passes it to operator new, which
    // multiplies it by the 36-byte snapshot record with no range check, so a
    // negative or enormous count leaves bad_alloc uncaught and terminates the
    // process. The port caps the count at the bone key pool's runtime capacity
    // and drops the whole pose when the file's count falls outside that range;
    // the two tails below are still consumed, so the stream position does not
    // change.
    // Defect B3-14.
    if (count < 0 ||
        static_cast<std::size_t>(count) > mdl::BoneKeyCapacity(*mdl::Mdl(model)))
        count = 0;
    std::fgets(tail, 0x100, fp);   // count-line comment tail
    std::fgets(tail, 0x100, fp);   // blank

    mdl::ModelRecord& modelRecord = *mdl::Mdl(model);
    const int boneCnt = modelRecord.boneCount;
    if (boneCnt <= 0 || !modelRecord.boneTable || !modelRecord.boneSelection ||
        !modelRecord.bonePhysicsState) {
        file.reset();
        return;
    }
    // Resolve the final pose before touching the ring. Input rows may miss
    // every target, repeat one target, or match several same-named bones.
    std::vector<mdl::BonePoseSnapshot> poses(static_cast<std::size_t>(boneCnt));
    std::vector<std::uint8_t> touched(static_cast<std::size_t>(boneCnt), 0);
    mikumikustudio::mdl::BoneRecord* const bones = mikumikustudio::mdl::Bones(model);
    unsigned char* const selBits = modelRecord.boneSelection;
    unsigned char* const regBits = modelRecord.bonePhysicsState;
    const bool pmx = modelRecord.physicsMode == 2;              // 0x418FC4
    // The bones the standard segment writes; the scale extension may only
    // land on one of them (vpd_scale_io.hpp, resolution rule 3).
    std::vector<bone_scale::Matrix> scales(static_cast<std::size_t>(boneCnt));

    for (int k = 0; k < count; ++k) {
        float trans[3] = {0, 0, 0};
        float quat[4] = {0, 0, 0, 1.0f};

        std::fgets(line, 0x100, fp);                    // "BoneN{name"
        const char* brace = std::strstr(line, kBrace);
        if (brace == nullptr) continue;                 // original reads on
        sprintf_s(name, 0x100, "%s", brace + 1);
        if (char* nl = strchr(name, 10)) *nl = 0;  // 0x507670 strchr
        if (char* cr = strchr(name, 13)) *cr = 0;

        std::fscanf(fp, kTransScan, &trans[0], &trans[1], &trans[2]);
        std::fgets(tail, 0x100, fp);                    // comment tail
        std::fscanf(fp, kQuatScan, &quat[0], &quat[1], &quat[2], &quat[3]);
        std::fgets(tail, 0x100, fp);                    // "}\n"
        std::fgets(tail, 0x100, fp);                    // "\n"
        std::fgets(tail, 0x100, fp);

        for (int i = 0; i < boneCnt; ++i) {
            mikumikustudio::mdl::BoneRecord* const bone = bones + i;
            if (std::strcmp(name, bone->name) != 0)
                continue;

            // twist correction - same algorithm as registrar 0x49D880
            // (0x418F5C): ((u16@&bone->flags & 0x400) && type==4) || type==8
            const mdl::BoneType btype = bone->type;
            if (btype == mdl::BoneType::FixedAxis ||
                (btype == mdl::BoneType::UnderIk &&
                 (bone->flags & mdl::kBoneFlagFixedAxis) ==
                     mdl::kBoneFlagFixedAxis)) {
                float boneAxis[3] = {0.0f, 0.0f, 0.0f};
                // Deliberate hardening: the original code reads bones[bone->tailBone]
                // with no range check on the tail index (the twist-correction
                // block at 0x418F5C), so a model with a tail bone index
                // outside the bone table reads past the end. This port skips the
                // tail-based correction when the index is out of range; a
                // well-formed model always satisfies 0 <= tailBone < boneCount.
                // Defect B3-15.
                const bool tailOkay =
                    bone->tailBone >= 0 && bone->tailBone < boneCnt;
                if (pmx) {
                    std::memcpy(boneAxis, bone->axis, 12);
                } else if (tailOkay) {
                    const mdl::BoneRecord& tailBone = bones[bone->tailBone];
                    for (int c = 0; c < 3; ++c)
                        boneAxis[c] = tailBone.position[c] - bone->position[c];
                    auto* d3 = &d3dx::Get();
                    if (d3->module != nullptr)
                        d3->vec3Normalize(boneAxis, boneAxis);
                }
                auto* d3 = &d3dx::Get();
                if ((pmx || tailOkay) && d3->quatToAxisAngle != nullptr) {
                    float axisOut[3], angle;
                    d3->quatToAxisAngle(quat, axisOut, &angle);
                    if (!_finite(quat[3])) quat[3] = 1.0f;   // w (0x4190C4)
                    float sinHalf;
                    const float ww = quat[3] * quat[3];
                    if (ww <= 1.0f) {
                        sinHalf = sqrtf(1.0f - ww);     // 0x4190FD sqrt
                    } else {
                        quat[3] = 1.0f;
                        sinHalf = 0.0f;
                    }
                    const float dot = boneAxis[0] * axisOut[0] +
                                      boneAxis[1] * axisOut[1] +
                                      boneAxis[2] * axisOut[2];
                    const float nA = sqrtf(boneAxis[0] * boneAxis[0] +
                                           boneAxis[1] * boneAxis[1] +
                                           boneAxis[2] * boneAxis[2]);
                    const float nB = sqrtf(axisOut[0] * axisOut[0] +
                                           axisOut[1] * axisOut[1] +
                                           axisOut[2] * axisOut[2]);
                    const float cosT = dot / (nA * nB);
                    if (cosT < 0.0f) sinHalf = -sinHalf;    // 0x4191E2
                    quat[0] = sinHalf * axisOut[0];
                    quat[1] = sinHalf * axisOut[1];
                    quat[2] = sinHalf * axisOut[2];
                    if (d3->quatNormalize != nullptr)
                        d3->quatNormalize(quat, quat);
                }
            }

            touched[static_cast<std::size_t>(i)] = 1;
            auto& pose = poses[static_cast<std::size_t>(i)];
            pose.boneIndex = i;
            std::memcpy(pose.position, trans, sizeof pose.position);
            std::memcpy(pose.rotation, quat, sizeof pose.rotation);
            // No break: 0x419240's bone loop keeps scanning after a match,
            // so EVERY bone whose name equals the VPD bone gets the pose.
        }
    }
    file.reset();

    // ---- MMS addition: bone scale tail extension (vpd_scale_io.hpp) ------
    // Stage the same default identity scale for every touched bone. Read the
    // tail after the standard segment, using the existing resolution rules;
    // it participates in the final no-op check before any undo/UI mutation.
    vpd_scale_io::Extension extension;
    const vpd_scale_io::TailLoad tailStatus =
        vpd_scale_io::LoadTail(path, count, extension);
    if (tailStatus == vpd_scale_io::TailLoad::Loaded) {
        std::vector<std::array<char, 20>> boneNames(static_cast<std::size_t>(boneCnt));
        for (int i = 0; i < boneCnt; ++i)
            std::memcpy(boneNames[static_cast<std::size_t>(i)].data(),
                        bones[i].name,
                        boneNames[static_cast<std::size_t>(i)].size());
        const std::vector<std::int32_t> targets =
            vpd_scale_io::Resolve(extension.entries, boneNames, touched);
        int applied = 0;
        for (std::size_t e = 0; e < extension.entries.size(); ++e) {
            if (targets[e] < 0) continue;
            scales[static_cast<std::size_t>(targets[e])] = extension.entries[e].scale;
            ++applied;
        }
        if (applied != static_cast<int>(extension.entries.size()))
            runtime_log::Write(
                "bone scale: VPD extension applied %d of %d entries (missing, "
                "ambiguous or out-of-scope bone skipped)",
                applied, static_cast<int>(extension.entries.size()));
    } else if (tailStatus != vpd_scale_io::TailLoad::Absent) {
        runtime_log::Write("bone scale: VPD extension %s",
                           vpd_scale_io::Describe(tailStatus));
    }
    int matched = 0;
    bool changed = false;
    for (int i = 0; i < boneCnt; ++i) {
        if (!touched[static_cast<std::size_t>(i)]) continue;
        ++matched;
        for (int c = 0; c < 3; ++c)
            changed = changed || poses[i].position[c] != bones[i].trans[c];
        for (int c = 0; c < 4; ++c)
            changed = changed || poses[i].rotation[c] != bones[i].rotQuat[c];
        changed = changed || scales[i] != bone_scale::Pose(model, i);
    }
    if (!changed) return; // An unmatched/identical pose must preserve redo.
    const auto release = [](mdl::BonePoseSnapshot* value) { undo_storage::Free(value); };
    std::unique_ptr<mdl::BonePoseSnapshot, decltype(release)> snapshot(
        static_cast<mdl::BonePoseSnapshot*>(undo_storage::Allocate(sizeof(mdl::BonePoseSnapshot) * matched)), release);
    std::memset(snapshot.get(), 0, sizeof(mdl::BonePoseSnapshot) * matched);
    int captured = 0;
    for (int i = 0; i < boneCnt; ++i) if (touched[static_cast<std::size_t>(i)]) {
        auto& before = snapshot.get()[captured++];
        before.boneIndex = i;
        std::memcpy(before.position, bones[i].trans, sizeof before.position);
        std::memcpy(before.rotation, bones[i].rotQuat, sizeof before.rotation);
        before.physicsDisabled = regBits[i];
    }
    const auto nextRing = (modelRecord.undoState[0] + 1) % 30;
    auto sides = bone_scale::PrepareUndoCapture(model, nextRing);
    if (!sides->IsCurrent()) return;
    auto& undo = modelRecord.undoRings[0].slots[nextRing];
    undo_storage::Free(undo.bonePose);
    undo.bonePose = snapshot.release();
    undo.operation = 1;
    undo.dirty = matched;
    sides->Publish();
    modelRecord.undoState[0] = modelRecord.undoState[1] = nextRing;
    modelRecord.undoDirty = 1;
    modelRecord.redoDirty = 0;
    legacy_undo::MarkPublished(modelRecord);
    const HWND hwnd = static_cast<HWND>(app->Hwnd());
    EnableWindow(GetDlgItem(hwnd, panel::kUndoButton), TRUE);
    EnableWindow(GetDlgItem(hwnd, panel::kRedoButton), FALSE);
    for (int i = 0; i < boneCnt; ++i) if (touched[static_cast<std::size_t>(i)]) {
        std::memcpy(bones[i].trans, poses[i].position, sizeof poses[i].position);
        std::memcpy(bones[i].rotQuat, poses[i].rotation, sizeof poses[i].rotation);
        bone_scale::SetPose(model, i, scales[i]);
        selBits[i] = regBits[i] = 1;
    }
    if (hwnd) {
        if (app->Renderer() && app->PanelDC()) {
            PostLanguageSweep(app);
            PostLanguageSweep2(app);
        }
        updates::RequestViewport(app);
    }
}

}  // namespace mikumikustudio
