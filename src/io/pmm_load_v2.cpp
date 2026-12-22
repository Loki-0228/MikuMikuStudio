#include "mikumikustudio/plugin_storage.hpp"
#include "project_open.hpp"
#include "mikumikustudio/key_pool.hpp"
#include "mikumikustudio/mmv4mms.hpp"
#include "mikumikustudio/native_media.hpp"
#include "mikumikustudio/ui_translation.hpp"
#include "mikumikustudio/native_mesh.hpp"
#include "mikumikustudio/draw_order.hpp"
#include "mikumikustudio/model_load_ui.hpp"
#include <optional>
#include <string_view>
#include <unordered_map>
// ===========================================================================
// VA 0x00450000 - LoadSceneV2  (was Sub450000; original: sub_450000,
//                            0x9796 bytes - the v2 (.pmm "0002") loader body)
// ===========================================================================
// Called by the load shell sub_458F80 (0x459106) as sub_450000(app, fd).
// Full body:
//   0x450040  dispose all 100 model slots + scene-state reset run + AVI
//             teardown + header-field reads (phase 1)
//   0x450334  UI clear run: 7 edits 0x1DE..0x1E4 (select-all + replace
//             with ""), uncheck 0x1B8/0x1B9/0x1DD, CheckMenuItem 0xFE,
//             EnableMenuItem 0x120/0x121 grayed
//   0x45044E  9ED9A=0; read slot byte -> app+0x910; read model count;
//             Block = new(count * 0x238) + memset - the per-model record
//             array (0x238-stride: +0 slot, +4 skip flag, +5 name1[0x100],
//             +0x105 name2[0x100], +0x205 bone count, +0x206 bone-match,
//             +0x208 disp count, +0x20C disp translation array,
//             +0x210 disp-match, +0x214 morph count, +0x218 morph
//             translation array, +0x21C morph-match, +0x220 IK count,
//             +0x224 IK remap array, +0x228 rigid count, +0x22C rigid
//             remap array, +0x230 order byte)
//   0x4504BA  per-model loop: read slot; allocate/init ModelRecord,
//             IdentityCtor ctor + memset + ModelInitDefaults(0x4A8DC0);
//             names -> record; path -> ResolveAnsiUserFile(0x407BA0);
//             ModelLoadPMD(0x4BF3E0, a6=0 no-box); failure -> dialog
//             0x32E(JP)/0x32F(EN): 2/4 abort, 1 locate file via
//             GetOpenFileNameW and retry, 3 skip (consume record); a
//             cancelled picker now takes the 3 (skip) path,
//             other proceed; success: read bone count, compare with the
//             PMD (0x26D4), build 264-byte disp/morph name translation
//             arrays (+256 mapped index) and 8-byte IK/rigid remap
//             arrays, structure-difference dialog ring 0x330/0x331
//             (2/5 abort, 4 skip, other re-load), then the full state
//             load into the model (order byte, disp keys with remap,
//             morph keys, IK bools, rigid pairs, physics keys, bone bool
//             table, current-pose dump per disp frame / morph / IK /
//             rigid)
//   0x45413B  free + NULL the four tracks (0x374/0x378/0x37C/0x380) and
//             the 255 accessory objects/tracks (0x9DD70 via 0x4C4700 +
//             0x384)
//   0x454230  UI combo reset run: 436/474/449/450/433 CB_RESETCONTENT +
//             initial entries (EN/JP), model re-population by order byte
//             (0x2D9C), register list per edit mode, CB_SETCURSEL,
//             Sub49C850 (0x454C72)
//   0x454C9A  re-allocate: camera 840000 / light 400000 / selection
//             240000 / self-shadow 360000 + memset; shadow mode byte
//             from the D3D wrapper (0x1D544); default +0x10 float
//             (flt_52A1D8); A0D30=1; A0188=0; gravity defaults on the
//             shadow track (+28=10, +12=9.8f, +20=-1.0f); camera track
//             +76 dword = -1 sweep; 255 accessory tracks 600000 each
//             (+12=1, +16=-1, +52=+56=1.0f, slot null)
//   0x454E07  camera track read (84-byte records, record 0 + sparse
//             frame-prefixed keys) + camera misc W4s + frame UI
//   0x455286  light track read (40-byte records) + light misc W4s +
//             rgb/direction slider UI
//   0x45593E  9E170 byte + 9DA48 dword; CB_RESETCONTENT 0x1D7/0x1DB;
//             accessory-shadow name list; accessory block (0x4B0
//             objects, Sub04B0Init, LoadAccessoryObject 0x4C5F40 with
//             locate-and-retry dialog, name 0x64 + path 0x100 + 60-byte
//             track records with the transparency quirk byte decoded
//             as (b&1) flag + (100 - b/2)/100 scale)
//   0x456617  config block: 0x980/0x97C/0x9E16C dwords, frame edit 417,
//             refresh chain, radio 0x914 switch, checkbox bytes, edit
//             409/410, ClearTimelineAndCurveDCs, wave path (0xD0), AVI path block
//             (0x91C read-before-test), picture block (9E428/9E434..),
//             0x31E/0x31D/0x918 menu checks, 0x9EB84 switch,
//             physics-menu defaults, 0xA0B20 + shadow distance copies
//   0x457713  physics reads + selection track (36-byte records) +
//             self-shadow track (24-byte records) + A0D30/A0188 +
//             model color sweep (SetModelColor) + A0194 + A0430/A0434
//             register re-select (RefillBoneRegisterCombo) + 16 config dwords
//             (0xA0438..0xA0474) + 0xF7/535 + A0478 + 0x11D + optional
//             per-model 0x4CCF0 dword block + _close (0x458112)
//   0x458120  success tail: shadow-mode gate (RefreshSelfShadowPanel), menu 0x117,
//             light direction to the physics scene (vtable[13]),
//             window title, record post-processing (disp remap for the
//             camera/accessory tracks or reference removal for skipped
//             models), key-chain integrity boxes, combo 434
//             population, 0xA0D38 child refresh, frame edit 554,
//             edit-mode repaint, record array free, InvalidateRect,
//             RelayoutSidebarControls, 9EDB5=1, A442C=1, PostViewRefresh
//
// Split: the body is divided into static LoadSceneV2_* segment functions
// along this VA map (each carries its address-range banner); the shared
// frame - window handles, slot arrays, scratch buffers, track pointers -
// lives in PmmV2LoadContext, mirroring sub_450000's single stack frame.
//
// Deviations (docs/ARCHITECTURE.md section 8):
//   * the %s-no-vararg swprintf_s quirk mirrors the save-side deviation
//     (buf passed as its own argument, idempotent).
//   * DialogFunc (0x40FF80) is the localized PMM model dialog (ui_message.cpp);
//     the dialogs only appear on the missing-model / structure-difference
//     paths.
// ===========================================================================
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#if !MMD_ORIGINAL_PROFILE
#include "../plugins/background_identity.hpp"
#include "../plugins/native_picture_gesture.hpp"
#include "mikumikustudio/background_picture_load.hpp"
#endif
#include <commdlg.h>
#include <commctrl.h>
#include <btBulletDynamicsCommon.h>
#include <cmath>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <memory>
#include <new>
#include <cstdlib>
#include <utility>
#include <io.h>

#include "mikumikustudio/text_encoding.hpp"
#include "mikumikustudio/accessory_layout.hpp"
#include "mikumikustudio/d3dx_dyn.hpp"
#include "mikumikustudio/global_key_layout.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "../window/parameter_readout.hpp"
#include "../window/interpolation_settings.hpp"
#include "mikumikustudio/timeline_scroll.hpp"
#include "mikumikustudio/recent_projects.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/scene_ownership.hpp"
#include "mikumikustudio/bone_key_pool.hpp"
#include "mikumikustudio/accessory_import.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/bone_combo.hpp"
#include "mikumikustudio/panel_controls.hpp"
#include "mikumikustudio/ui_language.hpp"
#include "mikumikustudio/ui_message.hpp"

// Shared PMM record readers, the Rd helper and the byte-identical halves of
// the loader string tables live here (see the header comment for the
// v1/v2 parameterization points).
#include "pmm_io_common.hpp"
#include "pmm_identity.hpp"
#include "pmm_input.hpp"
#include "pmm_preflight.hpp"
#include "pmm_accessory_recovery.hpp"
#include "pmm_audio.hpp"
#include "project_relocation_context.hpp"

#pragma comment(lib, "avifil32.lib")

namespace mikumikustudio {

using namespace pmm_io;

namespace {

// flt_52A1D8 (0x3C3851EC = 0.01125f) - the float the original seeds into
// A0D2C/physicsInterval (see the reset run below).  C++17 has no
// std::bit_cast; MSVC's __builtin_bit_cast is accepted in constant
// expressions, so the static_assert pins the literal to the original
// .rdata bit pattern.
constexpr float kPhysicsIntervalDefault = 0.01125f;
static_assert(
    __builtin_bit_cast(std::uint32_t, kPhysicsIntervalDefault) == 0x3C3851ECu,
    "flt_52A1D8 bit-exact");

struct NameMapping {
    char name[256]{};
    std::int32_t mappedIndex = -1;
    std::int32_t frameOffset = 0;
};

struct IndexMapping {
    std::int32_t mappedIndex = -1;
    std::int32_t sourceIndex = -1;
};

struct SelectorStateSnapshot {
    std::uint32_t windowStart = 0;
    std::uint32_t windowEnd = 0;
    std::int32_t linkedModel = -1;
    std::int32_t linkedBone = 0;
};

static_assert(sizeof(NameMapping) == 264, "PMM name mapping size");
static_assert(sizeof(IndexMapping) == 8, "PMM index mapping size");
static_assert(sizeof(SelectorStateSnapshot) == 16,
              "PMM selector state size");

// Name equality for the display-frame and morph translation tables. The
// original compares the serialized name with strcmp; the full profile treats
// the 20-byte PMD fields as bounded identities, including the legacy record
// the old writer produced by crossing into the English field.
template <typename Record>
bool NameMappingMatches(const NameMapping& mapping, const Record& record) {
#if MMD_ORIGINAL_PROFILE
    return strcmp(mapping.name, record.name) == 0;
#else
    return pmm_io::MatchesIdentity(mapping.name, record.name, record.nameEn);
#endif
}

// Per-model reconciliation workspace.  The original source keeps ordinary
// pointers here; treating their Win32 offsets as a permanent byte ABI made
// the x64 build overwrite the counters following each pointer.
struct PmmModelLoadWorkspace {
    std::int32_t modelSlot = 0;
    std::uint8_t skipped = 0;
    char modelName[0x100]{};
    char sourceName[0x100]{};
    std::uint8_t boneGroupCount = 0;
    std::uint8_t boneGroupsMatch = 0;
    std::int32_t displayCount = 0;
    std::uint8_t displaysMatch = 0;
    std::int32_t morphCount = 0;
    std::uint8_t morphsMatch = 0;
    std::int32_t ikCount = 0;
    std::int32_t rigidBodyCount = 0;
    std::int32_t displayOrder = 0;
    std::int32_t previousDisplayOrder = 0;
    NameMapping* boneNameMap = nullptr;
    NameMapping* morphNameMap = nullptr;
    IndexMapping* ikIndexMap = nullptr;
    IndexMapping* rigidIndexMap = nullptr;
};

// AVIFIL32 imports, the Rd helper, the record readers (ReadPmmBoneKey /
// ReadPmmMorphKey / ReadPmmCameraKey / ReadPmmLightKey / ReadPmmSelfShadowKey
// / ReadPmmGravityKey / ReadPmmAccessoryKey) and the skip-path Discard*
// family live in pmm_io_common.hpp, shared with the v1 loader body.

// Porting-era traces under MIKUMIKUSTUDIO_PMM_TRACE_DIR (CMake option
// MIKUMIKUSTUDIO_DIAG, default OFF); the OFF stubs keep the call sites
// valid and inline away to nothing.
#ifdef MIKUMIKUSTUDIO_DIAG
void LogPmmModelAttempt(const char* rawPath, const wchar_t* resolvedPath,
                        D3DRenderer* wrap, void* physics,
                        bool loaded) {
    const char* dir = std::getenv("MIKUMIKUSTUDIO_PMM_TRACE_DIR");
    if (dir == nullptr || dir[0] == '\0')
        return;
    char path[MAX_PATH];
    sprintf_s(path, "%s\\pmm_model_load.log", dir);
    FILE* stream = nullptr;
    if (fopen_s(&stream, path, "ab") != 0 || stream == nullptr)
        return;
    void* device = wrap != nullptr ? wrap->device : nullptr;
    const DWORD attrs = resolvedPath != nullptr && resolvedPath[0] != L'\0'
        ? GetFileAttributesW(resolvedPath) : INVALID_FILE_ATTRIBUTES;
    fprintf(stream,
            "raw=%s\r\nresolved=%ls\r\nattrs=0x%08lX "
            "wrap=%p device=%p physics=%p loaded=%d\r\n",
            rawPath != nullptr ? rawPath : "", resolvedPath != nullptr
                ? resolvedPath : L"", attrs, wrap, device, physics,
            loaded ? 1 : 0);
    fclose(stream);
}

void LogPmmModelStage(int fd, const char* stage, std::int32_t fileCount,
                      std::int32_t modelCount, const void* modelData) {
    const char* dir = std::getenv("MIKUMIKUSTUDIO_PMM_TRACE_DIR");
    if (dir == nullptr || dir[0] == '\0')
        return;
    char path[MAX_PATH];
    sprintf_s(path, "%s\\pmm_model_load.log", dir);
    FILE* stream = nullptr;
    if (fopen_s(&stream, path, "ab") != 0 || stream == nullptr)
        return;
    fprintf(stream, "stage=%s file_pos=%ld file_count=%ld model_count=%ld "
                    "model_data=%p\r\n",
            stage, fd >= 0 ? Tell(fd) : -1L, static_cast<long>(fileCount),
            static_cast<long>(modelCount), modelData);
    fclose(stream);
}

void LogPmmHeapState(int fd, const char* stage) {
    const char* dir = std::getenv("MIKUMIKUSTUDIO_PMM_TRACE_DIR");
    if (dir == nullptr || dir[0] == '\0')
        return;
    char path[MAX_PATH];
    sprintf_s(path, "%s\\pmm_model_load.log", dir);
    FILE* stream = nullptr;
    if (fopen_s(&stream, path, "ab") != 0 || stream == nullptr)
        return;
    const BOOL intact = HeapValidate(GetProcessHeap(), 0, nullptr);
    fprintf(stream, "stage=heap-%s intact=%d file_pos=%ld\r\n", stage,
            intact != FALSE ? 1 : 0, Tell(fd));
    fclose(stream);
}
#else
inline void LogPmmModelAttempt(const char*, const wchar_t*, D3DRenderer*,
                               void*, bool) {}
inline void LogPmmModelStage(int, const char*, std::int32_t, std::int32_t,
                             const void*) {}
inline void LogPmmHeapState(int, const char*) {}
#endif

// ---- UI strings: see pmm_io_common.hpp (the byte-identical wide .rdata
// mirrors, kNon, kJpCannotOpenModel, kJpOpenCaption and kJpChainCapPhys
// moved there). --------------------------------------------------------------
//
// ---- SJIS box texts (byte-exact; VA recorded) ----------------------------
// Wave5-C IDA verdict (x86 original): every text below exists ONCE in
// .rdata - kJpChainCapDisp 0x52D770, kJpChainFmtPhys 0x52D788,
// kJpChainFmtDisp 0x52D848, kJpCannotOpenAcc 0x52DAE0 - and BOTH loader
// bodies reference those single copies (this body at 0x458B54 / 0x458B32 /
// 0x458A22 / 0x455B8C, the v1 body at 0x45E4FC / 0x45E4DA / 0x45E37A /
// 0x45B9B7).  The former v2 variants (以下 for 以降, ブ for プ,
// \x91\xB7=替 for \x91\xD6=換, and a dropped し直 in the display format)
// were transcription errors - those byte sequences exist nowhere in the
// original - and are now byte-identical to the v1 copies.  They stay
// duplicated per-body only while the loader split is in flight; merge
// into pmm_io_common.hpp afterwards.
const char kJpStructFmt[] =                                      // 0x52DBB8
    "\x82\xB1\x82\xCC\x83\x82\x83\x66\x83\x8B\x82\xCC\x8D\x5C\x91\xA2"
    "\x82\xE0\x70\x6D\x6D\x95\xDB\x91\xB6\x8E\x9E\x82\xCC\x22\x25\x73"
    "\x22\x82\xCC\x82\xE0\x82\xCC\x82\xC6\x88\xD9\x82\xC8\x82\xE8"
    "\x82\xDC\x82\xB7";
const char kJpCannotOpenAcc[] =                                  // 0x52DAE0
    "\x83\x41\x83\x4E\x83\x5A\x83\x54\x83\x8A\x83\x74\x83\x40\x83\x43"
    "\x83\x8B\x28\x25\x73\x29\x82\xAA\x8C\xA9\x82\xC2\x82\xA9\x82\xE8"
    "\x82\xDC\x82\xB9\x82\xF1\x0A\x0A\x25\x73\x82\xCC\x8F\xEA\x8F\x8A"
    "\x82\xF0\x8E\x77\x92\xE8\x82\xB5\x82\xC4\x89\xBA\x82\xB3\x82\xA2"
    "\x28\x91\xE3\x91\xD6\x89\xC2\x29";
const char kJpChainCapDisp[] =                                   // 0x52D770
    "\x83\x5A\x81\x5B\x83\x75\x83\x66\x81\x5B\x83\x5E\x82\xCC\x88\xD9"
    "\x8F\xED";
const char kJpChainFmtPhys[] =                                   // 0x52D788
    "\x22\x25\x73\x22\x83\x82\x83\x66\x83\x8B\x81\x41\x83\x7B\x81\x5B"
    "\x83\x93\x22\x25\x73\x22\x82\xCC\x83\x74\x83\x8C\x81\x5B\x83\x80"
    "\x83\x66\x81\x5B\x83\x5E\x82\xC9\x88\xD9\x8F\xED\x82\xAA\x8C\xA9"
    "\x82\xC2\x82\xA9\x82\xE8\x82\xDC\x82\xB5\x82\xBD\x0A\x0A\x88\xD9"
    "\x8F\xED\x82\xC8\x83\x74\x83\x8C\x81\x5B\x83\x80\x28\x83\x74\x83"
    "\x8C\x81\x5B\x83\x80\x94\xD4\x8D\x86\x25\x64\x88\xC8\x8D\x7E\x29"
    "\x82\xF0\x8D\xED\x8F\x9C\x82\xB5\x82\xDC\x82\xB7\x0A\x25\x64\x83"
    "\x74\x83\x8C\x81\x5B\x83\x80\x88\xC8\x8D\x7E\x82\xCC\x25\x73\x82"
    "\xCC\x83\x82\x81\x5B\x83\x56\x83\x87\x83\x93\x82\xF0\x8D\xC4\x93"
    "\x78\x90\xDD\x92\xE8\x82\xB5\x92\xBC\x82\xB5\x82\xC4\x89\xBA\x82"
    "\xB3\x82\xA2";
const char kJpChainFmtDisp[] =                                   // 0x52D848
    "\x22\x25\x73\x22\x83\x82\x83\x66\x83\x8B\x81\x41\x22\x95\x5C\x8E"
    "\xA6\xA5\x49\x4B\xA5\x8A\x4F\x90\x65\x22\x82\xCC\x83\x74\x83\x8C"
    "\x81\x5B\x83\x80\x83\x66\x81\x5B\x83\x5E\x82\xC9\x88\xD9\x8F\xED"
    "\x82\xAA\x8C\xA9\x82\xC2\x82\xA9\x82\xE8\x82\xDC\x82\xB5\x82\xBD"
    "\x0A\x0A\x88\xD9\x8F\xED\x82\xC8\x22\x95\x5C\x8E\xA6\xA5\x49\x4B"
    "\xA5\x8A\x4F\x90\x65\x22\x83\x74\x83\x8C\x81\x5B\x83\x80\x81\x69"
    "\x83\x74\x83\x8C\x81\x5B\x83\x80\x94\xD4\x8D\x86\x25\x64\x88\xC8"
    "\x8D\x7E\x81\x6A\x82\xF0\x8D\xED\x8F\x9C\x82\xB5\x82\xDC\x82\xB7"
    "\x0A\x90\x5C\x82\xB5\x96\xF3\x82\xA0\x82\xE8\x82\xDC\x82\xB9\x82"
    "\xF1\x82\xAA\x81\x41\x25\x73\x83\x82\x83\x66\x83\x8B\x82\xCC\x25"
    "\x64\x83\x74\x83\x8C\x81\x5B\x83\x80\x88\xC8\x8D\x7E\x82\xCC\x22"
    "\x95\x5C\x8E\xA6\xA5\x49\x4B\x22\x82\xF0\x8D\xC4\x93\x78\x90\xDD"
    "\x92\xE8\x82\xB5\x92\xBC\x82\xB5\x82\xC4\x89\xBA\x82\xB3\x82\xA2";

constexpr std::size_t kGlobalKeyCapacity = mdl::kTimelineKeyCapacity;

}  // namespace

namespace {

// Per-load frame shared by the LoadSceneV2 segment functions: the
// original keeps every one of these in sub_450000's single stack frame;
// the split passes them as one context (the PmmModelLoadWorkspace
// pattern extended).
struct PmmV2LoadContext {
    MMDApp* s;
    const std::filesystem::path projectDirectory;
    project_relocation::Ticket relocation;
    HWND main;
    HINSTANCE hInst;
    PathResolutionWorkspace* paths;
    D3DRenderer* wrap;
    unsigned char** slots;
    mdl::AccessoryRecord** accs;
    mdl::AccessoryKey** accTracks;
    // shared scratch buffers (frame 0x218 / 0x318 / 0x380 / 0xdb8 in the
    // original stack frame)
    char text[0x100];          // name/EM_REPLACESEL scratch
    char mbPath[0x100];        // accessory/background path scratch
    wchar_t widePath[0x100];   // model path
    wchar_t wideTmp[0x100];    // accessory path
    wchar_t wndText[0x100];    // window-title sprintf target
    char lbText[0x100];        // CB_GETLBTEXT buffer
    // the four re-allocated global tracks (0x454C9A segment)
    mdl::CameraKey* cameraKeys = nullptr;
    mdl::LightKey* lightKeys = nullptr;
    mdl::SelfShadowKey* selfShadowKeys = nullptr;
    mdl::GravityKey* gravityKeys = nullptr;
    std::int32_t maxFrame = 0;  // 0x458098 read, success-tail frame edit

    explicit PmmV2LoadContext(MMDApp* app)
        : s(app),
          projectDirectory(std::filesystem::path(project_relocation::LoadScope::ProjectPath(*app)).parent_path()),
          main(reinterpret_cast<HWND>(app->Hwnd())),
          hInst(static_cast<HINSTANCE>(app->HInstance())),
          paths(&app->PathWorkspace()),
          wrap(app->Renderer()),
          slots(app->ModelSlots()),
          accs(app->AccessorySlots()),
          accTracks(app->AccessoryKeyTracks()) {}
};

// common abort: close + free record arrays + free Block + 44E540 +
// 443300 (0x45426C / 0x45446A / 0x4542F4 -> 0x454305); the split-out
// twin of the abortLoad lambda the inline body carried.
static void FreeRecordArrays(PmmModelLoadWorkspace* workspaces,
                             unsigned char modelCount) {
    for (unsigned char i = 0; i < modelCount; ++i) {
        PmmModelLoadWorkspace& workspace = workspaces[i];
        free(workspace.boneNameMap);
        free(workspace.morphNameMap);
        free(workspace.ikIndexMap);
        free(workspace.rigidIndexMap);
        workspace.boneNameMap = nullptr;
        workspace.morphNameMap = nullptr;
        workspace.ikIndexMap = nullptr;
        workspace.rigidIndexMap = nullptr;
    }
}

class ModelWorkspaceOwner final {
    PmmModelLoadWorkspace* entries_;
    unsigned char count_;
public:
    explicit ModelWorkspaceOwner(unsigned char count)
        : entries_(new PmmModelLoadWorkspace[count]), count_(count) {}
    ~ModelWorkspaceOwner() noexcept { Close(); }
    ModelWorkspaceOwner(const ModelWorkspaceOwner&) = delete;
    ModelWorkspaceOwner& operator=(const ModelWorkspaceOwner&) = delete;
    PmmModelLoadWorkspace* Data() const noexcept { return entries_; }
    void Close() noexcept {
        // Abort/reset and success-tail callbacks may throw after the original
        // release point. Consume ownership before either path can reenter.
        auto* entries = std::exchange(entries_, nullptr);
        if (!entries) return;
        FreeRecordArrays(entries, count_);
        delete[] entries;
    }
};

static void AbortV2Load(MMDApp* s, pmm_io::Input& input,
                        ModelWorkspaceOwner& workspaces) {
    project_relocation::LoadScope::FailCurrent(*s);
    input.Close();
    workspaces.Close();
    // Model cancellation uses the same failure recovery as accessory
    // cancellation. Resize only after a successful reset or bounded retry.
    if (ResetAfterLoadFailure(s)) {                         // 0x44E540
        HandleWindowSize(s);                                // 0x443300
        return;
    }
    throw SceneResetRefused{true};
}

// ---- 0x450040..0x45044C: dispose + scene-state reset + menu/checkbox
// reset + AVI teardown + header-field reads + UI clear run -------------
static void LoadSceneV2_DisposeAndHeader(PmmV2LoadContext& ctx, int fd) {
    auto* const s = ctx.s;
    HWND const main = ctx.main;
    char* const text = ctx.text;
    ReleaseSceneModels(*s);                                      // 0x450040

    // ---- scene-state reset run (0x450093..0x450121) ----------------------
    s->state.accessoryRenderSplitOrder = 0;
    s->SelectGlobalTimelineTrack(GlobalTimelineTrack::Camera);
    s->state.mainModelComboSelection = 0;
    s->state.cameraParentModel = -1;
    s->state.cameraParentBone = 0;
    s->state.cameraAttachmentBasis[12] = 0.0f;                   // 0xA0468
    s->state.cameraAttachmentBasis[11] = 0.0f;                   // 0xA0464
    s->state.cameraAttachmentBasis[9] = 0.0f;                    // 0xA045C
    s->state.cameraAttachmentBasis[8] = 0.0f;                    // 0xA0458
    s->state.cameraAttachmentBasis[7] = 0.0f;                    // 0xA0454
    s->state.cameraAttachmentBasis[6] = 0.0f;                    // 0xA0450
    s->state.cameraAttachmentBasis[4] = 0.0f;                    // 0xA0448
    s->state.cameraAttachmentBasis[3] = 0.0f;                    // 0xA0444
    s->state.cameraAttachmentBasis[2] = 0.0f;                    // 0xA0440
    s->state.cameraAttachmentBasis[1] = 0.0f;                    // 0xA043C
    s->state.cameraAttachmentBasis[15] = 1.0f;                   // 0xA0474
    s->state.cameraAttachmentBasis[10] = 1.0f;                    // 0xA0460
    s->state.cameraAttachmentBasis[5] = 1.0f;                // 0xA044C
    s->state.cameraAttachmentBasis[0] = 1.0f;                   // 0xA0438
    s->state.followCameraEnabled = 0;               // 0x9ED98

    // ---- menu/checkbox reset (0x4500C4..0x45015B) ------------------------
    CheckMenuItem(GetMenu(main), 0xF7, 0);
    SendMessageA(GetDlgItem(main, panel::kFollowCameraCheckbox), BM_SETCHECK, 0, 0);

    s->state.selfShadowMode = 0;                // 0x450161
    s->state.physicsInterval = kPhysicsIntervalDefault;     // flt_52A1D8

    // ---- AVI teardown trio (0x45016D..0x4501B5) --------------------------
    media::ReleaseVideo(s);
    if (s->AviFrameReader() != nullptr) {
        AVIStreamGetFrameClose(s->AviFrameReader());
        s->AviFrameReader() = nullptr;
    }
    if (s->AviStream() != nullptr) {
        AVIStreamRelease(s->AviStream());
        s->AviStream() = nullptr;
    }
    if (s->AviFile() != nullptr) {
        AVIFileRelease(s->AviFile());
        s->AviFile() = nullptr;
    }

    // swprintf_s(9E1EC, 0x100, L"%s") with no vararg in the original.
    {
        wchar_t* const aviPath = s->AviBackgroundPath();
        swprintf_s(aviPath, 0x100, L"%s", aviPath);
    }

    if (s->AviBackgroundTexture() != nullptr) {                  // 0x4501F0
        s->AviBackgroundTexture()->Release();
        s->AviBackgroundTexture() = nullptr;
    }

    // ---- header-field reads (0x450208..0x450331) -------------------------
    Rd(fd, &s->state.renderW, 4);      // A08D4
    Rd(fd, &s->state.renderH, 4);      // A08D8
    {
        std::int32_t editFlag = 0;
        Rd(fd, &editFlag, 4);
        if (s->state.floatingWindow == 0)
            s->state.sidebarWidth = editFlag;   // A06C8
        else
            s->state.separateWindowSidebarWidth = editFlag;   // A0D3C
    }
    Rd(fd, &s->state.cameraFov, 4);        // fov
    for (int f = 0; f < 7; ++f) {
        unsigned char b = 0;
        Rd(fd, &b, 1);
        s->state.optflag[f] = (b == 1) ? 1 : 0;      // 0x2F8..2FE
    }
strcpy_s(text, 0x100, "");                                  // 0x450331

    // ---- UI clear run (0x450334..0x45044C) -------------------------------
    for (int id = 478; id <= 484; ++id) {                       // 0x450340
        HWND item = GetDlgItem(main, id);
        const int len = GetWindowTextLengthA(item);
        SendMessageA(GetDlgItem(main, id), EM_SETSEL, 0, len);
        SendMessageA(GetDlgItem(main, id), EM_REPLACESEL, 0,
                     reinterpret_cast<LPARAM>(text));
    }
    SendMessageA(GetDlgItem(main, panel::kShadowCheckbox), BM_SETCHECK, 0, 0);     // 0x4503BF
    SendMessageA(GetDlgItem(main, panel::kAddBlendCheckbox), BM_SETCHECK, 0, 0);     // 0x4503DD
    SendMessageA(GetDlgItem(main, panel::kAccessoryAddBlendCheckbox), BM_SETCHECK, 0, 0);     // 0x4503FB
    CheckMenuItem(GetMenu(main), 0xFE, 0);                      // 0x450418
    EnableMenuItem(GetMenu(main), 0x120, 1);                    // 0x450435
    EnableMenuItem(GetMenu(main), 0x121, 1);                    // 0x45044C
}


// ---- 0x450947..0x4511E7: skip-path stream consumption (the r==4
// variant starts at 0x452363 with the counts/names already consumed) ---
static std::int32_t ReadV2Nonnegative(int fd) {
    std::int32_t value = 0;
    Rd(fd, &value, sizeof value);
    if (value < 0) throw std::runtime_error("Negative PMM record count or index");
    return value;
}

static void CheckV2KeySlot(int fd) {
    // A sparse slot needs a pool with at least slot + 1 elements.
    if (ReadV2Nonnegative(fd) == INT_MAX) throw std::runtime_error("Invalid PMM key slot");
}

static void LoadSceneV2_SkipRecordConsumption(
    int fd, PmmModelLoadWorkspace& workspace, char* text, bool skipFrom4) {
                // ---- skip consumption (0x450947..0x4511E7; the r==4
                // variant starts at 0x452363 with the counts/names and
                // the &workspace.displayOrder byte already consumed) ----------------------
                if (!skipFrom4) {
                workspace.displayCount = ReadV2Nonnegative(fd);                         // 0x450951
                for (std::int32_t i = 0; i < workspace.displayCount; ++i) {
                    unsigned char len = 0;
                    Rd(fd, &len, 1);
                    pmm_io::ReadText(fd, text, len, 20);
                }
                workspace.morphCount = ReadV2Nonnegative(fd);                         // 0x4509B1
                for (std::int32_t i = 0; i < workspace.morphCount; ++i) {
                    unsigned char len = 0;
                    Rd(fd, &len, 1);
                    pmm_io::ReadText(fd, text, len, 20);
                }
                workspace.ikCount = ReadV2Nonnegative(fd);                         // 0x450A11
                for (std::int32_t i = 0; i < workspace.ikCount; ++i) {
                    std::int32_t v = 0;
                    Rd(fd, &v, 4);
                }
                workspace.rigidBodyCount = ReadV2Nonnegative(fd);                         // 0x450A5D
                for (std::int32_t i = 0; i < workspace.rigidBodyCount; ++i) {
                    std::int32_t v = 0;
                    Rd(fd, &v, 4);
                }
                Rd(fd, &workspace.displayOrder, 1);                         // 0x450AA3
                } else {
                    unsigned char discarded = 0;
                    Rd(fd, &discarded, 1);                       // 0x452363
                }
                {
                    unsigned char b = 0;
                    std::int32_t v = 0;
                    Rd(fd, &b, 1);                              // 0x450AB0
                    Rd(fd, &v, 4);                              // 0x450ABD
                    for (int i = 0; i < 4; ++i) Rd(fd, &v, 4);
                    Rd(fd, &b, 1);                              // 0x450AEF
                    for (int i = 0; i < workspace.boneGroupCount; ++i) Rd(fd, &b, 1);
                    Rd(fd, &v, 4);                              // 0x450B2F
                    Rd(fd, &v, 4);
                }
                for (std::int32_t i = 0; i < workspace.displayCount; ++i) {
                    DiscardPmmBoneKey(fd);
                }
                {
                    std::int32_t cnt = 0;
                    cnt = ReadV2Nonnegative(fd);                            // 0x450C6A
                    for (std::int32_t i = 0; i < cnt; ++i) {
                        std::int32_t sourceIndex;
                        Rd(fd, &sourceIndex, sizeof sourceIndex); // reconciliation can discard negative bone slots
                        DiscardPmmBoneKey(fd);
                    }
                }
                for (std::int32_t i = 0; i < workspace.morphCount; ++i) {
                    DiscardPmmMorphKey(fd);
                }
                {
                    std::int32_t cnt = 0;
                    cnt = ReadV2Nonnegative(fd);                            // 0x450E02
                    for (std::int32_t i = 0; i < cnt; ++i) {
                        std::int32_t sourceIndex;
                        Rd(fd, &sourceIndex, sizeof sourceIndex);
                        DiscardPmmMorphKey(fd);
                    }
                }
                {
                    std::int32_t cnt = 0;
                    // Consume the dense display key exactly once. The shared
                    // reader includes its header, IK flags and parent states.
                    // Reading those separately here shifts every later model.
                    DiscardPmmDisplayKey(fd, workspace.ikCount,
                                         workspace.rigidBodyCount);
                    cnt = ReadV2Nonnegative(fd);                            // 0x450F50
                    for (std::int32_t i = 0; i < cnt; ++i) {
                        CheckV2KeySlot(fd);
                        DiscardPmmDisplayKey(fd, workspace.ikCount,
                                             workspace.rigidBodyCount);
                    }
                }
                for (std::int32_t i = 0; i < workspace.displayCount; ++i) {
                    std::int32_t v = 0;
                    unsigned char b = 0;
                    for (int k = 0; k < 7; ++k) Rd(fd, &v, 4);
                    Rd(fd, &b, 1); Rd(fd, &b, 1); Rd(fd, &b, 1);
                }
                for (std::int32_t i = 0; i < workspace.morphCount; ++i) {
                    std::int32_t v = 0;
                    Rd(fd, &v, 4);                              // 0x45110D
                }
                for (std::int32_t i = 0; i < workspace.ikCount; ++i) {
                    unsigned char b = 0;
                    Rd(fd, &b, 1);                              // 0x45113F
                }
                for (std::int32_t i = 0; i < workspace.rigidBodyCount; ++i) {
                    std::int32_t v = 0;
                    Rd(fd, &v, 4); Rd(fd, &v, 4);
                    Rd(fd, &v, 4); Rd(fd, &v, 4);               // 0x451168
                }
                {
                    unsigned char b = 0;
                    std::int32_t v = 0;
                    Rd(fd, &b, 1);                              // 0x4511AE
                    Rd(fd, &v, 4);                              // 0x4511BB
                    Rd(fd, &b, 1);                              // 0x4511C8
                    // The last byte of the record is the display order the
                    // save writes from comboSelIndex2 (0x41C981).  The original
                    // reads it straight into the workspace field at +0x24c
                    // (0x14007A273), the field the skipped-model sweep below
                    // compares comboSelIndex2 against; draining it into a
                    // scratch local left previousDisplayOrder at 0, which
                    // reduced that comparison to "greater than zero".  The byte
                    // count and the stream position are unchanged.
                    // Defect B3-28.
                    unsigned char displayOrder = 0;
                    Rd(fd, &displayOrder, 1);                    // 0x4511DB
                    workspace.previousDisplayOrder = displayOrder;
                }
}


// ---- 0x452A77..0x45410A: full state load into a (re)loaded model ----
static void LoadSceneV2_ModelStateLoad(PmmV2LoadContext& ctx, int fd,
                                     unsigned char* model,
                                     PmmModelLoadWorkspace& workspace,
                                     unsigned char modelIdx,
                                     unsigned char modelCount) {
    auto* const s = ctx.s;
    HWND const main = ctx.main;
                // ---- state load into the model (LABEL_275, 0x452A77..) ---
                LogPmmModelStage(fd, "state-load", 0, 0, model);
                mdl::ModelRecord* modelRecord = mdl::Mdl(model);
                NameMapping* const boneMappings =
                    workspace.boneNameMap;
                NameMapping* const morphMappings =
                    workspace.morphNameMap;
                IndexMapping* const ikMappings =
                    workspace.ikIndexMap;
                IndexMapping* const rigidMappings =
                    workspace.rigidIndexMap;
                Rd(fd, &modelRecord->comboSelIndex,
                   sizeof modelRecord->comboSelIndex);          // 0x452A77
                modelRecord->comboSelIndex2 = modelRecord->comboSelIndex;
                s->state.cameraParentBone =
                    modelRecord->comboSelIndex;
                {
                    unsigned char b = 0;
                    Rd(fd, &b, 1);                              // 0x452ACB
                    modelRecord->loadComplete = (b == 1) ? 1 : 0;
                }
                Rd(fd, &modelRecord->selectedBone,
                   sizeof modelRecord->selectedBone);           // 0x452B18
                if (modelRecord->selectedBone >= 0) {
                    // Deliberately hardened: the original code checks only the sign
                    // (js at 0x14007BC43), then scales the index by 0x108
                    // to index into the 264-byte mapping table (0x14007BC50), with no
                    // upper bound. The port reads the mapping only when the
                    // index lies within the table and otherwise drops the value.
                    // Defect B3-06.
                    const std::int32_t m =
                        modelRecord->selectedBone < workspace.displayCount
                            ? boneMappings[modelRecord->selectedBone]
                                  .mappedIndex
                            : -1;
                    modelRecord->selectedBone = m >= 0 ? m : -1;
                }
                LogPmmModelStage(fd, "selected-display",
                                 modelRecord->selectedBone,
                                 workspace.displayCount,
                                 workspace.boneNameMap);
                for (std::int32_t& selectedMorph :
                     mdl::Mdl(model)->selectedMorphs) {
                    std::int32_t v = 0;
                    Rd(fd, &v, 4);                              // 0x452B6F
                    if (workspace.morphsMatch != 0) selectedMorph = v;
                }
                {
                    unsigned char b = 0;
                    Rd(fd, &b, 1);                              // 0x452BAD
                    LogPmmModelStage(fd, "bone-flags", workspace.boneGroupCount,
                                     workspace.boneGroupsMatch,
                                     mdl::DisplayGroups(model));
                    if (workspace.boneGroupsMatch != 0) {
                        for (int i = 0; i < workspace.boneGroupCount; ++i) {
                            Rd(fd, &b, 1);                      // 0x452BD9
                            mdl::DisplayGroups(model)[i].flags =
                                (b == 1) ? 1 : 0;
                        }
                    } else {
                        for (int i = 0; i < workspace.boneGroupCount; ++i) Rd(fd, &b, 1);
                    }
                }
                Rd(fd, &modelRecord->boneListPos,
                   sizeof modelRecord->boneListPos);            // 0x452C77
                Rd(fd, &modelRecord->maxFrame,
                   sizeof modelRecord->maxFrame);               // 0x452C92
                LogPmmModelStage(fd, "display-keys",
                                 modelRecord->boneListPos,
                                 modelRecord->maxFrame,
                                 modelRecord->boneKeys);
                // dense display-frame keys with remap (0x452C97..0x453086)
                const std::int32_t extraDisp =
                    static_cast<std::int32_t>(modelRecord->boneCount) -
                    workspace.displayCount;
                for (std::int32_t i = 0; i < workspace.displayCount; ++i) {
                    mdl::BoneKey* keys = mdl::BoneKeys(model);
                    NameMapping& mapping = boneMappings[i];
                    LogPmmModelStage(fd, "display-key-item", i,
                                     workspace.displaysMatch, &keys[i]);
                    if (workspace.displaysMatch != 0) {
                        ReadPmmBoneKey<PmmStream::V2>(fd, keys[i]);
                    } else {
                        const std::int32_t m = mapping.mappedIndex;
                        if (m < 0) {
                            mdl::BoneKey discardedKey{};
                            ReadPmmBoneKey<PmmStream::V2>(fd, discardedKey);
                            mapping.frameOffset =
                                static_cast<std::int32_t>(discardedKey.next);
                            if (mapping.frameOffset != 0)
                                mapping.frameOffset += extraDisp;
                        } else {
                            ReadPmmBoneKey<PmmStream::V2>(fd, keys[m]);
                            if (keys[m].next != 0) keys[m].next += extraDisp;
                        }
                    }
                    LogPmmModelStage(fd, "display-key-done", i,
                                     workspace.displaysMatch, &keys[i]);
                }
                // sparse display-frame keys (0x453087..0x453265)
                {
                    std::int32_t cnt = 0;
                    Rd(fd, &cnt, 4);
                    // This section carries explicit slot indices, so it is the
                    // one load path that can name a slot past the original pool:
                    // the pool grows on demand instead of dropping such a
                    // record.  The capacity is cached and only re-read after a
                    // growth, so the per-record cost stays a comparison.
                    std::size_t boneKeyCapacity =
                        mdl::BoneKeyCapacity(*modelRecord);
                    for (std::int32_t i = 0; i < cnt; ++i) {
                        std::int32_t frame = 0;
                        Rd(fd, &frame, 4);
                        frame += extraDisp;
                        mdl::BoneKey* keys = mdl::BoneKeys(model);
                        // Deliberate hardening: the original converts the sparse
                        // frame number directly into a record address via
                        // `imul ..., 0x3c` (verified at 0x14007C237) and never
                        // checks it against the bone-key pool, so an
                        // out-of-range frame overwrites adjacent model state.
                        // The port refuses a negative frame and, for an index
                        // past the current pool, grows the pool first; when the
                        // pool cannot grow the record is discarded after its
                        // bytes have been read, so the stream position does not
                        // change.
                        // Defect B3-01.
                        if (frame < 0) {
                            DiscardPmmBoneKey(fd);
                            continue;
                        }
                        if (static_cast<std::size_t>(frame) >= boneKeyCapacity) {
                            if (!mdl::BoneKeyPoolEnsure(
                                    *modelRecord,
                                    static_cast<std::uint64_t>(frame) + 1)) {
                                DiscardPmmBoneKey(fd);
                                continue;
                            }
                            keys = mdl::BoneKeys(model);
                            boneKeyCapacity = mdl::BoneKeyCapacity(*modelRecord);
                        }
                        LogPmmModelStage(fd, "sparse-display-item", i,
                                         frame, &keys[frame]);
                        ReadPmmBoneKey<PmmStream::V2>(fd, keys[frame]);
                        if (keys[frame].previous >=
                            static_cast<std::uint32_t>(workspace.displayCount))
                            keys[frame].previous += extraDisp;
                        if (keys[frame].next != 0)
                            keys[frame].next += extraDisp;
                        LogPmmModelStage(fd, "sparse-display-done", i,
                                         frame, &keys[frame]);
                    }
                }
                LogPmmModelStage(fd, "display-section-complete", 0, 0,
                                 mdl::BoneKeys(model));
                // chain-head fixups when the table did not match
                if (workspace.displaysMatch == 0) {                           // 0x45326F
                    mdl::BoneKey* keys = mdl::BoneKeys(model);
                    // Resolved after the sparse loop above, which may have grown
                    // the pool; used as the walk bound for every bone below.
                    const std::size_t boneKeyCapacity =
                        mdl::BoneKeyCapacity(*modelRecord);
                    for (std::int32_t i = 0; i < workspace.displayCount; ++i) {
                        const NameMapping& mapping = boneMappings[i];
                        const std::int32_t m = mapping.mappedIndex;
                        if (m < 0) {
                            // Deliberate hardening: the chain walk follows the
                            // file's next field without any bounds check
                            // (verified at 0x14007C430 and 0x14007C486), so a
                            // corrupted link indexes the bone-key pool past its
                            // end. This port stops the walk at the first
                            // out-of-range index and leaves the stream position
                            // unchanged.
                            // Defect B3-01.
                            for (std::int32_t j = mapping.frameOffset;
                                 j != 0 &&
                                 static_cast<std::size_t>(j) <
                                     boneKeyCapacity;) {
                                const std::int32_t next = keys[j].next;
                                keys[j].frame = 0;
                                keys[j].previous = 0;
                                keys[j].allocated = 0;
                                keys[j].position[0] = keys[j].position[1] =
                                    keys[j].position[2] = 0.0f;
                                keys[j].rotation[0] = keys[j].rotation[1] =
                                    keys[j].rotation[2] = 0.0f;
                                keys[j].rotation[3] = 1.0f;
                                j = next;
                            }
                        } else {
                            // Deliberately hardened: the head link serves as a
                            // bone-key index with no bounds check (verified at
                            // 0x14007C486). The port applies the fixup only if
                            // the index lies within the pool and leaves the stream
                            // position unchanged.
                            // Defect B3-01.
                            const std::uint32_t head = keys[m].next;
                            if (static_cast<std::size_t>(head) < boneKeyCapacity)
                                keys[head].previous = m;
                        }
                    }
                }
                // dense morph keys (0x453427..0x4535B6) + sparse (0x4535C2..)
                const std::int32_t extraMorph =
                    static_cast<std::int32_t>(modelRecord->morphCount) -
                    workspace.morphCount;
                for (std::int32_t i = 0; i < workspace.morphCount; ++i) {
                    mdl::MorphKey* keys = mdl::MorphKeys(model);
                    NameMapping& mapping = morphMappings[i];
                    if (workspace.morphsMatch != 0) {
                        ReadPmmMorphKey(fd, keys[i]);
                    } else {
                        const std::int32_t m = mapping.mappedIndex;
                        if (m < 0) {
                            mdl::MorphKey discardedKey{};
                            ReadPmmMorphKey(fd, discardedKey);
                            mapping.frameOffset =
                                static_cast<std::int32_t>(discardedKey.next);
                            if (mapping.frameOffset != 0)
                                mapping.frameOffset += extraMorph;
                        } else {
                            ReadPmmMorphKey(fd, keys[m]);
                            if (keys[m].next != 0) keys[m].next += extraMorph;
                        }
                    }
                }
                {
                    std::int32_t cnt = 0;
                    Rd(fd, &cnt, 4);                            // 0x4535C2
                    LogPmmModelStage(fd, "sparse-morph-count", cnt,
                                     workspace.morphCount, mdl::MorphKeys(model));
                    for (std::int32_t i = 0; i < cnt; ++i) {
                        std::int32_t sourceIndex = 0;
                        Rd(fd, &sourceIndex, 4);
                        const std::int64_t adjusted = std::int64_t(sourceIndex) + extraMorph;
                        if (adjusted < modelRecord->morphCount ||
                            std::uint64_t(adjusted) >= mdl::kMorphKeyCapacityLimit) {
                            DiscardPmmMorphKey(fd);
                            continue;
                        }
                        const auto frame = static_cast<std::int32_t>(adjusted);
                        if (!mdl::MorphKeyPoolEnsure(*modelRecord, std::uint64_t(frame) + 1))
                            throw std::bad_alloc();
                        mdl::MorphKey* keys = mdl::MorphKeys(model);
                        ReadPmmMorphKey(fd, keys[frame]);
                        if (keys[frame].previous >=
                            static_cast<std::uint32_t>(workspace.morphCount))
                            keys[frame].previous += extraMorph;
                        if (keys[frame].next != 0)
                            keys[frame].next += extraMorph;
                    }
                }
                if (workspace.morphsMatch == 0) {                           // 0x45369C
                    mdl::MorphKey* keys = mdl::MorphKeys(model);
                    for (std::int32_t i = 0; i < workspace.morphCount; ++i) {
                        const NameMapping& mapping = morphMappings[i];
                        const std::int32_t m = mapping.mappedIndex;
                        if (m < 0) {
                            // Deliberate hardening: the chain walk follows the
                            // file's next field with no bound of any kind
                            // (verified at 0x14007C430), so a corrupted link
                            // indexes the morph-key pool past its end. The port
                            // stops the walk at the first out-of-range index and
                            // keeps the stream position unchanged.
                            // Defect B3-01.
                            const auto morphCapacity1 = mdl::MorphKeyCapacity(keys);
                            for (std::int32_t j = mapping.frameOffset;
                                 j != 0 &&
                                 static_cast<std::size_t>(j) <
                                     morphCapacity1;) {
                                const std::int32_t next = keys[j].next;
                                keys[j].frame = 0;
                                keys[j].previous = 0;
                                keys[j].allocated = 0;
                                keys[j].value = 0.0f;
                                j = next;
                            }
                        } else {
                            // Deliberate hardening: the head link is used as a
                            // unbounded morph-key index (verified at
                            // 0x14007C486). The port applies the fixup only when
                            // the index lies within the pool and leaves the
                            // stream position unchanged.
                            // Defect B3-01.
                            const std::uint32_t head = keys[m].next;
                            if (head < mdl::MorphKeyCapacity(keys))
                                keys[head].previous = m;
                        }
                    }
                }
                LogPmmModelStage(fd, "morph-section-complete", 0, 0,
                                 mdl::MorphKeys(model));
                // physics key record 0 + sparse (0x4537D6..0x453B57)
                {
                    mdl::DisplayKey*& keys = mdl::DisplayKeys(model);
                    LogPmmModelStage(fd, "physics-section", workspace.ikCount,
                                     workspace.rigidBodyCount, keys);
                    ReadFrame(fd, keys[0].frame);
                    Rd(fd, &keys[0].previous, 4);
                    Rd(fd, &keys[0].next, 4);
                    unsigned char visible = 0;
                    Rd(fd, &visible, 1);
                    keys[0].visible = visible == 1;
                    for (std::int32_t i = 0; i < workspace.ikCount; ++i) {
                        unsigned char b = 0;
                        Rd(fd, &b, 1);                          // 0x4537FB
                        const std::int32_t m = ikMappings[i].mappedIndex;
                        if (m >= 0)
                            mdl::IkStates(keys[0])[m] =
                                b == 1;
                    }
                    for (std::int32_t i = 0; i < workspace.rigidBodyCount; ++i) {
                        std::int32_t bone = 0, val = 0;
                        Rd(fd, &bone, 4);                       // 0x45386D
                        Rd(fd, &val, 4);
                        const std::int32_t m = rigidMappings[i].mappedIndex;
                        if (m >= 0) {
                            auto* tbl = mdl::SelectorStates(keys[0]);
                            // Deliberate hardening: the original writes through
                            // the empty SelectorStates pointer as well - the sign
                            // test on mappedIndex at 0x14007CA04 is its only
                            // check - so the port is faithful here and this null
                            // test is a deliberate deviation. A model with no
                            // rigid bodies has an empty update table, and the
                            // port drops the record instead of writing at
                            // address 0.
                            // Defect B3-12.
                            if (tbl == nullptr) continue;
                            LogPmmModelStage(fd, "physics-rigid-item", i, m,
                                             tbl);
                            tbl[m].modelIndex = bone;
                            std::memcpy(&tbl[m].boneIndex, &val, sizeof(val));
                        }
                    }
                    {
                        unsigned char b = 0;
                        Rd(fd, &b, 1);                          // 0x4538F4
                        keys[0].allocated = b == 1;
                    }
                    std::int32_t cnt = 0;
                    Rd(fd, &cnt, 4);                            // 0x453927
                    LogPmmModelStage(fd, "sparse-physics-count", cnt,
                                     workspace.rigidBodyCount, keys);
                    for (std::int32_t i = 0; i < cnt; ++i) {
                        std::int32_t frame = 0;
                        Rd(fd, &frame, 4);
                        // Deliberate hardening: the original code converts the sparse
                        // frame number directly into a display-key record address
                        // (verified at 0x14007CAE4) and never bounds-checks it
                        // against the display-key pool, so an out-of-range frame
                        // overwrites adjacent model state. The port discards the
                        // record after consuming its bytes, so the stream position
                        // remains unchanged.
                        // Defect B3-01.
                        if (frame < 0) throw std::runtime_error("Negative PMM key slot");
                        if (!mdl::DisplayKeyPoolEnsure(*mdl::Mdl(model), std::uint64_t(frame) + 1)) throw std::bad_alloc();
                        mdl::DisplayKey& k = keys[frame];
                        ReadFrame(fd, k.frame);
                        Rd(fd, &k.previous, 4);
                        Rd(fd, &k.next, 4);
                        unsigned char visible = 0;
                        Rd(fd, &visible, 1);
                        k.visible = visible == 1;
                        for (std::int32_t j = 0; j < workspace.ikCount; ++j) {
                            unsigned char b = 0;
                            Rd(fd, &b, 1);
                            const std::int32_t m = ikMappings[j].mappedIndex;
                            if (m >= 0)
                                mdl::IkStates(k)[m] =
                                    b == 1;
                        }
                        for (std::int32_t j = 0; j < workspace.rigidBodyCount; ++j) {
                            std::int32_t bone = 0, val = 0;
                            Rd(fd, &bone, 4);
                            Rd(fd, &val, 4);
                            const std::int32_t m = rigidMappings[j].mappedIndex;
                            if (m >= 0) {
                                auto* tbl = mdl::SelectorStates(k);
                                // Deliberate hardening: the same empty-pointer
                                // write as the dense display key above (the sign
                                // test at 0x14007CBC4 is the original's only
                                // check), so this null test is a deliberate
                                // deviation.
                                // Defect B3-12.
                                if (tbl == nullptr) continue;
                                tbl[m].modelIndex = bone;
                                std::memcpy(&tbl[m].boneIndex, &val,
                                            sizeof(val));
                            }
                        }
                        unsigned char b = 0;
                        Rd(fd, &b, 1);                          // 0x453B02
                        k.allocated = b == 1;
                    }
                }
                LogPmmModelStage(fd, "physics-section-complete", 0, 0,
                                 mdl::DisplayKeys(model));
                // current pose: per display frame (0x453B72..0x453E15)
                {
                    LogPmmModelStage(fd, "pose-display", workspace.displayCount,
                                     static_cast<std::int32_t>(modelRecord->boneCount),
                                     mdl::Bones(model));
                    for (std::int32_t i = 0; i < workspace.displayCount; ++i) {
                        const std::int32_t m = boneMappings[i].mappedIndex;
                        if (m < 0) {
                            std::int32_t v = 0;
                            unsigned char b = 0;
                            for (int k = 0; k < 7; ++k) Rd(fd, &v, 4);
                            Rd(fd, &b, 1); Rd(fd, &b, 1); Rd(fd, &b, 1);
                        } else {
                            mdl::BoneRecord& bone = mdl::Bones(model)[m];
                            Rd(fd, bone.trans, sizeof bone.trans);
                            Rd(fd, bone.rotQuat, sizeof bone.rotQuat);
                            RepairBonePose(bone.trans, bone.rotQuat);
                            unsigned char b = 0;
                            Rd(fd, &b, 1);
                            bone.physicsDisabled = (b == 1) ? 1 : 0;
                            Rd(fd, &b, 1);
                            mdl::Mdl(model)->bonePhysicsState[m] =
                                (b == 1) ? 1 : 0;
                            Rd(fd, &b, 1);
                            mdl::Mdl(model)->boneSelection[m] =
                                (b == 1) ? 1 : 0;
                        }
                    }
                }
                LogPmmModelStage(fd, "pose-display-complete", 0, 0,
                                 mdl::Bones(model));
                // current pose: per morph (0x453E19..0x453E89)
                {
                    for (std::int32_t i = 0; i < workspace.morphCount; ++i) {
                        const std::int32_t m = morphMappings[i].mappedIndex;
                        if (m < 0) {
                            std::int32_t v = 0;
                            Rd(fd, &v, 4);
                        } else {
                            Rd(fd, &mdl::Morphs(model)[m].value,
                               sizeof(float));
                        }
                    }
                }
                LogPmmModelStage(fd, "pose-morph-complete", 0, 0,
                                 mdl::Morphs(model));
                // current pose: per IK (0x453E8B..0x453F0F)
                {
                    for (std::int32_t i = 0; i < workspace.ikCount; ++i) {
                        unsigned char b = 0;
                        Rd(fd, &b, 1);
                        const std::int32_t m = ikMappings[i].mappedIndex;
                        if (m >= 0)
                            mdl::IkChains(model)[m].enabled =
                                (b == 1) ? 1 : 0;
                    }
                }
                LogPmmModelStage(fd, "pose-ik-complete", 0, 0,
                                 mdl::IkChains(model));
                EnableMenuItem(GetMenu(main), 0x120, 0);        // 0x453F26
                EnableMenuItem(GetMenu(main), 0x121, 0);        // 0x453F41
                // current pose: per rigid (0x453F47..0x454040)
                {
                    LogPmmModelStage(fd, "pose-rigid", workspace.rigidBodyCount,
                                     mdl::BoneOrderCount(model),
                                     mdl::BoneOrder(model));
                    for (std::int32_t i = 0; i < workspace.rigidBodyCount; ++i) {
                        SelectorStateSnapshot saved;
                        Rd(fd, &saved.windowStart, 4);            // 0x453F6B
                        Rd(fd, &saved.windowEnd, 4);
                        Rd(fd, &saved.linkedModel, 4);
                        Rd(fd, &saved.linkedBone, 4);
                        const std::int32_t m = rigidMappings[i].mappedIndex;
                        LogPmmModelStage(fd, "pose-rigid-item", i, m,
                                         mdl::BoneOrder(model));
                        if (m >= 0) {
                            mdl::BoneOrderEntry& selector =
                                mdl::BoneOrder(model)[m];
                            selector.windowStart = saved.windowStart;
                            selector.windowEnd = saved.windowEnd;
                            selector.linkedModel = saved.linkedModel;
                            selector.linkedBone = saved.linkedBone;
                        }
                    }
                }
                LogPmmModelStage(fd, "pose-rigid-complete", 0, 0,
                                  mdl::BoneOrder(model));
                {
                    unsigned char b = 0;
                    Rd(fd, &b, 1);                              // 0x45404E
                    mdl::Mdl(model)->postLoadFlag2 = (b == 1) ? 1 : 0;
                }
                Rd(fd, &mdl::Mdl(model)->edgeScale, sizeof(float));
                {
                    unsigned char b = 0;
                    Rd(fd, &b, 1);                              // 0x4540A7
                    mdl::Mdl(model)->toonFlag = (b == 1) ? 1 : 0;
                }
                Rd(fd, &mdl::Mdl(model)->comboSelIndex2,
                   sizeof(std::uint8_t));
                LogPmmModelStage(fd, "model-state-complete", modelIdx,
                                 modelCount, model);
                LogPmmHeapState(fd, "after-model-state");
}


// A confirmed picker result can disappear before the importer opens it.
static bool MissingModelSelection(const wchar_t* path) {
    if (!*path) return true;
    const DWORD attributes = GetFileAttributesW(path);
    if (attributes != INVALID_FILE_ATTRIBUTES)
        return (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    const DWORD error = GetLastError();
    return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
}

static bool PickV2ModelFile(MMDApp& app, HWND main, wchar_t (&file)[0x100]) {
    // The common dialog treats lpstrFile as input as well as output. On a
    // structure mismatch, the last pick is the file we want to replace.
    file[0] = L'\0';
    wchar_t title[0x100]{};
    SetCurrentDirectoryW(app.ExeDir());
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = app.FloatingWindow() ? app.FloatingWindow() : main;
    ofn.lpstrFilter = kWFilterModel;
    ofn.lpstrFile = file;
    ofn.nMaxFile = std::size(file);
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
    using project_relocation::LoadScope;
    ofn.lpstrInitialDir = LoadScope::RememberPickerDirectory(main)
        ? LoadScope::PickerDirectory(app, LoadScope::Picker::Model) : kWUserModel;
    ofn.lpstrDefExt = L"pmd;pmx";
    ofn.nMaxFileTitle = std::size(title);
    ofn.lpstrFileTitle = title;
    ofn.lpstrTitle = app.EnglishUI() == kUiChinese ? L"加载模型"
        : app.EnglishUI() == kUiJapanese ? L"モデル読み込み" : L"Load model";
    return GetUiOpenFileNameW(&ofn) != FALSE;
}

// ---- 0x4504BA..0x45410A: one per-model record - allocate/init, load
// the PMD (missing-file dialog + locate-and-retry), the reconciliation
// ring (structure-difference dialog + re-map against a re-loaded file),
// then skip consumption or the state load.  Returns false after
// AbortV2Load ran.
static bool LoadSceneV2_ModelBlock(PmmV2LoadContext& ctx, pmm_io::Input& input,
                                   ModelWorkspaceOwner& workspaceOwner,
                                   unsigned char modelCount,
                                   unsigned char modelIdx) {
    const int fd = input.Descriptor();
    auto* const workspaces = workspaceOwner.Data();
    auto* const s = ctx.s;
    HWND const main = ctx.main;
    HINSTANCE const hInst = ctx.hInst;
    PathResolutionWorkspace& paths = *ctx.paths;
    D3DRenderer* const wrap = ctx.wrap;
    unsigned char** const slots = ctx.slots;
    char* const text = ctx.text;
    wchar_t* const widePath = ctx.widePath;
            unsigned char slotByte = 0;
            Rd(fd, &slotByte, 1);                               // 0x4504C2
            // Deliberate hardening: the original reads this byte and writes it
            // directly into the 255-entry slot array, with no range check between
            // the two instructions (verified at 0x1400835E1 and 0x1400835E8),
            // so an out-of-range slot corrupts adjacent application state.
            // This port treats an out-of-range slot as a model to skip:
            // the record's remaining bytes are consumed exactly as on the skip path,
            // so the stream position remains unchanged and
            // nothing is written to the slot array.
            // Defect B3-05.
            if (static_cast<int>(slotByte) >= kModelSlotCount) {
                PmmModelLoadWorkspace& skippedWorkspace = workspaces[modelIdx];
                skippedWorkspace.modelSlot = slotByte;
                skippedWorkspace.skipped = 1;
                unsigned char skippedLen = 0;
                Rd(fd, &skippedLen, 1);
                // PMM captions are uint8-length strings, independent of
                // the model's 20-byte native mirrors and VMD header fields.
                pmm_io::ReadText(fd, text, skippedLen, sizeof skippedWorkspace.modelName - 1);
                Rd(fd, &skippedLen, 1);
                pmm_io::ReadText(fd, text, skippedLen, sizeof skippedWorkspace.sourceName - 1);
                pmm_io::ReadText(fd, text, 0x100, 255);
                Rd(fd, &skippedWorkspace.boneGroupCount, 1);
                LoadSceneV2_SkipRecordConsumption(fd, skippedWorkspace, text,
                                                  false);
                return true;
            }
            unsigned char* nm =
                static_cast<unsigned char*>(operator new(mdl::kSize));
            if (nm != nullptr) IdentityCtor(nm);                   // 0x4504E9
            slots[slotByte] = nm;                               // 0x4504F7
            std::memset(slots[slotByte], 0, mdl::kSize);        // 0x45051D
            ModelInitDefaults(slots[slotByte]);                 // 0x450531
            PmmModelLoadWorkspace& workspace = workspaces[modelIdx];
            workspace.modelSlot = slotByte;                      // 0x450559

            // Each PMM caption can contain 255 bytes plus our terminator.
            // Both the shared scratch and reconciliation fields reserve 256.
            static_assert(sizeof ctx.text >= sizeof workspace.modelName &&
                          sizeof ctx.text >= sizeof workspace.sourceName,
                          "PMM caption scratch must fit both workspace fields");
            {  // stored model name (0x45054D..0x450592)
                unsigned char len = 0;
                Rd(fd, &len, 1);
                pmm_io::ReadText(fd, text, len, sizeof workspace.modelName - 1);
                text[len] = 0;
                strcpy_s(workspace.modelName, 0x100, text);
            }
            {  // source model name (0x450597..0x4505D9)
                unsigned char len = 0;
                Rd(fd, &len, 1);
                pmm_io::ReadText(fd, text, len, sizeof workspace.sourceName - 1);
                text[len] = 0;
                strcpy_s(workspace.sourceName, 0x100, text);
            }
            pmm_io::ReadText(fd, text, 0x100, 255);                                // 0x4505EF
            if (strnlen_s(text, sizeof(ctx.text)) == sizeof(ctx.text))
                throw std::runtime_error("Unterminated PMM model path");
            const auto reference = ctx.relocation.Locate(text, ctx.projectDirectory, project_model::Source::ModelStream);
            unsigned char* model = slots[slotByte];
            widePath[0] = L'\0';
            if (reference.tryLegacy)
                ResolveAnsiUserFile(reinterpret_cast<unsigned char*>(wrap), text, widePath, 0x100, paths);
            const auto* attempt = reference.exactPath.empty() ? widePath : reference.exactPath.c_str();
            LogPmmModelAttempt(text, attempt, wrap, s->Physics(), false);
            bool loaded = false;
            if (!reference.exactPath.empty())
                loaded = project_model::LoadExact(model, main, attempt, wrap, s->EnglishUI(), s->Physics(), paths);
            else if (reference.tryLegacy)
                loaded = ModelLoadPMD(model, main, widePath, wrap,
                    static_cast<int>(reinterpret_cast<std::uintptr_t>(s->state.exeDir)),
                    0, s->EnglishUI(), s->Physics(), paths);
            LogPmmModelAttempt(text, attempt, wrap, s->Physics(), loaded);
            LogPmmModelStage(fd, "model-loaded", 0, 0, model);
            LogPmmHeapState(fd, "after-model-load");

            bool doSkip = false;
            bool skipFrom4 = false;  // r==4: counts/names already consumed
            std::wstring finalSelection;
            wchar_t ofnFile[0x100];
            const auto resetModel = [&] {
                // The importer sets modelDirectory only after opening the file.
                if (mdl::Mdl(model)->modelDirectory[0]) ModelDispose(model);
                std::memset(model, 0, mdl::kSize);
                ModelInitDefaults(model);
            };
            const auto loadSelection = [&]() {
                if (!project_model::LoadExact(model, main, ofnFile, wrap, s->EnglishUI(), s->Physics(), paths))
                    return false;
                finalSelection = ofnFile;
                return true;
            };
            while (!loaded) {                                   // 0x45066C
                const char* name = UiUsesEnglishNames(s->EnglishUI()) && *workspace.sourceName
                    ? workspace.sourceName : workspace.modelName;
                const auto label = text_encoding::Display(name);
                const INT_PTR r = ShowProjectModelDialog(s, hInst, main,
                    ProjectModelIssue::MissingFile, label.c_str());
                if (r == kLocateProjectEffect) {
                    if (project_relocation::RecoverProjectEffect(*s, main)) {
                        const auto mapped = ctx.relocation.Locate(text, ctx.projectDirectory, project_model::Source::ModelStream);
                        if (!mapped.exactPath.empty()) {
                            if (mdl::Mdl(model)->modelDirectory[0]) resetModel();
                            loaded = project_model::LoadExact(model, main, mapped.exactPath.c_str(), wrap,
                                                              s->EnglishUI(), s->Physics(), paths);
                        }
                    }
                    continue;
                }
                if (r == 2 || r == 4) { AbortV2Load(s, input, workspaceOwner); return false; }   // 0x45426C
                if (r == 1) {                                   // 0x4506FD
                    if (!PickV2ModelFile(*s, main, ofnFile)) {
                        // Closing the picker without a file skips this model,
                        // exactly like the dialog's own "skip" answer (r == 3),
                        // instead of aborting the whole project load.
                        doSkip = true;                          // 0x4508FC
                    } else {
                        if (mdl::Mdl(model)->modelDirectory[0]) resetModel();
                        const bool missing = MissingModelSelection(ofnFile);
                        if (missing || !loadSelection()) {
                            if (missing || MissingModelSelection(ofnFile)) {
                                // Leave this record at its recovery choices and
                                // do not publish the failed pick or its directory.
                                resetModel();
                                continue;
                            }
                            project_relocation::LoadScope::FailCurrent(*s);
                            ShowUiMessage(s, main, UiMessage::OpenModelError, MB_OK, ofnFile);
                            AbortV2Load(s, input, workspaceOwner);
                            return false;
                        }
                    }
                } else if (r == 3) {
                    doSkip = true;                              // 0x4508FC
                }
                // other results fall through to the success path
                break;
            }

            if (doSkip) {
                if (model != nullptr) {
                    ModelDispose(model);                        // 0x450912
                    free(model);
                }
                slots[slotByte] = nullptr;
                workspace.skipped = 1;                                     // 0x45093E
                if (!skipFrom4) Rd(fd, &workspace.boneGroupCount, 1);         // 0x450942
            } else {
                Rd(fd, &workspace.boneGroupCount, 1);                         // 0x4508C5
                workspace.boneGroupsMatch = workspace.boneGroupCount == mikumikustudio::mdl::Mdl(model)->groupCount ? 1 : 0; // 0x4508DF
                LogPmmModelStage(fd, "model-marker", workspace.boneGroupCount,
                                 mikumikustudio::mdl::Mdl(model)->groupCount, model);
            }

            // ---- reconciliation + state load ------------------------------
            if (!doSkip) {
                mdl::ModelRecord* const loadedModel = mdl::Mdl(model);
                bool firstPass = true;  // counts/names are read only once;
                for (;;) {              // ring retries only re-map
                    if (firstPass) {
                    // disp count + translation array (0x4511F5..0x4514B9)
                    Rd(fd, &workspace.displayCount, 4);
                    LogPmmModelStage(fd, "display-count", workspace.displayCount,
                                     loadedModel->boneCount,
                                     loadedModel->boneTable);
                    workspace.displaysMatch =
                        workspace.displayCount == loadedModel->boneCount ? 1 : 0;
                    // Deliberate hardening: the original location for this
                    // allocation could not be found, so this guard makes no claim
                    // about whether the original code checks anything. A negative
                    // display count produces an invalid byte size and malloc
                    // returns null, which the memset below would dereference;
                    // the port aborts the load instead, so the memset and the
                    // per-item writes are never reached.
                    // Defect B3-11.
                    if (workspace.displayCount < 0) {
                        AbortV2Load(s, input, workspaceOwner);
                        return false;
                    }
                    workspace.boneNameMap = static_cast<NameMapping*>(
                        std::malloc(sizeof(NameMapping) *
                                    workspace.displayCount));
                    if (workspace.boneNameMap == nullptr &&
                        workspace.displayCount != 0) {
                        AbortV2Load(s, input, workspaceOwner);
                        return false;
                    }
                    std::memset(workspace.boneNameMap, 0,
                                sizeof(NameMapping) * workspace.displayCount);
                    NameMapping* const boneMappings =
                        workspace.boneNameMap;
                    std::unordered_map<std::string_view, std::int32_t> boneNameIndex;
                    const auto findBoneByName = [&](const NameMapping& mapping) -> std::int32_t {
                        if (boneNameIndex.empty() && loadedModel->boneCount > 0) {
                            boneNameIndex.reserve(loadedModel->boneCount);
                            auto* bones = mdl::Bones(model);
                            for (std::int32_t j = 0; j < static_cast<std::int32_t>(loadedModel->boneCount); ++j) {
                                const std::size_t n = strnlen(bones[j].name, sizeof(bones[j].name));
                                boneNameIndex.emplace(std::string_view(bones[j].name, n), j);
                            }
                        }
                        const auto it = boneNameIndex.find(std::string_view(mapping.name));
                        if (it != boneNameIndex.end() && NameMappingMatches(mapping, mdl::Bones(model)[it->second]))
                            return it->second;
                        for (std::int32_t j = 0; j < static_cast<std::int32_t>(loadedModel->boneCount); ++j)
                            if (NameMappingMatches(mapping, mdl::Bones(model)[j]))
                                return j;
                        return -1;
                    };
                    for (std::int32_t i = 0; i < workspace.displayCount; ++i) {
                        unsigned char len = 0;
                        Rd(fd, &len, 1);
                        NameMapping& mapping = boneMappings[i];
                        // PMM stores the native 20-byte bone identity. The
                        // 15-byte limit belongs to VMD and cannot reject PMM
                        // fields emitted by our own WriteOriginalName path.
                        pmm_io::ReadText(fd, mapping.name, len, sizeof mdl::Bones(model)[i].name);
                        mapping.name[len] = 0;
                        mapping.mappedIndex = i;
                        if (workspace.displayCount == loadedModel->boneCount) {
                            if (!NameMappingMatches(mapping, mdl::Bones(model)[i]) &&
                                !text_encoding::MatchesOldPmxName(mapping.name, mdl::Bones(model)[i].jpText, sizeof mdl::Bones(model)[i].name)) {
                                workspace.displaysMatch = 0;
                                mapping.mappedIndex = findBoneByName(mapping);
                            }
                        } else {
                            mapping.mappedIndex = findBoneByName(mapping);
                        }
                    }
                    // morph count + translation array (0x4514C5..0x451789)
                    Rd(fd, &workspace.morphCount, 4);
                    LogPmmModelStage(fd, "morph-count", workspace.morphCount,
                                     loadedModel->morphCount,
                                     loadedModel->morphs);
                    workspace.morphsMatch =
                        workspace.morphCount == loadedModel->morphCount ? 1 : 0;
                    // Deliberate hardening: the original site for this
                    // allocation was not found; see the display mapping above
                    // for the same treatment.
                    // Defect B3-11.
                    if (workspace.morphCount < 0) {
                        AbortV2Load(s, input, workspaceOwner);
                        return false;
                    }
                    workspace.morphNameMap = static_cast<NameMapping*>(
                        std::malloc(sizeof(NameMapping) *
                                    workspace.morphCount));
                    if (workspace.morphNameMap == nullptr &&
                        workspace.morphCount != 0) {
                        AbortV2Load(s, input, workspaceOwner);
                        return false;
                    }
                    std::memset(workspace.morphNameMap, 0,
                                sizeof(NameMapping) * workspace.morphCount);
                    NameMapping* const morphMappings =
                        workspace.morphNameMap;
                    std::unordered_map<std::string_view, std::int32_t> morphNameIndex;
                    const auto findMorphByName = [&](const NameMapping& mapping) -> std::int32_t {
                        if (morphNameIndex.empty() && loadedModel->morphCount > 0) {
                            morphNameIndex.reserve(loadedModel->morphCount);
                            auto* morphs = mdl::Morphs(model);
                            for (std::int32_t j = 0; j < static_cast<std::int32_t>(loadedModel->morphCount); ++j) {
                                const std::size_t n = strnlen(morphs[j].name, sizeof(morphs[j].name));
                                morphNameIndex.emplace(std::string_view(morphs[j].name, n), j);
                            }
                        }
                        const auto it = morphNameIndex.find(std::string_view(mapping.name));
                        if (it != morphNameIndex.end() && NameMappingMatches(mapping, mdl::Morphs(model)[it->second]))
                            return it->second;
                        for (std::int32_t j = 0; j < static_cast<std::int32_t>(loadedModel->morphCount); ++j)
                            if (NameMappingMatches(mapping, mdl::Morphs(model)[j]))
                                return j;
                        return -1;
                    };
                    for (std::int32_t i = 0; i < workspace.morphCount; ++i) {
                        unsigned char len = 0;
                        Rd(fd, &len, 1);
                        NameMapping& mapping = morphMappings[i];
                        // Morph bindings use the same PMM 20-byte identity
                        // width; preserve the separate VMD 15-byte contract.
                        pmm_io::ReadText(fd, mapping.name, len, sizeof mdl::Morphs(model)[i].name);
                        mapping.name[len] = 0;
                        mapping.mappedIndex = i;
                        if (workspace.morphCount == loadedModel->morphCount) {
                            if (!NameMappingMatches(mapping, mdl::Morphs(model)[i]) &&
                                !text_encoding::MatchesOldPmxName(mapping.name, mdl::Morphs(model)[i].jpText, sizeof mdl::Morphs(model)[i].name)) {
                                workspace.morphsMatch = 0;
                                mapping.mappedIndex = findMorphByName(mapping);
                            }
                        } else {
                            mapping.mappedIndex = findMorphByName(mapping);
                        }
                    }
                    // IK remap array (0x451795..0x451886)
                    Rd(fd, &workspace.ikCount, 4);
                    LogPmmModelStage(fd, "ik-count", workspace.ikCount,
                                     loadedModel->ikChainCount,
                                     loadedModel->ikChains);
                    // Deliberate hardening: the original site for this
                    // allocation was not found; the IK count receives the same
                    // handling as the display and morph counts above.
                    // Defect B3-11.
                    if (workspace.ikCount < 0) {
                        AbortV2Load(s, input, workspaceOwner);
                        return false;
                    }
                    workspace.ikIndexMap = static_cast<IndexMapping*>(
                        std::malloc(sizeof(IndexMapping) * workspace.ikCount));
                    if (workspace.ikIndexMap == nullptr &&
                        workspace.ikCount != 0) {
                        AbortV2Load(s, input, workspaceOwner);
                        return false;
                    }
                    IndexMapping* const ikMappings =
                        workspace.ikIndexMap;
                    std::unordered_map<std::int32_t, std::int32_t> ikByBone;
                    if (workspace.ikCount > 0 && loadedModel->ikChainCount > 0) {
                        ikByBone.reserve(loadedModel->ikChainCount);
                        auto* chains = mdl::IkChains(model);
                        for (std::int32_t j = 0; j < static_cast<std::int32_t>(loadedModel->ikChainCount); ++j)
                            ikByBone.emplace(chains[j].boneIndex, j);
                    }
                    for (std::int32_t i = 0; i < workspace.ikCount; ++i) {
                        IndexMapping& mapping = ikMappings[i];
                        Rd(fd, &mapping.sourceIndex, 4);
                        const auto it = ikByBone.find(mapping.sourceIndex);
                        mapping.mappedIndex = it != ikByBone.end() ? it->second : -1;
                    }
                    // rigid remap array, 1-based (0x451892..0x45199E)
                    Rd(fd, &workspace.rigidBodyCount, 4);
                    LogPmmModelStage(fd, "rigid-count", workspace.rigidBodyCount,
                                     loadedModel->boneOrderCount,
                                     loadedModel->boneOrderTable);
                    // Deliberately hardened: the original allocation site for this
                    // allocation could not be located; the rigid count receives the same
                    // treatment as the display, morph and IK counts above.
                    // Defect B3-11.
                    if (workspace.rigidBodyCount < 0) {
                        AbortV2Load(s, input, workspaceOwner);
                        return false;
                    }
                    workspace.rigidIndexMap = static_cast<IndexMapping*>(
                        std::malloc(sizeof(IndexMapping) *
                                    workspace.rigidBodyCount));
                    if (workspace.rigidIndexMap == nullptr &&
                        workspace.rigidBodyCount != 0) {
                        AbortV2Load(s, input, workspaceOwner);
                        return false;
                    }
                    IndexMapping* const rigidMappings =
                        workspace.rigidIndexMap;
                    std::unordered_map<std::int32_t, std::int32_t> orderByBone;
                    if (workspace.rigidBodyCount > 0 && loadedModel->boneOrderCount > 1) {
                        orderByBone.reserve(loadedModel->boneOrderCount);
                        auto* order = mdl::BoneOrder(model);
                        for (std::int32_t j = 1; j < static_cast<std::int32_t>(loadedModel->boneOrderCount); ++j)
                            orderByBone.emplace(order[j].boneIndex, j);
                    }
                    for (std::int32_t i = 0; i < workspace.rigidBodyCount; ++i) {
                        IndexMapping& mapping = rigidMappings[i];
                        Rd(fd, &mapping.sourceIndex, 4);
                        if (mapping.sourceIndex == -1) {
                            mapping.mappedIndex = 0;
                        } else {
                            mapping.mappedIndex = -1;
                            if (mapping.sourceIndex >= 0 &&
                                mapping.sourceIndex < workspace.displayCount &&
                                loadedModel->boneOrderCount > 1) {
                                const auto it = orderByBone.find(boneMappings[mapping.sourceIndex].mappedIndex);
                                if (it != orderByBone.end()) mapping.mappedIndex = it->second;
                            }
                        }
                        LogPmmModelStage(fd, "rigid-item", i,
                                         mapping.mappedIndex, &mapping);
                    }
                    LogPmmModelStage(fd, "mapping-complete", 0, 0, model);

                    // The names and counts are consumed even if the next
                    // picker result disappears before a model can be remapped.
                    firstPass = false;
                    }  // firstPass guard

                    // structure-difference gate (0x4519AF..0x451A44)
                    if (workspace.morphsMatch != 0 && workspace.displaysMatch != 0) break;

                    const auto label = text_encoding::ModelLabel(*mdl::Mdl(model), UiUsesEnglishNames(s->EnglishUI()));
                    const INT_PTR r = ShowProjectModelDialog(s, hInst, main,
                        ProjectModelIssue::StructureMismatch, label.c_str());
                    // x64 分派表（0x7FF7CB49AA72..0x7FF7CB49BB78）：
                    //   r==2/r==5 -> 中止装载（0x49AA88 jnz 0x49D73F）
                    //   r==3      -> 丢弃当前模型、弹文件对话框重载（0x49AA8E）
                    //   r==4      -> 跳过该模型（0x49B29D cmp 4）
                    //   其余值    -> 0x49B2A1 jnz 0x49BB78，与双匹配成立时
                    //                （0x49AA2F 的 jz）同一出口：继续状态装载
                    if (r == 2 || r == 5) { AbortV2Load(s, input, workspaceOwner); return false; }
                    // Closing the picker still skips the record, just like r == 4.
                    if (r == 4 || (r == 3 && !PickV2ModelFile(*s, main, ofnFile))) {
                        ModelDispose(model);
                        free(model);
                        slots[slotByte] = nullptr;
                        workspace.skipped = 1;
                        doSkip = true;
                        skipFrom4 = true;
                        break;
                    }
                    if (r != 3)
                        break;  // 非 3 非 4：直接走状态装载，不重载
                    if (MissingModelSelection(ofnFile))
                        continue;

                    // The replacement can disappear during the real open. Keep the
                    // current model alive, and keep its mappings and finalSelection
                    // until a replacement actually loads.
                    const auto dispose = [](unsigned char* value) {
                        ModelDispose(value);
                        free(value);
                    };
                    auto* const replacement = static_cast<unsigned char*>(operator new(mdl::kSize));
                    IdentityCtor(replacement);
                    std::memset(replacement, 0, mdl::kSize);
                    std::unique_ptr<unsigned char, decltype(dispose)> previous(model, dispose);
                    slots[slotByte] = model = replacement;
                    ModelInitDefaults(model);
                    const bool reloaded = loadSelection();
                    // modelDirectory is set only after opening the file.
                    // A parser rejection must still report its error.
                    if (!reloaded && !mdl::Mdl(replacement)->modelDirectory[0]) {
                        const bool missing = MissingModelSelection(ofnFile);
                        slots[slotByte] = model = previous.release();
                        free(replacement);
                        if (missing) continue;
                    }
                    previous.reset();
                    if (!reloaded) {
                        project_relocation::LoadScope::FailCurrent(*s);
                        ShowUiMessage(s, main, UiMessage::OpenModelError, MB_OK, ofnFile);
                        AbortV2Load(s, input, workspaceOwner);
                        return false;
                    }
                    // re-run the mapping against the new model
                    // (0x451CCB..0x4522DC), then re-test the gate
                    mdl::ModelRecord* const reloadedModel = mdl::Mdl(model);
                    workspace.boneGroupsMatch =
                        workspace.boneGroupCount == reloadedModel->groupCount ? 1 : 0;
                    workspace.displaysMatch =
                        workspace.displayCount == reloadedModel->boneCount ? 1 : 0;
                    NameMapping* const boneMappings =
                        workspace.boneNameMap;
                    for (std::int32_t i = 0; i < workspace.displayCount; ++i) {
                        NameMapping& mapping = boneMappings[i];
                        mapping.mappedIndex = i;
                        if (workspace.displayCount == reloadedModel->boneCount) {
                            if (!NameMappingMatches(mapping, mdl::Bones(model)[i]) &&
                                !text_encoding::MatchesOldPmxName(mapping.name, mdl::Bones(model)[i].jpText, sizeof mdl::Bones(model)[i].name)) {
                                workspace.displaysMatch = 0;
                                mapping.mappedIndex = -1;
                                for (std::int32_t j = 0;
                                     j < static_cast<std::int32_t>(
                                             reloadedModel->boneCount); ++j)
                                    if (NameMappingMatches(
                                            mapping, mdl::Bones(model)[j])) {
                                        mapping.mappedIndex = j;
                                        break;
                                    }
                            }
                        } else {
                            mapping.mappedIndex = -1;
                            for (std::int32_t j = 0;
                                 j < static_cast<std::int32_t>(
                                         reloadedModel->boneCount); ++j)
                                if (NameMappingMatches(
                                        mapping, mdl::Bones(model)[j])) {
                                    mapping.mappedIndex = j;
                                    break;
                                }
                        }
                    }
                    workspace.morphsMatch =
                        workspace.morphCount == reloadedModel->morphCount ? 1 : 0;
                    NameMapping* const morphMappings =
                        workspace.morphNameMap;
                    for (std::int32_t i = 0; i < workspace.morphCount; ++i) {
                        NameMapping& mapping = morphMappings[i];
                        mapping.mappedIndex = i;
                        if (workspace.morphCount == reloadedModel->morphCount) {
                            if (!NameMappingMatches(mapping, mdl::Morphs(model)[i]) &&
                                !text_encoding::MatchesOldPmxName(mapping.name, mdl::Morphs(model)[i].jpText, sizeof mdl::Morphs(model)[i].name)) {
                                workspace.morphsMatch = 0;
                                mapping.mappedIndex = -1;
                                for (std::int32_t j = 0;
                                     j < static_cast<std::int32_t>(
                                             reloadedModel->morphCount); ++j)
                                    if (NameMappingMatches(
                                            mapping, mdl::Morphs(model)[j])) {
                                        mapping.mappedIndex = j;
                                        break;
                                    }
                            }
                        } else {
                            mapping.mappedIndex = -1;
                            for (std::int32_t j = 0;
                                 j < static_cast<std::int32_t>(
                                         reloadedModel->morphCount); ++j)
                                if (NameMappingMatches(
                                        mapping, mdl::Morphs(model)[j])) {
                                    mapping.mappedIndex = j;
                                    break;
                                }
                        }
                    }
                    IndexMapping* const ikMappings =
                        workspace.ikIndexMap;
                    for (std::int32_t i = 0; i < workspace.ikCount; ++i) {
                        IndexMapping& mapping = ikMappings[i];
                        mapping.mappedIndex = -1;
                        for (std::int32_t j = 0;
                             j < static_cast<std::int32_t>(
                                     reloadedModel->ikChainCount); ++j)
                            if (mapping.sourceIndex ==
                                mdl::IkChains(model)[j].boneIndex) {
                                mapping.mappedIndex = j;
                                break;
                            }
                    }
                    IndexMapping* const rigidMappings =
                        workspace.rigidIndexMap;
                    for (std::int32_t i = 0; i < workspace.rigidBodyCount; ++i) {
                        IndexMapping& mapping = rigidMappings[i];
                        if (mapping.sourceIndex == -1) {
                            mapping.mappedIndex = 0;
                        } else {
                            mapping.mappedIndex = -1;
                            // Deliberate hardening: the original location for this
                            // remap was never found, so this guard makes no
                            // claim about whether the original performs any checks.
                            // A source index out of range would read a
                            // neighbouring entry of the 264-byte display name
                            // table; the port drops the mapping instead, so
                            // mappedIndex stays -1 and the stream position
                            // remains unchanged.
                            // Defect B3-07.
                            if (mapping.sourceIndex >= 0 &&
                                mapping.sourceIndex < workspace.displayCount &&
                                mdl::BoneOrderCount(model) > 1) {
                                mdl::BoneOrderEntry* const selectors =
                                    mdl::BoneOrder(model);
                                for (std::int32_t j = 1;
                                     j < static_cast<std::int32_t>(
                                             mdl::BoneOrderCount(model)); ++j)
                                    if (boneMappings[mapping.sourceIndex]
                                            .mappedIndex ==
                                        selectors[j].boneIndex) {
                                        mapping.mappedIndex = j;
                                        break;
                                    }
                            }
                        }
                    }
                }
            }

            if (doSkip) {
                LoadSceneV2_SkipRecordConsumption(fd, workspace, text,
                                                 skipFrom4);
            } else {
                LoadSceneV2_ModelStateLoad(ctx, fd, model, workspace,
                                           modelIdx, modelCount);
                // The reconciliation loop can replace or discard a successful
                // pick. Only this accepted record may teach later records.
                if (!finalSelection.empty() && finalSelection == mdl::Mdl(model)->path) {
                    ctx.relocation.Confirm(reference, finalSelection);
                    if (project_relocation::LoadScope::RememberPickerDirectory(main))
                        project_relocation::LoadScope::StagePickerDirectory(*s,
                            project_relocation::LoadScope::Picker::Model, finalSelection.c_str());
                }
            }

    return true;
}


// ---- 0x454127..0x454213: post-loop quirk + free/NULL the four tracks
// and the 255 accessory objects/tracks ---------------------------------
static void LoadSceneV2_ReleaseTracks(PmmV2LoadContext& ctx, int fd,
                                    PmmModelLoadWorkspace* workspaces,
                                    unsigned char modelIdx,
                                    unsigned char modelCount) {
    auto* const s = ctx.s;
    unsigned char** const slots = ctx.slots;
    // ---- post-loop quirk (0x454127) --------------------------------------
    if (slots[s->SelectedModelSlot()] == nullptr &&
        s->state.optflag[0] == 0)
        s->state.optflag[0] = 1;

    // ---- track free + null (0x45413B..0x454213) ---------------------------
    LogPmmModelStage(fd, "model-loop-complete", modelIdx,
                     modelCount, workspaces);
    LogPmmModelStage(fd, "accessory-track-174-after-model-loop", 0, 0,
                     s->AccessoryKeys(174));
    LogPmmHeapState(fd, "after-model-loop");
    ReleaseGlobalTimelineTracks(*s);                              // 0x45413B
    LogPmmModelStage(fd, "global-track-clear-complete", 0, 0, nullptr);
    ReleaseAccessoriesAndTracks(*s);                              // 0x4541D9
    LogPmmModelStage(fd, "track-clear-complete", 0, 0, nullptr);
    LogPmmModelStage(fd, "overlay-buffer-after-track-clear", 0, 0,
                     s->OverlayVertices());

}


// ---- 0x454230..0x454C8A: UI combo reset run + model re-population by
// order byte + register list per edit mode ------------------------------
static void LoadSceneV2_ResetCombos(PmmV2LoadContext& ctx) {
    auto* const s = ctx.s;
    HWND const main = ctx.main;
    unsigned char** const slots = ctx.slots;
    // ---- UI combo reset run (0x454230..0x454C8A) --------------------------
    SendMessageA(GetDlgItem(main, panel::kMainComboModel), CB_RESETCONTENT, 0, 0);
    if (s->EnglishUI() != 0)
        SendMessageA(GetDlgItem(main, panel::kMainComboModel), CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>("camera/light/accessory"));
    else
        SendMessageW(GetDlgItem(main, panel::kMainComboModel), CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(kWCamLight));
    SendMessageA(GetDlgItem(main, panel::kMainComboGround), CB_RESETCONTENT, 0, 0);
    if (s->EnglishUI() != 0)
        SendMessageA(GetDlgItem(main, panel::kMainComboGround), CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>("ground"));
    else
        SendMessageW(GetDlgItem(main, panel::kMainComboGround), CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(kWGround));
    SendMessageA(GetDlgItem(main, panel::kMainComboNormal), CB_RESETCONTENT, 0, 0);
    if (s->EnglishUI() != 0)
        SendMessageA(GetDlgItem(main, panel::kMainComboNormal), CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(kNon));
    else
        SendMessageW(GetDlgItem(main, panel::kMainComboNormal), CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(kWNashi));
    SendMessageA(GetDlgItem(main, panel::kBoneRegisterCombo), CB_RESETCONTENT, 0, 0);
    // x64 load twin sub_7FF7CB498E30: every post-read slot walk runs to 255
    // (0xFF counters at 0x7FF7CB49D33A..0x7FF7CB4A2A3A in the load tail).
    const auto selectorModels = BuildDrawOrder<kModelSlotCount, kModelSlotCount + 1>(
        [&](int slot) { return slots[slot]; },
        [](unsigned char* model) { return mdl::Mdl(model)->comboSelIndex; });
    for (const auto& entry : selectorModels) {                  // 0x454766
        // Preserve the first occupied slot per order and continue over holes.
        // Full one-based model lists also need row 255; legacy zero remains
        // before those rows, after the selectors' camera/ground/none item.
        if (!entry.model) continue;
        const auto name = text_encoding::ModelLabel(*mdl::Mdl(entry.model), UiUsesEnglishNames(s->EnglishUI()));
        SendMessageW(GetDlgItem(main, panel::kMainComboModel), CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(name.c_str()));
        SendMessageW(GetDlgItem(main, panel::kMainComboGround), CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(name.c_str()));
        SendMessageW(GetDlgItem(main, panel::kMainComboNormal), CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(name.c_str()));
    }
    SendMessageA(GetDlgItem(main, panel::kInterpCurveCombo), CB_RESETCONTENT, 0, 0); // 0x4548BB
    if (s->state.optflag[0] != 0) {
        if (s->EnglishUI() != 0) {
            SendMessageA(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>("x axis move"));
            SendMessageA(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>("y axis move"));
            SendMessageA(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>("z axis move"));
            SendMessageA(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>("rotation"));
            SendMessageA(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>("distance"));
            SendMessageA(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>("view angle"));
            SendMessageA(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>("all"));
        } else {
            SendMessageW(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>(kWXMove));
            SendMessageW(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>(kWYMove));
            SendMessageW(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>(kWZMove));
            SendMessageW(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>(kWRot));
            SendMessageW(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>(kWDist));
            SendMessageW(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>(kWViewAng));
            SendMessageW(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>(kWAll));
        }
        SendMessageA(GetDlgItem(main, panel::kMainComboModel), CB_SETCURSEL, 0, 0);
    } else {
        if (s->EnglishUI() != 0) {
            SendMessageA(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>("x axis move"));
            SendMessageA(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>("y axis move"));
            SendMessageA(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>("z axis move"));
            SendMessageA(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>("rotation"));
            SendMessageA(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>("all"));
        } else {
            SendMessageW(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>(kWXMove));
            SendMessageW(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>(kWYMove));
            SendMessageW(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>(kWZMove));
            SendMessageW(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>(kWRot));
            SendMessageW(GetDlgItem(main, panel::kInterpCurveCombo), CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>(kWAll));
        }
        SendMessageA(GetDlgItem(main, panel::kMainComboModel), CB_SETCURSEL,
                     mdl::Mdl(slots[s->SelectedModelSlot()])->comboSelIndex,
                     0);
        PostLoadInit(slots[s->SelectedModelSlot()]);
    }
#if !MMD_ORIGINAL_PROFILE
    curve_host::ResetInterpolationChannel(*s);
#else
    SendMessageA(GetDlgItem(main, panel::kInterpCurveCombo), CB_SETCURSEL, 3, 0);    // 0x454C8A
#endif

}


// ---- 0x454C9A..0x454DFB: track re-allocation + defaults + 255
// accessory tracks ------------------------------------------------------
static void LoadSceneV2_ReallocateTracks(PmmV2LoadContext& ctx) {
    auto* const s = ctx.s;
    D3DRenderer* const wrap = ctx.wrap;
    mdl::AccessoryRecord** const accs = ctx.accs;
    mdl::AccessoryKey** const accTracks = ctx.accTracks;
    // ---- track re-allocation (0x454C95..0x454DFB) -------------------------
    ctx.cameraKeys = mdl::KeyPoolCreate<mdl::CameraKey>();
    s->CameraKeys() = ctx.cameraKeys;
    std::memset(ctx.cameraKeys, 0,
                sizeof(mdl::CameraKey) * kGlobalKeyCapacity);
    ctx.lightKeys = mdl::KeyPoolCreate<mdl::LightKey>();
    s->LightKeys() = ctx.lightKeys;
    std::memset(ctx.lightKeys, 0,
                sizeof(mdl::LightKey) * kGlobalKeyCapacity);
    ctx.selfShadowKeys = mdl::KeyPoolCreate<mdl::SelfShadowKey>();
    s->ShadowKeys() = ctx.selfShadowKeys;
    std::memset(ctx.selfShadowKeys, 0,
                sizeof(mdl::SelfShadowKey) * kGlobalKeyCapacity);
    ctx.gravityKeys = mdl::KeyPoolCreate<mdl::GravityKey>();
    s->GravityKeys() = ctx.gravityKeys;
    std::memset(ctx.gravityKeys, 0,
                sizeof(mdl::GravityKey) * kGlobalKeyCapacity);
    ctx.selfShadowKeys[0].mode =
        wrap->postProcessEnabled ? 1 : 0;                        // 0x454D0D
    ctx.selfShadowKeys[0].distance = 0.01125f;                       // flt_52A1D8
    s->state.selfShadowMode = 1;                // 0x454D3B
    s->state.selfShadowEnabled = 0;
    ctx.gravityKeys[0].noise = 10;
    ctx.gravityKeys[0].acceleration = 9.8000002f;
    ctx.gravityKeys[0].direction[1] = -1.0f;
    for (std::size_t i = 0; i < kGlobalKeyCapacity; ++i)        // 0x454D92
        ctx.cameraKeys[i].parentModel = -1;
    for (int i = 0; i < 255; ++i) {                             // 0x454D9A
        auto* const keys = mdl::KeyPoolCreate<mdl::AccessoryKey>();
        accTracks[i] = keys;
        std::memset(keys, 0, sizeof(mdl::AccessoryKey) * kGlobalKeyCapacity);
        keys[0].visible = 1;
        keys[0].parentModel = -1;
        keys[0].scale = 1.0f;
        keys[0].opacity = 1.0f;
        accs[i] = nullptr;
    }

}


// ---- 0x454E07..0x455286: camera track read + camera misc + frame UI --
static void LoadSceneV2_CameraTrack(PmmV2LoadContext& ctx, int fd) {
    auto* const s = ctx.s;
    HWND const main = ctx.main;
    char* const text = ctx.text;
    mdl::CameraKey*& cameraKeys = ctx.cameraKeys;
    // ---- camera track read (0x454E07..0x455286) ---------------------------
    {
        // Record shape (0x28 head + parent dwords + interpolation + tail)
        // lives in pmm_io_common.hpp ReadPmmCameraKey.
        ReadPmmCameraKey<PmmStream::V2>(fd, cameraKeys[0]);
        std::int32_t cnt = 0;
        Rd(fd, &cnt, 4);                                        // 0x454F23
        for (std::int32_t i = 0; i < cnt; ++i) {
            std::int32_t frame = 0;
            Rd(fd, &frame, 4);
            // Deliberate hardening: the original code reads the frame number and
            // uses it as the record address without any bounds check
            // (verified at 0x14007E261); a frame index beyond the 10000-entry table
            // overwrites the adjacent state. The port discards the
            // record after reading its bytes, so the stream position does not
            // change.
            // Defect B3-02.
            if (frame < 0) throw std::runtime_error("Negative PMM key slot");
            if (!mdl::KeyPoolEnsure(cameraKeys, std::uint64_t(frame) + 1)) throw std::bad_alloc();
            s->CameraKeys() = cameraKeys;
            ReadPmmCameraKey<PmmStream::V2>(fd, cameraKeys[frame]);
        }
    }
    // camera misc (0x4550F5..0x45518C)
    Rd(fd, &s->state.cameraPosX, 4);
    Rd(fd, &s->state.cameraPosY, 4);
    Rd(fd, &s->state.cameraPosZ, 4);
    Rd(fd, &s->state.viewOffsetX, 4);
    Rd(fd, &s->state.viewOffsetY, 4);
    Rd(fd, &s->state.cameraDistance, 4);
    Rd(fd, &s->state.cameraPitch, 4);
    Rd(fd, &s->state.cameraYaw, 4);
    Rd(fd, &s->state.cameraRoll, 4);
    {
        unsigned char b = 0;
        Rd(fd, &b, 1);
        s->state.cameraPerspective = (b == 1) ? 1 : 0;
    }
    // frame UI (0x4551AD..0x455276)
    {
        const int frame =
            static_cast<int>(s->state.cameraFov);    // 0x9E1E8
        // 0x405 = TBM_SETPOS (0x4551B0: wParam 1 = redraw, lParam frame).
        SendMessageA(GetDlgItem(main, panel::kFovSlider), TBM_SETPOS, 1,
                     frame);
        SendMessageA(GetDlgItem(main, panel::kFovEdit), EM_SETSEL, 0,
                     GetWindowTextLengthA(GetDlgItem(main, panel::kFovEdit)));
        sprintf_s(text, 0x100, "%3d", frame);
        SendMessageA(GetDlgItem(main, panel::kFovEdit), EM_REPLACESEL, 0,
                     reinterpret_cast<LPARAM>(text));
#if !MMD_ORIGINAL_PROFILE
        SendDlgItemMessageA(main, panel::kFovEdit, EM_SETMODIFY, FALSE, 0);
#endif
        SendMessageA(GetDlgItem(main, panel::kPerspectiveCheckbox), BM_SETCHECK,
                     s->state.cameraPerspective != 0 ? 1 : 0, 0);
    }

}


// ---- 0x455286..0x45593E: light track read + light misc + rgb/direction
// slider UI --------------------------------------------------------------
static void LoadSceneV2_LightTrack(PmmV2LoadContext& ctx, int fd) {
    auto* const s = ctx.s;
    HWND const main = ctx.main;
    char* const text = ctx.text;
    mdl::LightKey*& lightKeys = ctx.lightKeys;
    // ---- light track read (0x455286..0x4554D3) ----------------------------
    {
        // Record shape (37 stream bytes) lives in pmm_io_common.hpp
        // ReadPmmLightKey - byte-identical to the v1 reader.
        ReadPmmLightKey(fd, lightKeys[0]);
        std::int32_t cnt = 0;
        Rd(fd, &cnt, 4);                                        // 0x455353
        for (std::int32_t i = 0; i < cnt; ++i) {
            std::int32_t frame = 0;
            Rd(fd, &frame, 4);
            // Deliberate hardening: the original reads the frame number and
            // uses it as the record address without any validation
            // (verified at 0x14007E760), so a frame beyond the 10000-entry table
            // overwrites the state allocated after it. The port discards the
            // record after consuming its bytes, so the stream position remains
            // unchanged.
            // Defect B3-02.
            if (frame < 0) throw std::runtime_error("Negative PMM key slot");
            if (!mdl::KeyPoolEnsure(lightKeys, std::uint64_t(frame) + 1)) throw std::bad_alloc();
            s->LightKeys() = lightKeys;
            ReadPmmLightKey(fd, lightKeys[frame]);
        }
    }
    // light misc + rgb/direction UI (0x4554D3..0x45592E)
    Rd(fd, s->LightColor() + 0, sizeof(float));
    Rd(fd, s->LightColor() + 1, sizeof(float));
    Rd(fd, s->LightColor() + 2, sizeof(float));
    Rd(fd, s->LightDirection() + 0, sizeof(float));
    Rd(fd, s->LightDirection() + 1, sizeof(float));
    Rd(fd, s->LightDirection() + 2, sizeof(float));
    {
        const int sliderIds[] = {455, 456, 457, 458, 459, 460};
        const int editIds[] = {461, 462, 463, 464, 465, 466};
        const float values[] = {
            s->LightColor()[0], s->LightColor()[1], s->LightColor()[2],
            s->LightDirection()[0], s->LightDirection()[1],
            s->LightDirection()[2]};
        for (int k = 0; k < 6; ++k) {
            const int tick = k < 3 ? static_cast<int>(values[k] * 256.0) : ui::HundredthTick(values[k]);
            // 0x405 = TBM_SETPOS, same shape as the frame slider.
            SendMessageA(GetDlgItem(main, sliderIds[k]),
                         TBM_SETPOS, 1,
                         tick);
            HWND item = GetDlgItem(main, editIds[k]);
            SendMessageA(item, EM_SETSEL, 0, GetWindowTextLengthA(item));
            if (k < 3)
                sprintf_s(text, 0x100, "%3d",
                          static_cast<int>(values[k] * 256.0));
            else
                ui::FormatLightDirection(text, sizeof(text), values[k]);
            SendMessageA(item, EM_REPLACESEL, 0,
                         reinterpret_cast<LPARAM>(text));
#if !MMD_ORIGINAL_PROFILE
            SendMessageA(item, EM_SETMODIFY, FALSE, 0);
#endif
        }
    }

}


// ---- 0x45593E..0x456617: accessory-shadow name list + accessory block
// (file recovery loop after a failed load; skip continues, project abort
// returns false) --------------------------------------------------------
namespace {
struct DuplicateAccessorySlot final : std::runtime_error {
    DuplicateAccessorySlot() : std::runtime_error("Duplicate PMM accessory slot") {}
};
}

static bool LoadSceneV2_AccessoryBlock(PmmV2LoadContext& ctx, pmm_io::Input& input) {
    const int fd = input.Descriptor();
    auto* const s = ctx.s;
    HWND const main = ctx.main;
    PathResolutionWorkspace& paths = *ctx.paths;
    D3DRenderer* const wrap = ctx.wrap;
    mdl::AccessoryRecord** const accs = ctx.accs;
    mdl::AccessoryKey** const accTracks = ctx.accTracks;
    unsigned char** const slots = ctx.slots;
    char* const text = ctx.text;
    char* const mbPath = ctx.mbPath;
    // ---- light-misc tail (0x45593E..0x45595E) -----------------------------
    Rd(fd, &s->SelectedAccessorySlot(), 1);
    Rd(fd, &s->DisplayObjectListScrollPosition(), 4);

    // ---- accessory block (0x455955..0x456617) ------------------------------
    SendMessageA(GetDlgItem(main, panel::kAccessoryCombo), CB_RESETCONTENT, 0, 0);
    SendMessageA(GetDlgItem(main, panel::kAttachBoneCombo), CB_RESETCONTENT, 0, 0);
    unsigned char accCount = 0;
    Rd(fd, &accCount, 1);                                       // 0x455999
    EnableMenuItem(GetMenu(main), 0xF9, accCount == 0 ? 1 : 0);
    LogPmmModelStage(fd, "accessory-count", accCount, 0,
                     s->OverlayVertices());
    for (unsigned char i = 0; i < accCount; ++i) {
        pmm_io::ReadText(fd, text, 0x64, 99);                                     // 0x4559EB
        SendMessageA(GetDlgItem(main, panel::kAccessoryCombo), CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(text));
    }
    char accName[0x64];
    for (unsigned char i = 0; i < accCount; ++i) {
        unsigned char accSlot = 0;
        Rd(fd, &accSlot, 1);                                    // 0x455A3F
        // Deliberate hardening: the original code writes the allocated record to
        // accs[accSlot] and its 10000-entry key table to accTracks[accSlot]
        // (verified at 0x14007EFF2 and 0x14007F663) without any range check,
        // so a slot beyond 254 corrupts the state that follows those two arrays
        // (accs[255] is lastRegisteredFrame). The port consumes the record's
        // bytes exactly as the body below does, then discards the record,
        // leaving the stream position unchanged.
        // Defect B3-10.
        if (static_cast<int>(accSlot) >= kModelSlotCount) {
            char discardedAccName[0x64];
            char discardedAccPath[0x100];
            Rd(fd, discardedAccName, 0x64);
            Rd(fd, discardedAccPath, 0x100);
            mdl::AccessoryKey discardedAccKey{};
            ReadPmmAccessoryKey(fd, discardedAccKey);
            std::int32_t discardedKeyCount = 0;
            Rd(fd, &discardedKeyCount, 4);
            for (std::int32_t k = 0; k < discardedKeyCount; ++k) {
                std::int32_t discardedFrame = 0;
                Rd(fd, &discardedFrame, 4);
                ReadPmmAccessoryKey(fd, discardedAccKey);
            }
            unsigned char discardedAccByte = 0;
            std::int32_t discardedAccValue = 0;
            Rd(fd, &discardedAccByte, 1);
            for (int f = 0; f < 9; ++f) Rd(fd, &discardedAccValue, 4);
            Rd(fd, &discardedAccByte, 1);
            Rd(fd, &discardedAccByte, 1);
            continue;
        }
        // The first record already owns a mesh and material arrays. Leave it
        // reachable by the scene reset instead of overwriting its only owner.
        if (accs[accSlot]) throw DuplicateAccessorySlot{};
        auto* acc = static_cast<mdl::AccessoryRecord*>(operator new(
            sizeof(mdl::AccessoryRecord)));
        if (acc != nullptr) IdentityCtor(acc);
        accs[accSlot] = acc;
        std::memset(accs[accSlot], 0, sizeof(mdl::AccessoryRecord));
        Sub04B0Init(accs[accSlot]);                             // 0x4C4760
        pmm_io::ReadText(fd, accName, 0x64, 99);                                  // 0x455ABE
        // The fixed-length name field above is read in full, all 0x64 bytes, and
        // is used as a C string by the recovery prompt and the display-name
        // conversion below; a name that fills the field has no terminator, so
        // reading it as a C string runs past accName.  Forcing the last byte to
        // NUL fixes this; the read length, and with it the stream position, is
        // unchanged.
        // Defect B3-22.
        pmm_io::ReadText(fd, mbPath, 0x100, 255);                                  // 0x455AD1
        accName[sizeof accName - 1] = '\0';
        if (!LoadProjectAccessory(s, accs[accSlot], mbPath, accName, paths, ctx.projectDirectory)) {
            project_relocation::LoadScope::FailCurrent(*s);
            input.Close();
            if (!ResetAfterLoadFailure(s)) throw SceneResetRefused{false};
            return false;
        }
        mdl::AccessoryRecord& accessory =
            *mdl::Accessory(accs[accSlot]);
        Rd(fd, &accessory.order, 1);                             // 0x455D93
        const auto displayName = text_encoding::LegacyFilename(accName, accessory.sourcePath);
        text_encoding::EncodeDisplay(accessory.name, sizeof accessory.name, displayName.c_str());
        // Replace the shadow-list label using the resolved Unicode filename.
        HWND accessoryCombo = GetDlgItem(main, panel::kAccessoryCombo);
        SendMessageW(accessoryCombo, CB_DELETESTRING, accessory.order, 0);
        SendMessageW(accessoryCombo, CB_INSERTSTRING, accessory.order,
                     reinterpret_cast<LPARAM>(displayName.c_str()));
        // accessory track record 0 + sparse keys (0x455DCA..0x4562E5);
        // record shape (55 stream bytes, transparency quirk included) lives
        // in pmm_io_common.hpp ReadPmmAccessoryKey - byte-identical to v1.
        auto*& accessoryKeys = accTracks[accSlot];
        ReadPmmAccessoryKey(fd, accessoryKeys[0]);
        {
            std::int32_t cnt = 0;
            Rd(fd, &cnt, 4);                                    // 0x455FC6
            for (std::int32_t k = 0; k < cnt; ++k) {
                std::int32_t frame = 0;
                Rd(fd, &frame, 4);
                // Deliberate hardening: the original reads the frame number
                // and uses it directly as the record address without any check
                // (verified at 0x14007F65F), so a frame past the 10000-entry
                // table overwrites the state allocated after it. The port
                // drops the record after consuming its bytes, leaving the stream
                // position unchanged.
                // Defect B3-02.
                if (frame < 0) throw std::runtime_error("Negative PMM key slot");
            if (!mdl::KeyPoolEnsure(accessoryKeys, std::uint64_t(frame) + 1)) throw std::bad_alloc();
                ReadPmmAccessoryKey(fd, accessoryKeys[frame]);
            }
        }
        {
            unsigned char b = 0;                                // 0x4562E5
            Rd(fd, &b, 1);
            accessory.visible = b & 1;
            accessory.opacity =
                static_cast<float>(100 - (b >> 1)) / 100.0f;
        }
        Rd(fd, &accessory.parentModel, 4);
        Rd(fd, &accessory.parentBone, 4);
        Rd(fd, &accessory.rotation[0], 4);
        Rd(fd, &accessory.rotation[1], 4);
        Rd(fd, &accessory.rotation[2], 4);
        Rd(fd, &accessory.scale, 4);
        Rd(fd, &accessory.position[0], 4);
        Rd(fd, &accessory.position[1], 4);
        Rd(fd, &accessory.position[2], 4);
        {
            unsigned char b = 0;
            Rd(fd, &b, 1);
            accessory.shadowEnabled = (b == 1) ? 1 : 0;
            Rd(fd, &b, 1);
            accessory.additiveBlend = (b == 1) ? 1 : 0;
        }
        LogPmmModelStage(fd, "accessory-record-complete", i, accSlot,
                         s->OverlayVertices());
    }
    // current accessory selection UI (0x4564DD..0x456617)
    {
        const unsigned char cur = s->SelectedAccessorySlot();
        // Deliberate hardening: the original uses this file byte as a direct
        // index into the accessory slot array (verified at 0x14007FB6A, the
        // byte coming from 0x14007EE88) with no range check, so a value past
        // 254 reads the state that follows the array as if it were a slot
        // pointer. The port skips the panel refresh for such a value, so the
        // stream position does not change.
        // Defect B3-10.
        if (static_cast<int>(cur) < kModelSlotCount && accs[cur] != nullptr) {
            mdl::AccessoryRecord& accessory = *mdl::Accessory(accs[cur]);
            SendMessageA(GetDlgItem(main, panel::kAccessoryCombo), CB_SETCURSEL,
                         accessory.order, 0);
            const std::int32_t parentSlot = accessory.parentModel;
            if (parentSlot >= 0 && parentSlot < kModelSlotCount &&
                slots[parentSlot] != nullptr &&
                mdl::Mdl(slots[parentSlot])->boneCount > 0) {
                FillBoneCombo(GetDlgItem(main, panel::kAttachBoneCombo),
                              mdl::Mdl(slots[parentSlot]), UiUsesEnglishNames(s->EnglishUI()));
            }
            SyncAccessoryEditPanel(s);                                       // 0x456608
        }
    }

    return true;
}


// ---- 0x456617..0x45776E: config block + label_708 menu/checkbox run
// (the goto stays inside this function) ---------------------------------
static void LoadSceneV2_ConfigBlock(PmmV2LoadContext& ctx, int fd
#if !MMD_ORIGINAL_PROFILE
    , const plugins::background_identity::Mutation& projectScope, std::uint64_t expectedScene
#endif
) {
    auto* const s = ctx.s;
    HWND const main = ctx.main;
    PathResolutionWorkspace& paths = *ctx.paths;
    D3DRenderer* const wrap = ctx.wrap;
    unsigned char** const slots = ctx.slots;
    mdl::AccessoryRecord** const accs = ctx.accs;
    char* const text = ctx.text;
    char* const mbPath = ctx.mbPath;
    // ---- config block head (0x456617..0x4566CB) ---------------------------
    Rd(fd, &s->state.currentFrame, 4);
    {
        auto firstFrame = s->TimelineStartFrame();
        Rd(fd, &firstFrame, 4);
        timeline_scroll::Set(*s, firstFrame);
    }
    Rd(fd, &s->state.lastRegisteredFrame, 4);
    {
        HWND item = GetDlgItem(main, panel::kCurrentFrameEdit);
        SendMessageA(item, EM_SETSEL, 0, GetWindowTextLengthA(item));
        sprintf_s(text, 0x100, "%d",
                  s->state.currentFrame);
        SendMessageA(item, EM_REPLACESEL, 0,
                     reinterpret_cast<LPARAM>(text));
    }
    PostModelReload2(s);                                        // 0x40D940
    PostLanguageSweep(s);                                       // 0x42F1E0
    HandleWindowSize(s);                                        // 0x443300
    ApplyModelComboSelection(s);

    // register radios (0x4566DA..0x456924)
    //
    // MMS: control 490 is the merged select / box-select cycle button and 491
    // is the bone scale mode, so the original's per-mode BM_SETCHECK switch is
    // written by RefreshBoneModePanel instead of listing it twice.  The stored
    // byte keeps its meaning: 0 select, 1 box select, 2 none, 3 rotate, 4 move,
    // and 6 (this build's scale mode) applies the same way.
    std::int32_t savedEditMode = 0;
    Rd(fd, &savedEditMode, 4);                                  // 0x4566DA
    s->EditMode() = static_cast<ViewportEditMode>(savedEditMode);
    RefreshBoneModePanel(s);
    {
        unsigned char b = 0;
        Rd(fd, &b, 1);                                          // 0x45692B
        // Restore the reference mode into the app state, not just the two
        // checkboxes below.  BM_SETCHECK does not raise command 412, and that
        // command (command_control_400.cpp case 412) is the only place that
        // writes state.cameraReferenceMode, so without this line a v2 project
        // silently loads with the mode left at whatever was there before.
        // The v1 loader assigns the same field at pmm_load_v1.cpp:1217; this
        // assignment was missing here (defect CR-001).
        s->state.cameraReferenceMode = b;
        s->panOrbitEnabled = false;
        CheckDlgButton(main, panel::kPanOrbitCheckbox, BST_UNCHECKED);
        if (b == 1) {
            SendMessageA(GetDlgItem(main, panel::kCameraRefModelCheckbox), BM_SETCHECK, 1, 0);
            SendMessageA(GetDlgItem(main, panel::kCameraRefBoneCheckbox), BM_SETCHECK, 0, 0);
        } else if (b == 2) {
            SendMessageA(GetDlgItem(main, panel::kCameraRefModelCheckbox), BM_SETCHECK, 0, 0);
            SendMessageA(GetDlgItem(main, panel::kCameraRefBoneCheckbox), BM_SETCHECK, 1, 0);
        } else {
            SendMessageA(GetDlgItem(main, panel::kCameraRefModelCheckbox), BM_SETCHECK, 0, 0);
            SendMessageA(GetDlgItem(main, panel::kCameraRefBoneCheckbox), BM_SETCHECK, 0, 0);
        }
        Rd(fd, &b, 1);                                          // 0x4569E9
        s->state.playbackLoopEnabled = b ? 1 : 0;
        SendMessageA(GetDlgItem(main, 411), BM_SETCHECK, b ? 1 : 0, 0);
        Rd(fd, &b, 1);                                          // 0x456A41
        s->state.playbackReturnsToStartFrame = b ? 1 : 0;
        SendMessageA(GetDlgItem(main, 413), BM_SETCHECK, b ? 1 : 0, 0);
        Rd(fd, &b, 1);                                          // 0x456A99
        s->state.playbackStartsAtCurrentFrame = b ? 1 : 0;
        SendMessageA(GetDlgItem(main, 414), BM_SETCHECK, b ? 1 : 0, 0);
        std::int32_t playStartFrame = 0, playStopFrame = 0;
        Rd(fd, &playStartFrame, 4);                                         // 0x456AF4
        {
            HWND item = GetDlgItem(main, panel::kPlayStartFrameEdit);
            SendMessageA(item, EM_SETSEL, 0, GetWindowTextLengthA(item));
            sprintf_s(text, 0x100, "%d", playStartFrame);
            SendMessageA(item, EM_REPLACESEL, 0,
                         reinterpret_cast<LPARAM>(text));
        }
        Rd(fd, &playStopFrame, 4);                                         // 0x456B83
        {
            HWND item = GetDlgItem(main, panel::kPlayStopFrameEdit);
            SendMessageA(item, EM_SETSEL, 0, GetWindowTextLengthA(item));
            sprintf_s(text, 0x100, "%d", playStopFrame==0 ? -1 : playStopFrame);
            SendMessageA(item, EM_REPLACESEL, 0,
                         reinterpret_cast<LPARAM>(text));
        }
        ClearTimelineAndCurveDCs(s);                                           // 0x456C09
        Rd(fd, &b, 1);                                          // 0x456C16
        s->state.waveEnabled = b ? 1 : 0;
        pmm_io::ReadText(fd, mbPath, 0x100, 255);                                  // 0x456C43
        pmm_io::RestoreProjectAudio(*s, mbPath, ctx.projectDirectory, ctx.relocation);
        std::int32_t w1 = 0, w2 = 0, w3 = 0;
        Rd(fd, &w1, 4);                                         // 0x456C8C
        Rd(fd, &w2, 4);
        Rd(fd, &w3, 4);
        pmm_io::ReadText(fd, mbPath, 0x100, 255);                                  // 0x456CBF
        ResolveAnsiUserFile(reinterpret_cast<unsigned char*>(wrap),
                            mbPath,
                            s->AviBackgroundPath(),
                            0x100, paths);
        if (mbPath[0] != 0)
            LoadAviFile(s);    // 0x433250 (app-taking; path at +0x9E1EC)
        // AVI block (0x456D0D..0x456E25)
        if (s->AviBackgroundEnabled() == 1) {
            Rd(fd, &s->AviBackgroundEnabled(), 4);
            s->AviOffsetX() = w1;
            s->AviOffsetY() = w2;
            std::memcpy(&s->AviScale(), &w3, sizeof w3);
            if (s->AviBackgroundEnabled() == 1) {
                CheckMenuItem(GetMenu(main), 0xD8, 8);
                AviBgOverlayRefresh(s);
            } else {
                CheckMenuItem(GetMenu(main), 0xD8, 0);
            }
        } else {
            Rd(fd, &s->AviBackgroundEnabled(), 4);
            s->AviBackgroundEnabled() = 0;
            CheckMenuItem(GetMenu(main), 0xD8, 0);
            if (s->AviFrameReader() != nullptr) {
                AVIStreamGetFrameClose(s->AviFrameReader());
                s->AviFrameReader() = nullptr;
            }
            if (s->AviStream() != nullptr) {
                AVIStreamRelease(s->AviStream());
                s->AviStream() = nullptr;
            }
            if (s->AviFile() != nullptr) {
                AVIFileRelease(s->AviFile());
                s->AviFile() = nullptr;
            }
        }
        std::int32_t p1 = 0, p2 = 0, p3 = 0;
        Rd(fd, &p1, 4);                                         // 0x456E25
        Rd(fd, &p2, 4);
        Rd(fd, &p3, 4);
        pmm_io::ReadText(fd, mbPath, 0x100, 255);                                  // 0x456E58
#if !MMD_ORIGINAL_PROFILE
        Rd(fd, &b, 1);                                           // 0x456EAF
        wchar_t pictureRequest[256]{};
        const bool pictureResolved = mbPath[0] == 0 ||
            ResolveAnsiUserFile(reinterpret_cast<unsigned char*>(wrap), mbPath,
                               pictureRequest, 0x100, paths);
        float pictureScale = 0;
        std::memcpy(&pictureScale, &p3, sizeof p3);
        (void)LoadProjectBackgroundPicture(s, pictureRequest, p1, p2, pictureScale, b != 0, projectScope, expectedScene, !pictureResolved);
#else
        ResolveAnsiUserFile(reinterpret_cast<unsigned char*>(wrap),
                            mbPath,
                            s->PictureBackgroundPath(),
                            0x100, paths);
        s->PictureBackgroundEnabled() = 0;
        if (mbPath[0] != 0) LoadBackgroundPicture(s);   // 0x4337A0
        if (s->PictureBackgroundEnabled() != 0) {
            Rd(fd, &b, 1);                                      // 0x456EAF
            s->PictureBackgroundEnabled() = b ? 1 : 0;
            s->PictureOffsetX() = p1;
            s->PictureOffsetY() = p2;
            std::memcpy(&s->PictureScale(), &p3, sizeof p3);
            if (s->PictureBackgroundEnabled() != 0) {
                CheckMenuItem(GetMenu(main), 0xE9, 8);
                PicBgOverlayRefresh(s);
            } else {
                CheckMenuItem(GetMenu(main), 0xE9, 0);
            }
        } else {
            Rd(fd, &b, 1);                                      // 0x456F29
            s->PictureBackgroundEnabled() = 0;
            CheckMenuItem(GetMenu(main), 0xE9, 0);
        }
#endif
    }
    {
        unsigned char b = 0;
        const HWND owner =
            s->state.floatingWindow
                ? reinterpret_cast<HWND>(s->state.floatingWindow)
                : main;
        Rd(fd, &b, 1);                                          // 0x456F53
        if (b != 0) {
            s->FpsOverlayEnabled() = 1;
            CheckMenuItem(GetMenu(main), 0xD3, 8);
            SendMessageA(GetDlgItem(owner, panel::kInfoCheckbox), BM_SETCHECK, 1, 0);
        } else {
            s->FpsOverlayEnabled() = 0;
            CheckMenuItem(GetMenu(main), 0xD3, 0);
            SendMessageA(GetDlgItem(owner, panel::kInfoCheckbox), BM_SETCHECK, 0, 0);
        }
        Rd(fd, &b, 1);                                          // 0x456FEC
        if (b != 0) {
            s->GroundGridEnabled() = 1;
            CheckMenuItem(GetMenu(main), 0xD7, 8);
            SendMessageA(GetDlgItem(owner, panel::kCoordAxisCheckbox), BM_SETCHECK, 1, 0);
        } else {
            s->GroundGridEnabled() = 0;
            CheckMenuItem(GetMenu(main), 0xD7, 0);
            SendMessageA(GetDlgItem(owner, panel::kCoordAxisCheckbox), BM_SETCHECK, 0, 0);
        }
        Rd(fd, &b, 1);                                          // 0x45707D
        s->state.groundShadowEnabled = b ? 1 : 0;                // 0x918
        CheckMenuItem(GetMenu(main), 0xDD, b ? 8 : 0);
        Rd(fd, &s->state.fpsLimit, 4); // 0x4570CF
        {
            const float v = s->state.fpsLimit;
            if (v == 1000.0f) {
                CheckMenuItem(GetMenu(main), 0xEB, 0);
                CheckMenuItem(GetMenu(main), 0xEC, 0);
                CheckMenuItem(GetMenu(main), 0xEA, 8);
            } else if (v == 30.0f) {
                CheckMenuItem(GetMenu(main), 0xEA, 0);
                CheckMenuItem(GetMenu(main), 0xEC, 0);
                CheckMenuItem(GetMenu(main), 0xEB, 8);
            } else {
                CheckMenuItem(GetMenu(main), 0xEB, 0);
                CheckMenuItem(GetMenu(main), 0xEA, 0);
                CheckMenuItem(GetMenu(main), 0xEC, 8);
            }
        }
        std::int32_t sm = 0;
        Rd(fd, &sm, 4);                                         // 0x4571CF
        // The original reads the four bytes directly into app+0x9EB84.
        // Keeping the value only in a local makes the menu look correct but
        // leaves the renderer in mode 0, so accessories using screen.bmp see
        // a null screen texture instead of the previous-frame capture.
        s->state.captureMode = static_cast<std::uint32_t>(sm);
        switch (sm) {
            case 0:
                CheckMenuItem(GetMenu(main), 0xF3, 8);
                CheckMenuItem(GetMenu(main), 0xF4, 0);
                CheckMenuItem(GetMenu(main), 0xF5, 0);
                CheckMenuItem(GetMenu(main), 0xF6, 0);
                break;
            case 1:
                CheckMenuItem(GetMenu(main), 0xF3, 0);
                CheckMenuItem(GetMenu(main), 0xF4, 8);
                CheckMenuItem(GetMenu(main), 0xF5, 0);
                CheckMenuItem(GetMenu(main), 0xF6, 0);
                break;
            case 2:
                CheckMenuItem(GetMenu(main), 0xF3, 0);
                CheckMenuItem(GetMenu(main), 0xF4, 0);
                CheckMenuItem(GetMenu(main), 0xF5, 8);
                CheckMenuItem(GetMenu(main), 0xF6, 0);
                break;
            default:
                CheckMenuItem(GetMenu(main), 0xF3, 0);
                CheckMenuItem(GetMenu(main), 0xF4, 0);
                CheckMenuItem(GetMenu(main), 0xF5, 0);
                CheckMenuItem(GetMenu(main), 0xF6, 8);
                break;
        }
        // physics defaults + combos (0x45736C..0x4573FE)
        s->state.gravityNoiseEnabled = 0;
        s->state.gravityNoise = 10;
        s->state.gravityMagnitude = 9.8000002f;
        s->state.rigidBodyDisplayEnabled = 0;
        s->state.gravityX = 0.0f;
        s->state.gravityY = -1.0f;
        s->state.gravityZ = 0.0f;
        s->state.modelOutlineColorRed = 0;
        s->state.modelOutlineColorGreen = 0;
        s->state.modelOutlineColorBlue = 0;
        SendMessageA(GetDlgItem(main, panel::kMainComboNormal), CB_SETCURSEL, 0, 0);
        SendMessageA(GetDlgItem(main, panel::kBoneRegisterCombo), CB_SETCURSEL, 0, 0);
        // 0xA0B20 + shadow distance copies (0x45740E..0x457443)
        Rd(fd, &s->state.accessoryRenderSplitOrder, 4);
        Rd(fd, &s->ProjectedShadowAmbientIntensity(), 4);
        s->SetProjectedShadowAmbientRgb(s->ProjectedShadowAmbientIntensity());
        {
            unsigned char* m = slots[s->SelectedModelSlot()];
            if (m != nullptr && s->state.optflag[0] == 0 &&
                mdl::Mdl(m)->postLoadFlag2 != 0)
                SendMessageA(GetDlgItem(main, panel::kAddBlendCheckbox), BM_SETCHECK, 1, 0);
        }
        {
            const unsigned char cur = s->SelectedAccessorySlot();
            // Deliberate hardening: same file byte as above; the original only
            // tests the element for null (verified at 0x14007FB6A) and never
            // bounds the index, so a value past 254 dereferences the state that
            // follows the array as if it were a slot pointer. The port ignores
            // such a value, so the stream position does not change.
            // Defect B3-10.
            if (static_cast<int>(cur) < kModelSlotCount &&
                accs[cur] != nullptr &&
                mdl::Accessory(accs[cur])->additiveBlend != 0)
                SendMessageA(GetDlgItem(main, panel::kAccessoryAddBlendCheckbox), BM_SETCHECK, 1, 0);
        }
        Rd(fd, &b, 1);                                          // 0x4574DF
        if (b == 1) {
            s->state.projectedShadowBlendEnabled = 1;
            CheckMenuItem(GetMenu(main), 0xFE, 8);
        } else {
            s->state.projectedShadowBlendEnabled = 0;
        }
        unsigned char pmode = 0;
        Rd(fd, &pmode, 1);                                      // 0x457523
        // 0x457523 targets app+0xA0CC4 itself.  The upper bytes are already
        // zero in the original/default state; assign the complete dword here
        // so a previously loaded scene cannot leak stale physics mode bits.
        s->PlaybackPhysicsMode() = pmode;
        switch (pmode) {
            case 0:
                CheckMenuItem(GetMenu(main), 0x10D, 0);
                CheckMenuItem(GetMenu(main), 0x109, 0);
                CheckMenuItem(GetMenu(main), 0x10E, 0);
                CheckMenuItem(GetMenu(main), 0x110, 8);
                break;
            case 1:
                CheckMenuItem(GetMenu(main), 0x10D, 0);
                CheckMenuItem(GetMenu(main), 0x109, 8);
                CheckMenuItem(GetMenu(main), 0x10E, 0);
                CheckMenuItem(GetMenu(main), 0x110, 0);
                break;
            case 2:
                CheckMenuItem(GetMenu(main), 0x10D, 8);
                CheckMenuItem(GetMenu(main), 0x109, 0);
                CheckMenuItem(GetMenu(main), 0x10E, 0);
                CheckMenuItem(GetMenu(main), 0x110, 0);
                break;
            default:
                CheckMenuItem(GetMenu(main), 0x10D, 0);
                CheckMenuItem(GetMenu(main), 0x109, 0);
                CheckMenuItem(GetMenu(main), 0x10E, 8);
                CheckMenuItem(GetMenu(main), 0x110, 0);
                break;
        }
        // x64 twin: 255-slot walk (0xFF counter at 0x7FF7CB4A1131).
        // Apply the saved flags to Bullet before the first physics frame.
        // Position sync (0x4B22F0) cannot change a dynamic body to kinematic;
        // seeking the saved frame also skips notifications for unchanged flags.
        for (int i = 0; i < kModelSlotCount; ++i)               // 0x4576C7
            if (slots[i] != nullptr)
                ModelBonePhysicsModeApply(slots[i], s->PlaybackPhysicsMode());
        // physics reads (0x457713..0x45776E)
        Rd(fd, &s->state.gravityMagnitude, 4);
        Rd(fd, &s->state.gravityNoise, 4);
        Rd(fd, &s->state.gravityX, 4);
        Rd(fd, &s->state.gravityY, 4);
        Rd(fd, &s->state.gravityZ, 4);
        Rd(fd, &b, 1);                                          // 0x45775C
#ifdef MIKUMIKUSTUDIO_DIAG
        if (std::getenv("MIKUMIKUSTUDIO_TRACE_NOISE_OFF") != nullptr)
            std::fprintf(stderr, "noise byte file offset=%ld value=%d\n",
                         static_cast<long>(Tell(fd)), static_cast<int>(b));
#endif
        s->state.gravityNoiseEnabled = (b == 1) ? 1 : 0;
    }
}


// ---- 0x45777C..0x458112: selection + self-shadow tracks, model color
// sweep, camera parent re-register, 16 config dwords, optional per-model
// 0x4CCF0 block, _close --------------------------------------------------
static void LoadSceneV2_PhysicsTracksAndClose(PmmV2LoadContext& ctx, pmm_io::Input& input,
                                            unsigned char modelCount,
                                            const PmmModelLoadWorkspace* workspaces) {
    const int fd = input.Descriptor();
    auto* const s = ctx.s;
    HWND const main = ctx.main;
    unsigned char** const slots = ctx.slots;
    char* const lbText = ctx.lbText;
    mdl::GravityKey*& gravityKeys = ctx.gravityKeys;
    mdl::SelfShadowKey*& selfShadowKeys = ctx.selfShadowKeys;
    // gravity/physics track read (0x45777C..0x4579FA).  This is the
    // 36-byte app+0x380 table; using the 24-byte app+0x37C
    // self-shadow table) cross-contaminates both tracks and overruns its
    // record shape.
    {
        LogPmmModelStage(fd, "selection-track", 0, 0, gravityKeys);
        // Record shape (34 stream bytes) lives in pmm_io_common.hpp
        // ReadPmmGravityKey (v2-only track).
        ReadPmmGravityKey(fd, gravityKeys[0]);
        std::int32_t cnt = 0;
        Rd(fd, &cnt, 4);                                        // 0x457861
        LogPmmModelStage(fd, "selection-count", cnt, 0, gravityKeys);
        for (std::int32_t i = 0; i < cnt; ++i) {
            std::int32_t frame = 0;
            Rd(fd, &frame, 4);
            // Deliberate hardening: the original reads the frame number and
            // uses it directly as the record address with no comparison
            // (verified at 0x140081350), so a frame past the 10000-entry table
            // overwrites the state allocated next to it. The port discards the
            // record after consuming its bytes, so the stream position stays the
            // same.
            // Defect B3-02.
            if (frame < 0) throw std::runtime_error("Negative PMM key slot");
            if (!mdl::KeyPoolEnsure(gravityKeys, std::uint64_t(frame) + 1)) throw std::bad_alloc();
            s->GravityKeys() = gravityKeys;
            LogPmmModelStage(fd, "selection-frame", i, frame,
                             &gravityKeys[frame]);
            ReadPmmGravityKey(fd, gravityKeys[frame]);
        }
    }
    {
        unsigned char b = 0;                                    // 0x4579FA
        Rd(fd, &b, 1);
        s->state.selfShadowMode = b;
        s->state.selfShadowEnabled = (b != 0) ? 1 : 0;
    }
    Rd(fd, &s->state.physicsInterval, 4);   // 0x457A22
    selfShadowKeys[0].mode =
        static_cast<unsigned char>(s->state.selfShadowMode);
    selfShadowKeys[0].distance = s->state.physicsInterval;
    // self-shadow track read (0x457A4F..0x457BDE), 24-byte app+0x37C;
    // record shape lives in pmm_io_common.hpp ReadPmmSelfShadowKey.
    {
        ReadPmmSelfShadowKey(fd, selfShadowKeys[0]);
        std::int32_t cnt = 0;
        Rd(fd, &cnt, 4);                                        // 0x457AD4
        for (std::int32_t i = 0; i < cnt; ++i) {
            std::int32_t frame = 0;
            Rd(fd, &frame, 4);
            // Deliberate hardening: the original reads the frame number and
            // uses it as the record address without any bounds check
            // (verified at 0x14008163E), so a frame past the 10000-entry table
            // overwrites the state allocated next to it. The port discards the
            // record after consuming its bytes, leaving the stream position
            // unchanged.
            // Defect B3-02.
            if (frame < 0) throw std::runtime_error("Negative PMM key slot");
            if (!mdl::KeyPoolEnsure(selfShadowKeys, std::uint64_t(frame) + 1)) throw std::bad_alloc();
            s->ShadowKeys() = selfShadowKeys;
            ReadPmmSelfShadowKey(fd, selfShadowKeys[frame]);
        }
    }
    // model color sweep (0x457BEE..0x457C76)
    Rd(fd, &s->state.modelOutlineColorRed, 4);
    Rd(fd, &s->state.modelOutlineColorGreen, 4);
    Rd(fd, &s->state.modelOutlineColorBlue, 4);
    if (s->state.modelOutlineColorRed != 0 ||
        s->state.modelOutlineColorGreen != 0 ||
        s->state.modelOutlineColorBlue != 0) {
        // x64 twin: 255-slot color sweep (0xFF counter at 0x7FF7CB4A1792).
        for (int i = 0; i < kModelSlotCount; ++i)
            if (slots[i] != nullptr)
                SetModelColor(reinterpret_cast<MMDApp*>(slots[i]),
                          s->state.modelOutlineColorRed,
                          s->state.modelOutlineColorGreen,
                          s->state.modelOutlineColorBlue);
    }
    {
        unsigned char b = 0;
        Rd(fd, &b, 1);                                          // 0x457C80
        s->state.blackBackgroundEnabled = b ? 1 : 0;
        CheckMenuItem(GetMenu(main), 0x11A, b ? 8 : 0);
    }
    Rd(fd, &s->state.cameraParentModel, 4);        // 0x457CD2
    Rd(fd, &s->state.cameraParentBone, 4);
    // Deliberate hardening: the original checks only the sign (js at
    // 0x14008186F) and then loads the slot pointer from the 255-entry array
    // via `mov rcx, [r12+r11*8+0xbe8]` (0x140081871) and dereferences it with
    // no upper bound. The port treats a parent model outside 0..254 as having no
    // parent and leaves both the combo and the register list untouched, so the
    // stream position does not change.
    // Defect B3-08.
    if (s->state.cameraParentModel >= kModelSlotCount)
        s->state.cameraParentModel = -1;
    if (s->state.cameraParentModel >= 0) {
        SendMessageA(GetDlgItem(main, panel::kMainComboNormal), CB_SETCURSEL,
                     mdl::Mdl(slots[s->state.cameraParentModel])->comboSelIndex,
                     0);
    }
    RefillBoneRegisterCombo(s, s->state.cameraParentModel);       // 0x457D27
    SelectBoneCombo(GetDlgItem(main, panel::kBoneRegisterCombo), s->state.cameraParentBone);
    // 16 config dwords (0x457E79..0x457F60)
    Rd(fd, &s->state.cameraAttachmentBasis, 4);      // 0xA0438
    for (int i = 0; i < 15; ++i)
        Rd(fd, &s->state.cameraAttachmentBasis[1 + i], 4);      // 0xA043C..
    {
        unsigned char b = 0;
        Rd(fd, &b, 1);                                          // 0x457F6D
        if (b == 1) {
            s->state.followCameraEnabled = 1;       // 0x9ED98
            CheckMenuItem(GetMenu(main), 0xF7, 8);
            SendMessageA(GetDlgItem(main, panel::kFollowCameraCheckbox), BM_SETCHECK, 1, 0);
        } else {
            s->state.followCameraEnabled = 0;
            CheckMenuItem(GetMenu(main), 0xF7, 0);
            SendMessageA(GetDlgItem(main, panel::kFollowCameraCheckbox), BM_SETCHECK, 0, 0);
        }
        Rd(fd, &b, 1);                                          // 0x457FFD
        s->state.cameraAttachmentTransformSuppressed = (b == 1) ? 1 : 0;
        Rd(fd, &b, 1);                                          // 0x458018
        btRigidBody* const groundBody = s->Physics()->groundBody;
        if (b == 1) {
            CheckMenuItem(GetMenu(main), 0x11D, 8);
            s->state.floorVisible = 1;
            groundBody->setCollisionFlags(btCollisionObject::CF_STATIC_OBJECT);
        } else {
            CheckMenuItem(GetMenu(main), 0x11D, 0);
            s->state.floorVisible = 0;
            groundBody->setCollisionFlags(-1);
        }
    }
    {
        unsigned char b = 0;
        Rd(fd, &ctx.maxFrame, 4);                                   // 0x458098
        const int got = Rd(fd, &b, 1);                          // 0x4580A5
        if (got > 0 && b == 1) {
            for (unsigned char i = 0; i < modelCount; ++i) {
                unsigned char mslot = 0;
                Rd(fd, &mslot, 1);                              // 0x4580DB
                // Deliberate hardening: the original converts this file byte into
                // a record address with `add rdx, 0x96480` (the byte read is at
                // 0x140081CB4 and the address arithmetic at 0x140081CC4), with
                // no null check and no upper bound, so an empty or
                // out-of-range slot writes four bytes to memory that is not a
                // model record. The port stores the value in a local instead,
                // leaving the stream position unchanged.
                // Defect B3-09.
                if (static_cast<int>(mslot) < kModelSlotCount &&
                    slots[mslot] != nullptr) {
                    Rd(fd,
                       &mikumikustudio::mdl::Mdl(slots[mslot])
                            ->frameRegistrationSelection,
                       sizeof(std::int32_t));
                } else {
                    std::int32_t discardedSelection = 0;
                    Rd(fd, &discardedSelection, sizeof(discardedSelection));
                }
            }
        }
    }
#if MMD_ORIGINAL_PROFILE
    pmm_settings::Load(*s, fd);
#else
    std::vector<PmmModelAdaptation> adaptedModels;
    for (unsigned i = 0; i < modelCount; ++i) {
        const auto& workspace = workspaces[i];
        if (workspace.skipped || (workspace.displaysMatch && workspace.morphsMatch && workspace.boneGroupsMatch))
            continue;
        if (workspace.modelSlot < 0 || workspace.modelSlot >= kModelSlotCount || !s->ModelSlot(workspace.modelSlot))
            continue;
        PmmModelAdaptation adaptation;
        adaptation.slot = workspace.modelSlot;
        adaptation.remapBones = !workspace.displaysMatch;
        if (adaptation.remapBones) {
            // Copy values while the workspace owns the matching tables. The
            // extension loader never retains a pointer into this workspace.
            const auto boneCount = mdl::Mdl(s->ModelSlot(workspace.modelSlot))->boneCount;
            adaptation.boneIndices.reserve(static_cast<std::size_t>(workspace.displayCount));
            for (std::int32_t n = 0; n < workspace.displayCount; ++n) {
                const auto mapped = workspace.boneNameMap[n].mappedIndex;
                adaptation.boneIndices.push_back(mapped < 0 || static_cast<std::uint32_t>(mapped) >= boneCount ? 0 : mapped);
            }
        }
        adaptedModels.push_back(std::move(adaptation));
    }
    pmm_settings::Load(*s, fd, adaptedModels);
#endif
    input.Close();                                             // 0x458112

}


// ---- 0x458120..0x458F53: success tail - shadow-mode gate, light
// direction to the physics scene, window title, record post-processing
// (remap or reference removal), key-chain integrity boxes, combo 434,
// frame edit, record array free, repaint -------------------------------
static void LoadSceneV2_SuccessTail(PmmV2LoadContext& ctx,
                                  ModelWorkspaceOwner& workspaceOwner,
                                  unsigned char modelCount) {
    auto* const workspaces = workspaceOwner.Data();
    auto* const s = ctx.s;
    HWND const main = ctx.main;
    D3DRenderer* const wrap = ctx.wrap;
    unsigned char** const slots = ctx.slots;
    mdl::AccessoryRecord** const accs = ctx.accs;
    mdl::AccessoryKey** const accTracks = ctx.accTracks;
    char* const text = ctx.text;
    char* const lbText = ctx.lbText;
    wchar_t* const wndText = ctx.wndText;
    mdl::CameraKey*& cameraKeys = ctx.cameraKeys;
    // ---- success tail (0x458120..0x458F53) --------------------------------
    if (wrap->postProcessEnabled != 0) {
        RefreshSelfShadowPanel(s);                                           // 0x45813E
    } else {
        s->state.selfShadowEnabled = 0;
        s->state.selfShadowMode = 0;
    }
    CheckMenuItem(GetMenu(main), 0x117,
                  s->state.selfShadowEnabled != 0 ? 8 : 0);
    {
        unsigned char* m = slots[s->SelectedModelSlot()];
        if (m != nullptr && s->state.optflag[0] == 0 &&
            mdl::Mdl(m)->toonFlag != 0)
            SendMessageA(GetDlgItem(main, panel::kShadowCheckbox), BM_SETCHECK, 1, 0);
    }
    {  // light direction into the physics scene (0x4581D1..0x4582B6)
        float dir[3] = {s->state.gravityX,
                        s->state.gravityY,
                        s->state.gravityZ};
        auto& d3dxApi = d3dx::Get();
        if (d3dxApi.Load()) {
            // Preserve d3dx9_32's reciprocal-sqrt rounding.  For the unit
            // -Y vector it returns BF7FFFFF, while scalar sqrt/div returns
            // BF800000 and shifts all later Bullet gravity/RHS values.
            d3dxApi.vec3Normalize(dir, dir);
        } else {
            const double len =
                std::sqrt(static_cast<double>(dir[0]) * dir[0] +
                          static_cast<double>(dir[1]) * dir[1] +
                          static_cast<double>(dir[2]) * dir[2]);
            if (len > 0.0) {
                dir[0] = static_cast<float>(dir[0] / len);
                dir[1] = static_cast<float>(dir[1] / len);
                dir[2] = static_cast<float>(dir[2] / len);
            }
        }
        const float mag = s->state.gravityMagnitude;
        const float v[4] = {dir[0] * mag * 10.0f, dir[1] * mag * 10.0f,
                            dir[2] * mag * 10.0f, 0.0f};
        PhysicsScene* const physics = s->Physics();
        if (physics != nullptr && physics->world != nullptr) {
            physics->world->setGravity(btVector3(v[0], v[1], v[2]));
        }
    }
    SetProjectWindowTitle(main, s->EnvFileName());

    // record post-processing (0x458309..0x458996)
    for (unsigned char i = 0; i < modelCount; ++i) {
        PmmModelLoadWorkspace& workspace = workspaces[i];
        if (workspace.skipped == 0) {
            if (workspace.displaysMatch != 0) continue;  // table matched: identity map
            NameMapping* const boneMappings =
                workspace.boneNameMap;
            unsigned char* const remapModel = slots[workspace.modelSlot];
            // Deliberate hardening: the original remap sites test only the
            // translated value for a negative result (0x140082215,
            // 0x14008221D, 0x14008249F) and index the name-mapping table with
            // the file-supplied source index without any bound, so an
            // out-of-range source index reads outside the table and a
            // translated index past the target model's bone count addresses
            // the bone table out of range. The port reports 0, the remap's
            // not-found value, for both cases.
            // Defect RB-06.
            const auto remapBoneIndex = [&](std::int32_t sourceIndex) {
                if (sourceIndex < 0 || sourceIndex >= workspace.displayCount)
                    return 0;
                const std::int32_t mapped =
                    boneMappings[sourceIndex].mappedIndex;
                if (mapped < 0)
                    return 0;
                if (remapModel != nullptr &&
                    static_cast<std::uint32_t>(mapped) >=
                        mdl::Mdl(remapModel)->boneCount)
                    return 0;
                return mapped;
            };
            // remap display indices through the translation arrays
            for (int mi = 0; mi < kModelSlotCount; ++mi) {
                unsigned char* m = slots[mi];
                if (m == nullptr) continue;
                mdl::BoneOrderEntry* const selectors = mdl::BoneOrder(m);
                for (std::uint32_t r = 0; r < mdl::BoneOrderCount(m); ++r) {
                    mdl::BoneOrderEntry& selector = selectors[r];
                    if (selector.linkedModel == workspace.modelSlot) {
                        selector.linkedBone =
                            remapBoneIndex(selector.linkedBone);
                    }
                }
                mdl::DisplayKey* const displayKeys = mdl::DisplayKeys(m);
                for (std::size_t keyIndex = 0;
                     keyIndex < mdl::KeyPoolCapacity(displayKeys); ++keyIndex) {
                    mdl::BoneReference* const references =
                        mdl::SelectorStates(displayKeys[keyIndex]);
                    for (std::uint32_t k = 0; k < mdl::BoneOrderCount(m); ++k) {
                        mdl::BoneReference& reference = references[k];
                        if (reference.modelIndex == workspace.modelSlot) {
                            reference.boneIndex =
                                remapBoneIndex(reference.boneIndex);
                        }
                    }
                }
            }
            if (s->state.cameraParentModel == workspace.modelSlot) {
                s->state.cameraParentBone = remapBoneIndex(
                    s->state.cameraParentBone);
                SelectBoneCombo(GetDlgItem(main, panel::kBoneRegisterCombo), s->state.cameraParentBone);
            }
            for (std::size_t keyIndex = 0;
                 keyIndex < mdl::KeyPoolCapacity(cameraKeys); ++keyIndex) {
                mdl::CameraKey& key = cameraKeys[keyIndex];
                if (key.parentModel == workspace.modelSlot) {
                    key.parentBone = remapBoneIndex(key.parentBone);
                }
            }
            for (int ai = 0; ai < 255; ++ai) {
                if (accs[ai] == nullptr) continue;
                mdl::AccessoryRecord& accessory =
                    *mdl::Accessory(accs[ai]);
                if (accessory.parentModel == workspace.modelSlot) {
                    accessory.parentBone =
                        remapBoneIndex(accessory.parentBone);
                }
                auto* const keys = reinterpret_cast<mdl::AccessoryKey*>(
                    accTracks[ai]);
                for (std::size_t i = 0; i < mdl::KeyPoolCapacity(keys); ++i) {
                    if (keys[i].parentModel == workspace.modelSlot) {
                        keys[i].parentBone = remapBoneIndex(keys[i].parentBone);
                    }
                }
            }
        } else {
            // skipped model: gray menus + reference removal sweep
            EnableMenuItem(GetMenu(main), 0x120, 1);            // 0x45833E
            EnableMenuItem(GetMenu(main), 0x121, 1);
            for (int mi = 0; mi < kModelSlotCount; ++mi) {
                unsigned char* m = slots[mi];
                if (m == nullptr) continue;
                EnableMenuItem(GetMenu(main), 0x120, 0);
                EnableMenuItem(GetMenu(main), 0x121, 0);
                mdl::ModelRecord* const modelRecord = mdl::Mdl(m);
                if (modelRecord->comboSelIndex > workspace.displayOrder)
                    modelRecord->comboSelIndex -= 1;
                if (modelRecord->comboSelIndex2 > workspace.previousDisplayOrder)
                    modelRecord->comboSelIndex2 -= 1;
                mdl::BoneOrderEntry* const selectors = mdl::BoneOrder(m);
                for (std::uint32_t r = 0; r < mdl::BoneOrderCount(m); ++r) {
                    mdl::BoneOrderEntry& selector = selectors[r];
                    if (selector.linkedModel == workspace.modelSlot) {
                        selector.linkedModel = -1;
                        selector.linkedBone = 0;
                    }
                }
                mdl::DisplayKey* const displayKeys = mdl::DisplayKeys(m);
                for (std::size_t keyIndex = 0;
                     keyIndex < mdl::KeyPoolCapacity(displayKeys); ++keyIndex) {
                    mdl::BoneReference* const references =
                        mdl::SelectorStates(displayKeys[keyIndex]);
                    for (std::uint32_t k = 0; k < mdl::BoneOrderCount(m); ++k) {
                        mdl::BoneReference& reference = references[k];
                        if (reference.modelIndex == workspace.modelSlot) {
                            reference.modelIndex = -1;
                            reference.boneIndex = 0;
                        }
                    }
                }
            }
            if (s->state.cameraParentModel == workspace.modelSlot) {
                s->state.cameraParentModel = -1;
                s->state.cameraParentBone = 0;
                SendMessageA(GetDlgItem(main, panel::kMainComboNormal), CB_SETCURSEL, 0, 0);
                SendMessageA(GetDlgItem(main, panel::kBoneRegisterCombo), CB_RESETCONTENT, 0, 0);
            }
            for (std::size_t keyIndex = 0;
                 keyIndex < mdl::KeyPoolCapacity(cameraKeys); ++keyIndex) {
                mdl::CameraKey& key = cameraKeys[keyIndex];
                if (key.parentModel == workspace.modelSlot) {
                    key.parentModel = -1;
                    key.parentBone = 0;
                }
            }
            for (int ai = 0; ai < 255; ++ai) {
                if (accs[ai] == nullptr) continue;
                mdl::AccessoryRecord& accessory =
                    *mdl::Accessory(accs[ai]);
                if (accessory.parentModel == workspace.modelSlot) {
                    accessory.parentModel = -1;
                    accessory.parentBone = 0;
                }
                auto* const keys = reinterpret_cast<mdl::AccessoryKey*>(
                    accTracks[ai]);
                for (std::size_t i = 0; i < mdl::KeyPoolCapacity(keys); ++i) {
                    if (keys[i].parentModel == workspace.modelSlot) {
                        keys[i].parentModel = -1;
                        keys[i].visible = 0;
                    }
                }
            }
        }
    }
    // key-chain integrity checks (0x458996..0x458BB8)
    for (int mi = 0; mi < kModelSlotCount; ++mi) {
        unsigned char* m = slots[mi];
        if (m == nullptr) continue;
        mdl::DisplayKey* keys = mdl::DisplayKeys(m);
        keys[0].previous = 0;
        std::int32_t cur = static_cast<std::int32_t>(keys[0].next);
        if (cur != 0) {
            std::int32_t prev = 0;
            bool done = false;
            // Deliberate hardening: the original only compares the walked index
            // with prev and with zero (verified at 0x1400825DA and
            // 0x1400826D7), never with the pool size, so a corrupted next
            // field walks outside the display-key pool. This port stops the walk
            // at the first out-of-range index and takes the same chain-break
            // path, leaving the stream position and every valid chain unchanged.
            // Defect B3-13.
            while (cur > 0 &&
                   static_cast<std::size_t>(cur) < mdl::KeyPoolCapacity(keys) &&
                   static_cast<std::int32_t>(keys[cur].previous) == prev) {
                prev = cur;
                cur = static_cast<std::int32_t>(keys[cur].next);
                if (cur == 0) {
                    done = true;
                    break;
                }
            }
            if (!done) {
                const auto modelName=text_encoding::ModelLabel(*mdl::Mdl(m),UiUsesEnglishNames(s->EnglishUI()));
                const wchar_t* formats[]={L"モデル：%ls\n表示・IK・外親\n最後の有効なフレーム：%u",
                    L"Model: %ls\nDisplay / IK / external parent\nLast valid frame: %u",
                    L"模型：%ls\n显示／IK／外亲\n最后有效帧：%u"};
                wchar_t detail[1024]{};swprintf_s(detail,formats[s->EnglishUI()<=2?s->EnglishUI():1],modelName.c_str(),keys[prev].frame);
                ShowUiMessage(s,main,UiMessage::BrokenProjectKeyChain,MB_OK|MB_ICONWARNING,detail);
                keys[prev].next = 0;
            }
        }
    }
    for (int mi = 0; mi < kModelSlotCount; ++mi) {
        unsigned char* m = slots[mi];
        if (m == nullptr) continue;
        if (mdl::Mdl(m)->boneCount == 0) continue;
        mdl::BoneKey* keys = mdl::BoneKeys(m);
        // Runtime pool capacity, resolved once for the whole per-bone chain
        // repair below.
        const std::size_t boneKeyCapacity = mdl::BoneKeyCapacity(*mdl::Mdl(m));
        for (std::uint32_t b = 0; b < mdl::Mdl(m)->boneCount; ++b) {
            keys[b].previous = 0;
            std::int32_t cur = static_cast<std::int32_t>(keys[b].next);
            if (cur == 0) continue;
            // 0x458B80 reloads EAX from the bone-loop index before advancing
            // to the next root, so a root's first sparse key points to b.
            std::int32_t prev = b;
            bool done = false;
            // Deliberate hardening: the original code compares the walked index only
            // against prev and against zero (verified at 0x1400826D7) and never against
            // the bone-key pool size, so a corrupted next field walks outside the pool.
            // This port stops the walk at the first out-of-range index and takes the
            // same chain-break path, leaving the stream position and every valid chain
            // unchanged.
            // Defect B3-13.
            while (cur > 0 &&
                   static_cast<std::size_t>(cur) < boneKeyCapacity &&
                   static_cast<std::int32_t>(keys[cur].previous) == prev) {
                prev = cur;
                cur = static_cast<std::int32_t>(keys[cur].next);
                if (cur == 0) {
                    done = true;
                    break;
                }
            }
            if (!done) {
                LogPmmModelStage(-1, "display-chain-error", b, cur,
                                 reinterpret_cast<void*>(
                                     static_cast<std::uintptr_t>(prev)));
                // The iteration may now stop at an out-of-range index, so the
                // mismatching record is read only while it remains within the pool.
                // Defect B3-13.
                if (cur > 0 && static_cast<std::size_t>(cur) <
                                   boneKeyCapacity) {
                    LogPmmModelStage(-1, "display-chain-links",
                                     keys[cur].previous,
                                     keys[cur].next,
                                     reinterpret_cast<void*>(static_cast<
                                         std::uintptr_t>(keys[cur].frame)));
                }
                mikumikustudio::mdl::BoneRecord* bone = mdl::Bones(m) + b;
                // 0x458B49: the format argument and the chain cut both
                // use the EXPECTED-PREV record (iVar13's byte offset),
                // not the mismatching cur record.
                const bool english=UiUsesEnglishNames(s->EnglishUI());
                const auto modelName=text_encoding::ModelLabel(*mdl::Mdl(m),english);
                const auto boneName=text_encoding::BoneName(*bone,english);
                const wchar_t* formats[]={L"モデル：%ls\nボーン：%ls\n最後の有効なフレーム：%u",
                    L"Model: %ls\nBone: %ls\nLast valid frame: %u",
                    L"模型：%ls\n骨骼：%ls\n最后有效帧：%u"};
                wchar_t detail[1024]{};swprintf_s(detail,formats[s->EnglishUI()<=2?s->EnglishUI():1],modelName.c_str(),boneName.c_str(),keys[prev].frame);
                ShowUiMessage(s,main,UiMessage::BrokenProjectKeyChain,MB_OK|MB_ICONWARNING,detail);
                keys[prev].next = 0;
            }
        }
    }
    // combo 434 population (0x458BD3..0x458DF0)
    {
        const LRESULT sel =
            SendMessageA(GetDlgItem(main, panel::kMainComboModel), CB_GETCURSEL, 0, 0);
        SendMessageA(GetDlgItem(main, panel::kRegisterScopeCombo), CB_RESETCONTENT, 0, 0);
        if (sel == 0) {
            if (s->EnglishUI() != 0) {
                SendMessageA(GetDlgItem(main, panel::kRegisterScopeCombo), CB_ADDSTRING, 0,
                             reinterpret_cast<LPARAM>("camera"));
                SendMessageA(GetDlgItem(main, panel::kRegisterScopeCombo), CB_ADDSTRING, 0,
                             reinterpret_cast<LPARAM>("light"));
                SendMessageA(GetDlgItem(main, panel::kRegisterScopeCombo), CB_ADDSTRING, 0,
                             reinterpret_cast<LPARAM>("s shadow"));
                SendMessageA(GetDlgItem(main, panel::kRegisterScopeCombo), CB_ADDSTRING, 0,
                             reinterpret_cast<LPARAM>("gravity"));
            } else {
                SendMessageW(GetDlgItem(main, panel::kRegisterScopeCombo), CB_ADDSTRING, 0,
                             reinterpret_cast<LPARAM>(kWCamera));
                SendMessageW(GetDlgItem(main, panel::kRegisterScopeCombo), CB_ADDSTRING, 0,
                             reinterpret_cast<LPARAM>(kWLight));
                SendMessageW(GetDlgItem(main, panel::kRegisterScopeCombo), CB_ADDSTRING, 0,
                             reinterpret_cast<LPARAM>(kWSelfSh));
                SendMessageW(GetDlgItem(main, panel::kRegisterScopeCombo), CB_ADDSTRING, 0,
                             reinterpret_cast<LPARAM>(kWGravity));
            }
            const LRESULT n =
                SendMessageA(GetDlgItem(main, panel::kAccessoryCombo), CB_GETCOUNT, 0, 0);
            for (LRESULT i = 0; i < n; ++i) {
                wchar_t accessoryLabel[256]{};
                SendMessageW(GetDlgItem(main, panel::kAccessoryCombo), CB_GETLBTEXT,
                             static_cast<WPARAM>(i),
                             reinterpret_cast<LPARAM>(accessoryLabel));
                SendMessageW(GetDlgItem(main, panel::kRegisterScopeCombo), CB_ADDSTRING, 0,
                             reinterpret_cast<LPARAM>(accessoryLabel));
            }
            SendMessageA(GetDlgItem(main, panel::kRegisterScopeCombo), CB_SETCURSEL, 0, 0);
        } else {
            int found = 0;
        while (found < kModelSlotCount &&
               (slots[found] == nullptr ||
                    mdl::Mdl(slots[found])->comboSelIndex !=
                        static_cast<unsigned char>(sel)))
                ++found;
            if (found < kModelSlotCount) {
                s->SetSelectedModelSlot(static_cast<unsigned char>(found));
                PostLoadInit(slots[found]);                      // 0x49C850
            }
        }
    }
    // child window refresh + frame edit (0x458DF7..0x458E86)
    if (s->state.floatingWindow != 0) {
        RefreshSeparateWindowViewport(s);                                           // 0x4290F0
        InvalidateRect(
            reinterpret_cast<HWND>(s->state.floatingWindow),
            nullptr, FALSE);
    }
    {
        sprintf_s(text, 0x100, "%d", ctx.maxFrame);
        SetWindowTextA(
            GetDlgItem(s->state.floatingWindow
                           ? reinterpret_cast<HWND>(
                                 s->state.floatingWindow)
                           : main,
                       panel::kGotoFrameEdit),
            text);
    }
    if (s->state.optflag[0] != 0) {
        RefreshLightPanel(s);                                           // 0x411070
        PanelPaint(s);                                          // 0x414610
    }
    // record array free (0x458EB2..0x458F25)
    workspaceOwner.Close();
#if !MMD_ORIGINAL_PROFILE
    // Extension curves and the saved model selection are both ready here.
    SelectionReeval(s);
#endif
    InvalidateRect(main, nullptr, FALSE);                       // 0x458F36
    RelayoutSidebarControls(s);                                               // 0x442EB0
    s->PhysicsResetPending() = 1;                               // 0x458F43
    s->state.windowLayoutReady = 1;                // 0x458F4C

    // Resolve the tracked camera and its eye before the first paint, as the
    // tracking toggle does. ReloadModels alone retains the saved editor pan.
    // Keep free-view state and unregistered camera-panel edits intact.
    if (s->state.followCameraEnabled != 0 && s->CameraMode() == 0) {
        ReloadModels(s);
        ApplyCurrentCameraView(s);
    }
    s->ApplyTimelineLightState();
    TraceSceneLightState(s, "pmm-load-tail");
    PostViewRefresh(s);                                         // 0x40D130
}


#include "pmm_v2_preflight.inc"

}  // namespace

bool TryLoadSceneV2(MMDApp* app, pmm_io::Input& input, bool& replaced) {  // was Sub450000, VA 0x00450000
    const int fd = input.Descriptor();
    auto* s = app;
    PreflightV2(fd);
    PmmV2LoadContext ctx(app);
    if (!plugins::BeginProjectSceneReplacement(app)) throw std::runtime_error("history scene replacement refused");
#if !MMD_ORIGINAL_PROFILE
    plugins::CancelPictureGesture(*app);
    plugins::background_identity::Mutation mediaMutation(app, true, true);
#endif
    replaced = true;
    AcceptProjectSceneReplacement(app, input.CandidatePath());
    ctx.relocation = project_relocation::LoadScope::Accepted(*app);
#if !MMD_ORIGINAL_PROFILE
    const auto pictureProjectScene = app->SceneGeneration();
#endif
    pmm_settings::Reset(*app);
    input.EnableReadAhead();

    LoadSceneV2_DisposeAndHeader(ctx, fd);            // 0x450040..0x45044C

    // ---- model count / record array (0x45044E..0x4504B4) ----------------
    s->state.projectedShadowBlendEnabled = 0;                 // 0x450458
    Rd(fd, &s->SelectedModelSlot(), 1);                         // 0x45045F
    unsigned char modelCount = 0;
    Rd(fd, &modelCount, 1);                                     // 0x45046C
    ModelWorkspaceOwner workspaceOwner(modelCount);
    auto* const workspaces = workspaceOwner.Data();
    unsigned char modelIdx = 0;

    LogPmmModelStage(fd, "accessory-track-174-at-load-entry", 0, 0,
                     s->AccessoryKeys(174));
    LogPmmModelStage(fd, "overlay-buffer-at-load-entry", 0, 0,
                     s->OverlayVertices());

    if (modelCount != 0) {
        std::optional<model_load_ui::DeferredRefresh> deferUi;
        if (ctx.main && IsWindow(ctx.main)) deferUi.emplace(ctx.main);
        for (;;) {  // 0x4504BA
            if (!LoadSceneV2_ModelBlock(ctx, input, workspaceOwner, modelCount,
                                        modelIdx))
                return false;  // AbortV2Load already ran (0x45426C family)
            if (++modelIdx >= modelCount) break;                // 0x45410A
        }
    }

    LoadSceneV2_ReleaseTracks(ctx, fd, workspaces, modelIdx, modelCount);  // 0x454127..0x454213
    LoadSceneV2_ResetCombos(ctx);                       // 0x454230..0x454C8A
    LoadSceneV2_ReallocateTracks(ctx);                  // 0x454C9A..0x454DFB
    LoadSceneV2_CameraTrack(ctx, fd);                   // 0x454E07..0x455286
    LoadSceneV2_LightTrack(ctx, fd);                    // 0x455286..0x45593E
    if (!LoadSceneV2_AccessoryBlock(ctx, input)) {      // 0x45593E..0x456617
        // On the accessory abort path, the stream is closed and the app state is reset
        // (0x14007FE0C: _close + ResetAppState, followed by the epilogue);
        // execution never reaches the success tail, the only place that
        // releases the model phase's workspaces and the name/index mapping
        // arrays they hold (0x140082B20..0x140082B98). The original also
        // skips those releases on this exit, so this is a deliberate
        // deviation: the port releases the arrays here instead of leaking
        // them. HandleWindowSize is not called because the original does not
        // call it on this exit either; only the picker-cancel exit at
        // 0x14007FE21 calls it.
        // Defect B3-26.
        workspaceOwner.Close();
        return false;
    }
    LoadSceneV2_ConfigBlock(ctx, fd
#if !MMD_ORIGINAL_PROFILE
        , mediaMutation, pictureProjectScene
#endif
    );                                                 // 0x456617..0x45776E
    LoadSceneV2_PhysicsTracksAndClose(ctx, input, modelCount, workspaces);  // 0x45777C..0x458112
    if (!project_relocation::ConfirmRemainingProjectEffects(*s, ctx.main)) {
        AbortV2Load(s, input, workspaceOwner);
        return false;
    }
    LoadSceneV2_SuccessTail(ctx, workspaceOwner, modelCount);    // 0x458120..0x458F53
    native_mesh::ProjectOpened(app, app->EnvFileName());
    mmv4mms::ProjectOpened(app, app->EnvFileName());
    recent_projects::Record(app, app->EnvFileName());
    plugins::CommitProjectLoad(app);
    return true;
}

void LoadSceneV2(MMDApp* app, int fd) {
    pmm_io::Input input(fd);
    bool replaced = false;
    const auto layoutReady = app->WindowLayoutReady();
    project_relocation::LoadScope relocation(*app, project_relocation::LoadScope::FreezePath(app->EnvFileName()));
    try {
        if (relocation.Run([&] { return TryLoadSceneV2(app, input, replaced); }))
            relocation.Complete();
    } catch (const std::runtime_error&) {
        wchar_t path[_countof(app->state.envFileName)]{};
        wcsncpy_s(path, app->EnvFileName(), _TRUNCATE);
        {
            ScopedSceneMutation mutation(*app);
            if (!ReportInvalidProjectLoad(app, input, replaced, path))
                (void)RecoverSceneResetRefusal(app, false, false);
        }
        // The legacy entry has no shell identity guard. Drop the rejected
        // base directory and reopen the layout gate after a completed reset.
        if (replaced) {
            app->EnvFileName()[0] = L'\0';
            app->PathWorkspace().projectDirectory[0] = L'\0';
        }
        if (!app->sceneRecoveryPending) app->WindowLayoutReady() = layoutReady;
    } catch (const SceneResetRefused& refused) {
        // This entry owns only its input, not a caller-prepared plugin load
        // transaction; reuse the same bounded recovery and never let the
        // private signal escape.
        input.Close();
        (void)RecoverSceneResetRefusal(app, false, refused.restoreWindowSize);
    }
}

}  // namespace mikumikustudio
