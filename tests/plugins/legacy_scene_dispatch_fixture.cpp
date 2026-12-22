#include <Windows.h>
#include <mmsystem.h>
#include "legacy_scene_listener_probe.hpp"
#include <shellapi.h>
#include <io.h>
#include <fcntl.h>
#include <string>
#define MMDPLUGIN_D3DX9_HOOK
#include MMS_MMD_REFERENCE_HEADER
#include <memory>
#include <stdexcept>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <limits>
extern "C" __declspec(dllimport) int MMSNativeAutoDependency();

namespace {
// Exercise the actual reference-header import while the loader initializes the
// DLL, before any plugin factory or host scene callback can provide context.
const int providerVersionAtLoad = getMMDPluginVersion();
constexpr UINT probe = WM_APP + 0x511, command = WM_APP + 0x512;
constexpr UINT installEffect = WM_APP + 0x513;
constexpr UINT lightProbe = WM_APP + 0x518, lightCommand = 0x8620;
constexpr UINT boneProbe = WM_APP + 0x519, boneCommand = 0x8623;
constexpr UINT mixedPoseCommand = 0x8630;
constexpr UINT boneEditCommand = 0x8634;
constexpr UINT bonePoolCommand = 0x8640;
constexpr UINT morphPoolProbe = WM_APP + 0x520, morphPoolCommand = 0x8650;
constexpr UINT morphPoseCommand = 0x8670;
constexpr UINT growthProbe = WM_APP + 0x521, growthCommand = 0x8680;
constexpr UINT displayProbe = WM_APP + 0x522, displayCommand = 0x8690;
constexpr UINT globalKeyProbe = WM_APP + 0x51a;
constexpr UINT cameraProbe = WM_APP + 0x51b, cameraCommand = 0x8626;
constexpr UINT viewFlagProbe = WM_APP + 0x51c;
mmp::MMDMainData* cached = nullptr;
mmp::BoneCurrentData* cachedBones = nullptr;
void Event(int event, const void* value = nullptr) {
    const auto callback = reinterpret_cast<void(__cdecl*)(int, const void*)>(
        GetProcAddress(GetModuleHandleW(nullptr), "MMSSceneDispatchEvent"));
    if (callback) callback(event, value);
}
__declspec(noinline) mmp::MMDMainData* Root() { return mmp::getMMDMainData(); }
mmp::MMDMainData& RequireRoot() {
    auto* root = Root();
    if (!root || !root->model_data[1] || !root->model_data[1]->bone_current_data)
        throw std::runtime_error("reference scene getter unavailable");
    return *root;
}
unsigned char* SecondMorphWeight(mmp::MMDModelData& model) {
    // Only the DLL's isolated reference view has this opaque morph layout.
    if (!model.morph_data || model.morph_count < 2) throw std::runtime_error("missing second morph");
    return static_cast<unsigned char*>(model.morph_data) + 0xC0 + 0x38;
}
void Edit(mmp::MMDMainData& root) {
    root.camera_pos.x += 3;
    root.model_data[1]->bone_current_data[0].keyframe_position.x += 2;
    root.model_data[1]->bone_edited[0] = 1;
    auto* weight = SecondMorphWeight(*root.model_data[1]);
    float value; std::memcpy(&value, weight, sizeof(value)); value += .25f;
    std::memcpy(weight, &value, sizeof(value));
}
HWND effectWindow = nullptr;
int effectMode = 0;
bool insideEffect = false;
mmp::HookEffectGetDescPF originalDescription = nullptr;
bool TrackValues(const mmp::MMDModelData& model, bool advanced) {
    return model.bone_count == 2 && model.morph_count == 3 &&
        model.keyframe_slot_cursor == (advanced ? 4 : -7) &&
        model.configuration_keyframe && model.configuration_keyframe[0].next_index == 1 &&
        model.configuration_keyframe[1].frame_number == 36 && model.configuration_keyframe[1].is_visible == 1 &&
        model.display_keyframe_cursor == (advanced ? 1 : 0) &&
        static_cast<unsigned char>(model.config_kf_scan_pending) == (advanced ? 0 : 0x83) &&
        model.bone_kf_node_indices && model.bone_kf_valid &&
        model.morph_keyframe_cursor && model.morph_chain_active_flags &&
        model.bone_kf_node_indices[0] == 0 && static_cast<unsigned char>(model.bone_kf_valid[0]) == (advanced ? 0 : 0x81) &&
        model.bone_kf_node_indices[1] == (advanced ? 1 : -1) && !model.bone_kf_valid[1] &&
        model.morph_keyframe_cursor[0] == 0 && model.morph_chain_active_flags[0] == (advanced ? 0 : 1) &&
        model.morph_keyframe_cursor[1] == 1 && !model.morph_chain_active_flags[1] &&
        model.morph_keyframe_cursor[2] == (advanced ? 3 : 2) &&
        static_cast<unsigned char>(model.morph_chain_active_flags[2]) == (advanced ? 0 : 0x82);
}
HRESULT WINAPI SceneDescription(ID3DXEffect* effect, D3DXEFFECT_DESC* description) {
    if (effectMode == 10) {
        // One worker, two calls. The UI publishes while the first call is pinned.
        static mmp::MMDMainData* workerRoot = nullptr;
        if (!workerRoot) {
            workerRoot = &RequireRoot();
            if (workerRoot == cached || !TrackValues(*workerRoot->model_data[1], false))
                throw std::runtime_error("invalid first worker playback sample");
            Event(10, workerRoot);
            if (Root() != workerRoot || !TrackValues(*workerRoot->model_data[1], false))
                throw std::runtime_error("in-flight worker playback sample changed");
        } else {
            // Check the cached root before calling the getter again. Attempt
            // only read-only track edits, without any ordinary pose changes.
            auto& model = *workerRoot->model_data[1];
            if (!TrackValues(model, true) || Root() != workerRoot)
                throw std::runtime_error("cached worker root missed the next playback sample");
            model.bone_kf_node_indices[1] = 0;
            model.bone_kf_valid[1] = 1;
            model.morph_keyframe_cursor[2] = 0;
            model.morph_chain_active_flags[2] = 1;
            model.display_keyframe_cursor = 0;
            model.config_kf_scan_pending = 1;
            model.keyframe_slot_cursor = 99;
            model.configuration_keyframe[1].frame_number = 77;
        }
        return originalDescription(effect, description);
    }
    auto& root = RequireRoot(); Event(10, &root); Edit(root);
    if (effectMode == 2) throw std::runtime_error("effect scene fixture");
    if (effectMode == 3) {
        if (SendMessageW(effectWindow, probe, 1, 0) != 0x701) throw std::runtime_error("effect nested window refused");
        Event(9, &root);
    }
    if (effectMode == 4) ++root.now_frame;
    if (effectMode == 5) {
        Event(50);
        if (Root()) throw std::runtime_error("effect stop did not cancel getter");
        Event(51, cached);
    }
    if (effectMode == 7 && !insideEffect) {
        insideEffect = true;
        const auto result = effect->GetDesc(description);
        insideEffect = false;
        if (result != S_OK) throw std::runtime_error("recursive effect call failed");
        Event(9, &root);
    }
    if (effectMode == 9) {
        SendMessageW(effectWindow, probe, 5, 0);
        if (Root()) throw std::runtime_error("nested window stop did not cancel effect getter");
        Event(51, cached);
    }
    return originalDescription(effect, description);
}
// Exercise the public SDK wrappers for the lifetime of one fixture object.
// The plugin's own window callback leaves the payload for the host to read.
struct FileBindings {
    inline static FileBindings* active = nullptr;
    mmp::WinAPIHooker<decltype(&DragQueryFileW)> query;
    mmp::WinAPIHooker<decltype(&DragFinish)> finish;

    const bool throwOnRead;
    const bool stopOnRead;
    explicit FileBindings(const wchar_t* mode)
        : throwOnRead(!std::wcscmp(mode, L"file-throw")), stopOnRead(!std::wcscmp(mode, L"file-stop")) {
        query.hook("shell32.dll", "DragQueryFileW", ReadPath);
        finish.hook("shell32.dll", "DragFinish", Finish);
        active = this;
    }
    ~FileBindings() { active = nullptr; }

    static UINT WINAPI ReadPath(HDROP drop, UINT index, LPWSTR file, UINT capacity) {
        const UINT length = active->query(drop, index, file, capacity);
        const wchar_t* expected[] = {L"C:\\資料\\α.raw", L"D:\\素材\\第二.dat"};
        const bool valid = index < 2 && file && capacity > length && length == std::wcslen(expected[index]) &&
                           std::wmemcmp(file, expected[index], length + 1) == 0;
        Event(valid ? 55 + int(index) : 58, drop);
        if (valid && index == 0 && (active->throwOnRead || active->stopOnRead)) {
            // Verify the DLL and its client survive both a nested Stop and
            // exception unwinding while the SDK callback is still on the stack.
            struct OnExit {
                HDROP handle;
                ~OnExit() { Event(51, handle); }
            } onExit{drop};
            if (active->throwOnRead) throw std::runtime_error("file query fixture");
            Event(50);
        }
        return length;
    }
    static void WINAPI Finish(HDROP drop) {
        Event(57, drop);
        active->finish(drop);
    }
};

struct SaveBindings {
    inline static SaveBindings* active = nullptr;
    mmp::WinAPIHooker<decltype(&_wsopen_s)> open;
    mmp::WinAPIHooker<decltype(&_write)> write;
    mmp::WinAPIHooker<decltype(&_close)> close;
    const std::wstring mode;
    const DWORD thread = GetCurrentThreadId();
    bool ownsVirtual = false;
    explicit SaveBindings(const wchar_t* test) : mode(test) {
        open.hook("msvcr90.dll", "_wsopen_s", Open);
        if (mode != L"save-observe") write.hook("msvcr90.dll", "_write", Write);
        close.hook("msvcr90.dll", "_close", Close);
        active = this;
        if (mode == L"save-owners") Event(66, &ownsVirtual);
        if (mode != L"save-observe") Event(64, reinterpret_cast<const void*>(&ResetWrite));
    }
    ~SaveBindings() { active = nullptr; }
    static void __cdecl ResetWrite() { active->write.reset(); }

    static errno_t __cdecl Open(int* fd, const wchar_t* path, int flags, int sharing, int access) {
        const auto* name = std::wcsrchr(path, L'\\');
        Event(name && !std::wcscmp(name + 1, L"project.pmm") && flags == 0x8301 &&
              sharing == 0x40 && access == 0x80 && GetCurrentThreadId() == active->thread ? 60 : 63);
        if (active->mode == L"save-redirect") {
            const auto alternate = std::wstring(path) + L".alternate";
            return active->open(fd, alternate.c_str(), flags, sharing, access);
        }
        if (active->mode == L"save-owners") {
            // The outer client forwards and the inner one claims the same
            // sentinel both know. Only the claimant may receive its bytes.
            if (!active->ownsVirtual) return active->open(fd, path, flags, sharing, access);
            *fd = -1;
            return 0;
        }
        if (active->mode == L"save-divert" || active->mode == L"save-fallback") {
            *fd = -1;
            int other = -1;
            const auto auxiliary = std::wstring(path) + L".aux";
            if (active->open(&other, auxiliary.c_str(), flags, sharing, access) ||
                other < 0 || active->close(other)) Event(63);
            return 0;
        }
        return active->open(fd, path, flags, sharing, access);
    }
    static int __cdecl Write(int fd, const void* bytes, unsigned count) {
        Event(count >= 30 && !std::memcmp(bytes, "Polygon Movie maker 000", 23) &&
              GetCurrentThreadId() == active->thread ? 61 : 63, reinterpret_cast<const void*>(&ResetWrite));
        Event(65, &count);
        if (active->mode == L"save-owners" && !active->ownsVirtual) Event(63);
        if ((active->ownsVirtual || active->mode == L"save-divert") && fd == -1) return int(count);
        if (active->mode == L"save-throw") throw std::runtime_error("project stream");
        if (active->mode == L"save-stop") Event(50);
        if (active->mode == L"save-short") {
            active->write(fd, bytes, count - 1);
            return int(count); // False success must not publish a short stage.
        }
        return active->write(fd, bytes, count);
    }
    static int __cdecl Close(int fd) {
        Event(GetCurrentThreadId() == active->thread ? 62 : 63);
        if (active->mode == L"save-owners" && !active->ownsVirtual) Event(63);
        if ((active->ownsVirtual || active->mode == L"save-divert") && fd == -1) return 0;
        const auto result = active->close(fd);
        if (active->mode == L"save-close") throw std::runtime_error("after close");
        return result;
    }
};

struct Plugin final : MMDPluginDLL3 {
    std::unique_ptr<SaveBindings> save;
    std::unique_ptr<FileBindings> files;
    Plugin() {
        cached = &RequireRoot(); cachedBones = cached->model_data[1]->bone_current_data;
        Event(1, cached);
        wchar_t fileMode[16]{};
        const DWORD length = GetEnvironmentVariableW(L"MMS_TEST_SCENE_FILE_SDK", fileMode, 16);
        if (length && length < 16) {
            if (!std::wcsncmp(fileMode, L"save-", 5)) save = std::make_unique<SaveBindings>(fileMode);
            else files = std::make_unique<FileBindings>(fileMode);
        }
        if (GetEnvironmentVariableW(L"MMS_TEST_SCENE_FACTORY_WRITE", nullptr, 0)) Edit(*cached);
        if (GetEnvironmentVariableW(L"MMS_TEST_SCENE_FACTORY_THROW", nullptr, 0)) throw std::runtime_error("factory fixture");
    }
    const char* getPluginTitle() const override {
        auto& root = RequireRoot(); Event(3, &root);
        if (GetEnvironmentVariableW(L"MMS_TEST_SCENE_TITLE_WRITE", nullptr, 0)) Edit(root);
        return "scene getter fixture";
    }
    void start() override {
        if (providerVersionAtLoad != 40 || getMMDPluginVersion() != 40)
            throw std::runtime_error("reference provider version import mismatch");
        Event(2, &RequireRoot());
    }
    void stop() override {
        Event(4, &RequireRoot());
        cached->camera_pos.x = 99;
        if (GetEnvironmentVariableW(L"MMS_TEST_SCENE_STOP_THROW", nullptr, 0)) throw std::runtime_error("stop fixture");
    }
    ~Plugin() override { Event(5, Root()); if (cached) cached->camera_pos.x = 100; }
    void BeginScene() override {
        auto& root = RequireRoot(); root.camera_pos.x += 5; Event(8, &root);
    }
    void GetMsgProc(int, MSG* message) override {
        if (message->message == WM_DROPFILES) Event(52, reinterpret_cast<HDROP>(message->wParam));
    }
    void WndProc(CWPSTRUCT* message) override {
        if (message->message == WM_DROPFILES) Event(53, reinterpret_cast<HDROP>(message->wParam));
        if (message->message == probe && message->wParam != 6) Event(7, &RequireRoot());
    }
    std::pair<bool, LRESULT> WndProc(HWND window, UINT message, WPARAM wp, LPARAM lp) override {
        if (message == WM_APP + 0x522)
            return {true, TrackValues(*RequireRoot().model_data[1], wp != 0) ? 0x732 : 0};
        if (message == WM_APP + 0x51f) {
            const auto& root = RequireRoot();
            if (!root.camera_mode || root.keyframe_drag_mode ||
                root.mouse_x != static_cast<short>(LOWORD(lp)) || root.mouse_y != static_cast<short>(HIWORD(lp)) ||
                !root.camera_key_frame || !root.light_keyframe_list || !root.shadow_keyframe_list || !root.gravity_keyframe_list)
                return {true, -1};
            return {true, 0x20 | (root.marquee_active ? 16 : 0) |
                (root.camera_key_frame[0].selected ? 1 : 0) | (root.light_keyframe_list[0].selected ? 2 : 0) |
                (root.shadow_keyframe_list[0].selected ? 4 : 0) | (root.gravity_keyframe_list[0].selected ? 8 : 0)};
        }
        if (files && message == WM_APP + 0x51d) {
            if (wp == 1) {
                files->query.hook("shell32.dll", "DragQueryFileW", FileBindings::ReadPath);
            } else if (wp == 2) {
                files.reset();
                files = std::make_unique<FileBindings>(L"file-sdk");
            } else {
                files->query.reset();
            }
            return {true, 0x709};
        }
        if (message == WM_DROPFILES) {
            const auto drop = reinterpret_cast<HDROP>(wp);
            Event(54, drop);
            if (files) return {false, 0};
            wchar_t first[64]{}, second[64]{};
            if (DragQueryFileW(drop, UINT(-1), nullptr, 0) != 2 ||
                !DragQueryFileW(drop, 0, first, 64) || !DragQueryFileW(drop, 1, second, 64) ||
                std::wcscmp(first, L"C:\\資料\\α.raw") || std::wcscmp(second, L"D:\\素材\\第二.dat"))
                throw std::runtime_error("drop paths changed in transit");
            if (!GetPropW(window, L"MMSFixtureConsumeDrop")) return {false, 0};
            DragFinish(drop);
            return {true, 0x708};
        }
        if (message == WM_APP + 0x515) {
            auto& root = RequireRoot();
            root.light_direction.x = -.27f; root.light.ambient[0] = .75f;
            root.light.direction[1] = -2.f; root.light.diffuse[2] = 10.f;
            return {true, 0x704};
        }
        if (message == WM_APP + 0x514) {
            auto& root = RequireRoot();
            auto* target = SecondMorphWeight(*root.model_data[1]);
            const float value = .53f; std::memcpy(target, &value, sizeof(value));
            return {true, 0x703};
        }
        if (message == installEffect) {
            effectWindow = window; effectMode = int(wp);
            originalDescription = mmp::HookEffectGetDesc(reinterpret_cast<ID3DXEffect*>(lp), SceneDescription);
            return {true, originalDescription ? 0x702 : 0};
        }
        if (message == WM_COMMAND && LOWORD(wp) == command) wp = 1;
        else if (message != probe) return {false, 0};
        if (wp == 6) {
            cached->camera_pos.x += 3; cachedBones[0].keyframe_position.x += 2;
            cached->model_data[1]->bone_edited[0] = 1;
            return {true, 0x701};
        }
        auto& root = RequireRoot();
        if (&root != cached) throw std::runtime_error("root moved between callbacks");
        if (wp == 0) {
            cachedBones = root.model_data[1]->bone_current_data;
            Event(6, cachedBones); return {true, LRESULT(root.camera_pos.x * 100)};
        }
        Edit(root);
        if (wp == 2) throw std::runtime_error("window callback fixture");
        if (wp == 3) {
            if (SendMessageW(window, probe, 1, 0) != 0x701) throw std::runtime_error("nested callback refused");
            Event(9, &root);
        }
        if (wp == 4) ++root.now_frame;
        if (wp == 5) {
            Event(50);
            if (Root()) throw std::runtime_error("stop did not withdraw active getter");
            Event(51, cached);
        }
        return {true, 0x701};
    }
};

bool OrdinaryProbe() { return GetEnvironmentVariableW(L"MMS_TEST_ORDINARY_GETTER", nullptr, 0) != 0; }

// Some original plugins cache the getter result without checking for null.
struct StartupGetterPlugin final : MMDPluginDLL3 {
    const bool atStart;
    explicit StartupGetterPlugin(bool delayed) : atStart(delayed) {
        if (!atStart) Cache();
    }
    void Cache() { cached = Root(); Event(cached ? 1 : 0); }
    const char* getPluginTitle() const override { return "startup getter probe"; }
    void start() override { Event(2); if (atStart) Cache(); }
    void stop() override { Event(4); }
    ~StartupGetterPlugin() override { Event(5); }
};

struct OrdinaryGetterPlugin final : MMDPluginDLL3 {
    mmp::MMDMainData* main = nullptr;
    const mmp::MMDModelData::MorphKeyFrame* initialMorphPool = nullptr;
    const mmp::BoneKeyFrameData* initialBonePool = nullptr;
    const void* model = nullptr;
    float camera = 0;
    bool lighting = false;
    bool cameraPose = false;
    bool bones = false;
    bool mixedPose = false;
    bool keys = false;
    bool insertKeys = false;
    bool restructureKeys = false;
    bool keyFlags = false;
    bool globalKeys = false;
    int startupBatches = 0;
    std::wstring startupPaths;
    const char* getPluginTitle() const override { return "ordinary scene getter probe"; }
    void start() override {
        globalKeys = GetEnvironmentVariableW(L"MMS_TEST_ORDINARY_GLOBAL_KEYS", nullptr, 0) != 0;
        if (GetEnvironmentVariableW(L"MMS_TEST_ORDINARY_CAMERA", nullptr, 0)) {
            cameraPose = reserveWM_APP_ID(cameraCommand, cameraCommand + 4);
            if (!cameraPose) throw std::runtime_error("cannot reserve ordinary camera commands");
        }
        if (GetEnvironmentVariableW(L"MMS_TEST_ORDINARY_LIGHTING", nullptr, 0)) {
            lighting = reserveWM_APP_ID(lightCommand, lightCommand + 2);
            if (!lighting) throw std::runtime_error("cannot reserve ordinary light commands");
        }
        insertKeys = GetEnvironmentVariableW(L"MMS_TEST_ORDINARY_BONE_INSERT", nullptr, 0) != 0;
        restructureKeys = GetEnvironmentVariableW(L"MMS_TEST_ORDINARY_BONE_RESTRUCTURE", nullptr, 0) != 0;
        keyFlags = GetEnvironmentVariableW(L"MMS_TEST_ORDINARY_BONE_KEY_FLAGS", nullptr, 0) != 0;
        keys = insertKeys || restructureKeys || keyFlags ||
            GetEnvironmentVariableW(L"MMS_TEST_ORDINARY_BONE_KEYS", nullptr, 0) != 0;
        if (keys || GetEnvironmentVariableW(L"MMS_TEST_ORDINARY_BONES", nullptr, 0)) {
            bones = reserveWM_APP_ID(boneCommand, boneCommand + 2);
            if (!bones) throw std::runtime_error("cannot reserve ordinary bone commands");
            if (!keys && GetEnvironmentVariableW(L"MMS_TEST_ORDINARY_MIXED_POSE", nullptr, 0)) {
                mixedPose = reserveWM_APP_ID(mixedPoseCommand, boneEditCommand + 4);
                if (!mixedPose || !reserveWM_APP_ID(bonePoolCommand, bonePoolCommand + 7) ||
                    !reserveWM_APP_ID(morphPoolCommand, morphPoolCommand + 16) ||
                    !reserveWM_APP_ID(morphPoseCommand, morphPoseCommand + 8) ||
                    !reserveWM_APP_ID(growthCommand, growthCommand + 3) ||
                    !reserveWM_APP_ID(displayCommand, displayCommand + 16))
                    throw std::runtime_error("cannot reserve mixed pose and key pool commands");
            }
        }
    }
    std::pair<bool, LRESULT> EditBonePool(UINT action) {
        auto& root = RequireRoot();
        auto& model = *root.model_data[1];
        auto* pool = model.bone_keyframe_pool;
        if (root.camera_mode || model.bone_count != 2 || !pool) return {true, 0x710};
        auto& flags = model.bone_keyframe_slot_flags;
        auto& head = pool[1];
        auto& first = pool[2];
        auto& second = pool[3];
        switch (action) {
        case 0: // Both tail slots belong to the second bone.
            if (head.next || flags[2] || flags[3]) return {true, 0x710};
            first = second = head;
            head.next = 2;
            first.prev = 1; first.next = 3; first.frame_no = 9; first.position[0] = 1.f;
            second.prev = 2; second.frame_no = 18; second.position[0] = 2.f;
            flags[2] = flags[3] = 1;
            break;
        case 1:
            first.position[0] = 3.25f;
            first.rotation[1] = .6f; first.rotation[3] = .8f;
            first.interpolation[2][3] = 96;
            first.physics_disabled = 1;
            break;
        case 2:
            first.selected = 1;
            break;
        case 3: // Move the existing slot across its successor.
            head.next = 3;
            second.prev = 1; second.next = 2;
            first.prev = 3; first.next = 0; first.frame_no = 21;
            break;
        case 4:
            second.next = 0;
            first = {};
            flags[2] = 0;
            break;
        case 5:
            if (flags[2] || !flags[3] || second.next) return {true, 0x710};
            first = second;
            first.frame_no = 24; first.prev = 3; first.position[0] = 4.5f;
            second.next = 2;
            flags[2] = 1;
            break;
        case 6:
        case 7:
            second.position[0] = 99.f;
            if (action == 6) flags[3] = 0; // Claim the edited, still linked slot is free.
            else flags[2] = 1; // Claim an empty slot without adding a key.
            break;
        }
        return {true, 0x731};
    }
    std::pair<bool, LRESULT> DisplayPool(UINT message, WPARAM command) {
        auto& root = RequireRoot();
        auto& model = *root.model_data[1];
        if (root.camera_mode || model.ik_count != 1 || model.external_parent_bone_count != 1 ||
            !model.configuration_keyframe) return {true, 0x710};
        auto& key = model.configuration_keyframe[0];
        if (key.frame_number || key.pre_index || key.next_index || !key.ik_enabled_flags || !key.relation_setting)
            return {true, 0x710};
        auto& ik = key.ik_enabled_flags[0];
        auto& parent = key.relation_setting[0];
        if (message == displayProbe) {
            if (!command) {
                const auto byte = [](int value) { return std::uint64_t(std::uint8_t(value)); };
                return {true, LRESULT(byte(key.is_visible) | (byte(ik) << 8) |
                    (byte(parent.parent_model_index) << 16) | (byte(parent.parent_bone_index) << 24) |
                    (byte(key.is_selected) << 32))};
            }
            // A handled callback alone cannot authorize a write.
            key.is_visible = !key.is_visible;
            return {true, 0x731};
        }
        const auto action = LOWORD(command) - displayCommand;
        if (action == 0) key.is_visible = 0;
        else if (action == 1) ik = 0;
        else if (action == 2) parent = {-2,0};
        else if (action == 3) parent = {3,1};
        else {
            // Include a valid change in every rejected request. Any partial
            // publication is visible in both the next getter and the journal.
            key.is_visible = 1;
            ik = 1;
            parent = {-1,-1};
            switch (action) {
            case 4: break;
            case 5: key.frame_number = 9; break;
            case 6: key.pre_index = 1; break;
            case 7: key.next_index = 1; break;
            case 8: key.is_selected ^= 1; break;
            case 9: ik = 2; break;
            case 10: parent.parent_model_index = -3; break;
            case 11: key.relation_setting = nullptr; break;
            case 12: key.ik_enabled_flags = nullptr; break;
            case 13: model.morph_keyframe[1].value = .5f; break;
            case 14: model.bone_current_data[0].keyframe_position.x = 12.f; break;
            case 15: parent = {2,0}; break; // No model in this slot.
            case 16: return {false, 0};
            }
        }
        return {true, 0x731};
    }
    std::pair<bool, LRESULT> MorphPool(UINT message, WPARAM command) {
        auto& root = RequireRoot();
        auto& owner = *root.model_data[1];
        auto* pool = owner.morph_keyframe;
        if (root.camera_mode || owner.morph_count != 3 || !pool) return {true, 0x710};
        // Compare private addresses across growth within the reference bounds.
        // Only dereference the fresh getter, never a saved pointer.
        if (!initialMorphPool) initialMorphPool = pool;
        if (initialMorphPool != pool) return {true, 0x710};
        if (message == growthProbe && command == 0) {
            initialBonePool = owner.bone_keyframe_pool;
            return {true, initialBonePool ? 0x731 : 0x710};
        }
        if (message == growthProbe || (message == WM_COMMAND && LOWORD(command) >= growthCommand)) {
            // The host confirms both capacities before requesting this slot.
            constexpr int slot = 16;
            auto* keys = owner.bone_keyframe_pool;
            auto& flags = owner.bone_keyframe_slot_flags;
            if (owner.bone_count != 2 || !keys || keys != initialBonePool || !flags[2] || !flags[3] ||
                keys[1].next != 3 || keys[3].next != 2 || keys[2].prev != 3 ||
                keys[2].frame_no != 24 || keys[2].position[0] != 4.5f ||
                pool[1].next_index != 4 || pool[4].value != 1.375f ||
                pool[2].next_index != 3 || pool[3].value != -.5f) return {true, 0x710};
            if (message == growthProbe) {
                const bool morph = command >= 2, bone = command >= 3;
                const bool valid = pool[4].next_index == (morph ? slot : 0) &&
                    pool[slot].pre_index == (morph ? 4 : 0) && !pool[slot].next_index &&
                    pool[slot].frame_number == (morph ? 17 : 0) && pool[slot].value == (morph ? .75f : 0.f) &&
                    keys[2].next == (bone ? slot : 0) && flags[slot] == bone &&
                    keys[slot].prev == (bone ? 2 : 0) && !keys[slot].next &&
                    keys[slot].frame_no == (bone ? 31 : 0) && keys[slot].position[0] == (bone ? 6.5f : 0.f);
                return {true, valid ? 0x731 : 0x710};
            }
            const auto action = LOWORD(command) - growthCommand;
            if (action == 0) {
                pool[4].next_index = slot;
                pool[slot] = {17, 4, 0, .75f, 0};
            } else if (action == 1 || action == 2) {
                keys[slot] = keys[2];
                keys[slot].prev = 2;
                keys[slot].frame_no = 31;
                keys[slot].position[0] = 6.5f;
                keys[2].next = slot;
                flags[slot] = 1;
                if (action == 2) {
                    keys[slot].prev = 3; // Reject the whole edit, including the valid morph write.
                    pool[slot].value = .25f;
                }
            } // Action 3 is a handled callback with no edits.
            return {true, 0x731};
        }
        // Each readback comes from a new reference-header callback. Return
        // the five public fields by value without exporting any pointers.
        if (message == morphPoolProbe) {
            if (command >= 5) return {true, -1};
            const auto& row = pool[command];
            if (unsigned(row.frame_number) > 255 || unsigned(row.pre_index) > 255 ||
                unsigned(row.next_index) > 255) return {true, -1};
            std::uint32_t bits;
            std::memcpy(&bits, &row.value, sizeof(bits));
            const std::uint64_t value = bits | (std::uint64_t(row.frame_number) << 32) |
                (std::uint64_t(row.pre_index) << 40) | (std::uint64_t(row.next_index) << 48) |
                (std::uint64_t(std::uint8_t(row.is_selected)) << 56);
            return {true, LRESULT(value)};
        }
        auto& head = pool[1];
        auto& first = pool[3];
        auto& second = pool[4];
        if (LOWORD(command) >= morphPoseCommand) {
            if (!owner.bone_edited || owner.bone_count != 2 || head.next_index != 4 ||
                pool[2].next_index != 3 || first.pre_index != 2) return {true, 0x710};
            const auto action = LOWORD(command) - morphPoseCommand;
            float weight;
            if (action == 0) {
                // Make the live and registered weights coincide. The next
                // command explicitly assigns two different targets.
                head.value = weight = .625f;
            } else if (action == 1) {
                head.value = -.25f;
                weight = 1.25f;
            } else if (action == 2) {
                first.value = -.5f; // Tail of the other track.
                weight = .125f;
            } else {
                head.value = .375f;
                weight = -.5f;
                owner.bone_current_data[0].keyframe_position.x = 5.25f;
                owner.bone_edited[0] = 0;
                if (action == 4) weight = std::numeric_limits<float>::quiet_NaN();
                if (action == 5) second.pre_index = 2;
                if (action == 6) owner.bone_current_data[0].position.x += 5.f;
                if (action == 7) owner.bone_edited[1] = 2;
            }
            std::memcpy(SecondMorphWeight(owner), &weight, sizeof(weight));
            if (action == 8) return {false, 0};
            return {true, 0x731};
        }
        const auto action = LOWORD(command) - morphPoolCommand;
        if (action >= 6) second.value = .5f; // A valid edit must not leak from a rejected callback.
        switch (action) {
        case 0:
            head.next_index = 3;
            // Simulate assigning a value whose implicit trailing padding
            // differs from the isolated view. No padding can reach the host.
            std::memset(&first,0xa5,sizeof(first));
            first.frame_number = 7; first.pre_index = 1; first.next_index = 4;
            first.value = .25f; first.is_selected = 0;
            second = {12, 3, 0, .625f, 0};
            break;
        case 1:
            first.value = -1.25f;
            second.value = 1.375f;
            break;
        case 2:
            first.is_selected = 1;
            break;
        case 3:
            head.next_index = 4;
            second.pre_index = 1; second.next_index = 3;
            first.pre_index = 4; first.next_index = 0; first.frame_number = 17;
            break;
        case 4:
            second.next_index = 0;
            first = {};
            break;
        case 5: // Reuse the freed slot on a different expression.
            pool[2].next_index = 3;
            first = {23, 2, 0, .875f, 0};
            break;
        case 6: second.pre_index = 2; break;
        case 7: second.next_index = 4; break;
        case 8: pool[0].value = .5f; break; // PMD base.
        case 9: head.frame_number = 1; break;
        case 10: pool[2].value = std::numeric_limits<float>::quiet_NaN(); break;
        case 11: pool[2].is_selected = 2; break;
        case 12: owner.bone_current_data[0].position.x += 5.f; break; // Derived coordinate.
        case 13: return {false, 0};
        case 14: first.value = .5f; break; // Unreachable slot.
        case 15: pool[2].next_index = 4; break; // Two owners.
        case 16: // Only the padding of an otherwise unchanged root differs.
            std::memset(&pool[2],0xa5,sizeof(pool[2]));
            pool[2].frame_number = pool[2].pre_index = pool[2].next_index = 0;
            pool[2].value = 0; pool[2].is_selected = 0;
            break;
        }
        return {true, 0x731};
    }
    std::pair<bool, LRESULT> RestructureKeys(mmp::MMDMainData* root, UINT message, WPARAM command) {
        if (!root) return {true, 0x710};
        if (command == 4 && message == boneProbe) return {true, root->camera_mode ? 0x710 : 0x731};
        const auto find = [](const mmp::MMDModelData& model, int bone, int frame) {
            const auto* pool = model.bone_keyframe_pool;
            for (int at = bone, previous = -1; at >= 0 && at < 600000 && pool[at].frame_no > previous;) {
                previous = pool[at].frame_no;
                if (previous == frame) return at;
                if (previous > frame || !pool[at].next) break;
                at = pool[at].next;
            }
            return -1;
        };
        mmp::MMDModelData* model = nullptr;
        int dropped = -1, original = -1, moved = -1;
        for (auto* item : root->model_data) {
            if (!item || !item->bone_keyframe_pool) continue;
            for (int bone = 0; bone < item->bone_count; ++bone) {
                dropped = find(*item, bone, 15);
                original = find(*item, bone, 30);
                moved = find(*item, bone, 20);
                const auto* pool = item->bone_keyframe_pool;
                const bool initial = dropped >= 0 && original >= 0 &&
                    pool[dropped].next == original && pool[dropped].position[0] == 2.25f;
                const bool committed = moved >= 0 && pool[moved].position[0] == 4.75f;
                if (!initial && !committed) continue;
                model = item;
                break;
            }
            if (model) break;
        }
        if (!model) return {true, 0x710};
        auto* pool = model->bone_keyframe_pool;
        if (message == boneProbe) {
            const auto kept = moved >= 0 ? moved : original;
            const auto value = command == 0 ? float(root->now_frame) :
                command == 1 ? float(dropped >= 0 && model->bone_keyframe_slot_flags[dropped]) :
                command == 2 ? float(original >= 0 && model->bone_keyframe_slot_flags[original]) :
                command == 3 ? float(moved >= 0 && model->bone_keyframe_slot_flags[moved]) :
                command == 5 && kept >= 0 ? pool[kept].position[0] :
                command == 6 && kept >= 0 ? pool[kept].rotation[1] :
                command == 7 && kept >= 0 ? float(pool[kept].interpolation[0][0]) : 0.f;
            uint32_t bits = 0;
            std::memcpy(&bits, &value, sizeof(bits));
            return {true, bits};
        }
        if (root->camera_mode) return {true, 0x710};
        const auto id = LOWORD(command);
        if (id == boneCommand + 2) {
            if (moved >= 0) pool[moved].position[0] = 99.f;
            return {false, 0};
        }
        if (dropped < 0 || original < 0 || moved >= 0 || pool[dropped].next != original) return {true, 0x710};
        const auto prior = pool[dropped].prev;
        if (prior < 0 || prior >= 600000) return {true, 0x710};
        pool[prior].next = original;
        pool[original].prev = id == boneCommand ? prior : dropped;
        pool[original].frame_no = 20;
        pool[original].position[0] = 4.75f;
        pool[dropped] = {};
        model->bone_keyframe_slot_flags[dropped] = 0;
        return {true, 0x731};
    }
    std::pair<bool, LRESULT> CameraPose(UINT message, WPARAM command) {
        auto* root = Root();
        if (!root) return {true, 0x710};
        if (message == cameraProbe) {
            if (command == 20) return {true, root->camera_mode ? 0x731 : 0x710};
            const mmp::CameraKeyFrameData* key = nullptr;
            for (int slot = 0, lastFrame = -1; slot >= 0 && slot < 10000;) {
                const auto& candidate = root->camera_key_frame[slot];
                if (candidate.frame_no <= lastFrame || candidate.frame_no > root->now_frame) break;
                if (candidate.frame_no == root->now_frame) { key = &candidate; break; }
                lastFrame = candidate.frame_no;
                if (!candidate.next) break;
                slot = candidate.next;
            }
            const float values[] = {float(root->now_frame), root->camera_pos.x, root->camera_pos.y, root->camera_rot_x,
                root->camera_distance, root->fov, float(root->is_orthographic), key ? 1.f : 0.f,
                key ? key->pos[0] : 0.f, key ? key->pos[1] : 0.f, key ? key->rot[0] : 0.f,
                key ? key->distance : 0.f, key ? float(key->fov) : 0.f, key ? float(key->orthographic) : 0.f,
                key ? float(key->selected) : 0.f, key ? float(key->interpolation[0][0]) : 0.f};
            if (command >= ARRAYSIZE(values) / 2) return {true, 0x710};
            uint64_t bits = 0;
            std::memcpy(&bits, &values[2 * command], sizeof(bits));
            return {true, static_cast<LRESULT>(bits)};
        }
        if (!root->camera_mode) return {true, 0x710};
        const auto action = LOWORD(command) - cameraCommand;
        root->camera_pos.x = action ? 11.f : 7.25f;
        root->camera_rot_x = .27f;
        root->camera_distance = -67.f;
        root->fov = action == 3 ? 71.5f : 53.f;
        root->is_orthographic = !root->is_orthographic;
        if (action == 4) {
            root->camera_distance = 0.f;
            root->is_orthographic = true;
        }
        if (action == 1) root->show_axis = !root->show_axis;
        if (action == 2) return {false, 0};
        return {true, 0x731};
    }
    std::pair<bool, LRESULT> WndProc(HWND, UINT message, WPARAM command, LPARAM) override {
        if (message == WM_DROPFILES && GetEnvironmentVariableW(L"MMS_TEST_STARTUP_FILES", nullptr, 0)) {
            const auto drop = reinterpret_cast<HDROP>(command);
            ++startupBatches;
            const auto count = DragQueryFileW(drop, UINT(-1), nullptr, 0);
            for (UINT i = 0; i < count; ++i) {
                wchar_t file[257]{};
                DragQueryFileW(drop, i, file, _countof(file));
                if (i) startupPaths += L'|';
                startupPaths += file;
            }
            return {false, 0}; // The host consumes the payload.
        }
        if (message == WM_APP + 0x51e) {
            wchar_t expected[2048]{};
            const auto length = GetEnvironmentVariableW(L"MMS_TEST_STARTUP_FILES", expected, _countof(expected));
            return {true, length && length < _countof(expected) && startupBatches == 1 && startupPaths == expected
                              ? 0x750 : 0x751};
        }
        if (message == viewFlagProbe) {
            const auto* root = Root();
            if (!root) return {true, 0x710};
            bool value;
            switch (command) {
            case 282: value = root->black_background; break;
            case 287: value = root->show_wireframe; break;
            case 283: value = root->character_hidden; break;
            case 284: value = root->menu_11c_flag; break;
            case 254: value = root->ground_shadow_transparency; break;
            case 214: value = root->character_transparency; break;
            case 247: value = root->camera_light_tracking; break;
            case 414: value = root->play_from_current_frame; break;
            case 279: value = root->self_shadow_enabled; break;
            case 285: value = root->menu_11d_flag; break;
            case 221: value = root->ground_shadow_enabled; break;
            default: return {true, 0x710};
            }
            return {true, 0x740 + value};
        }
        if (cameraPose && (message == cameraProbe || (message == WM_COMMAND &&
            LOWORD(command) >= cameraCommand && LOWORD(command) <= cameraCommand + 4)))
            return CameraPose(message, command);
        if (globalKeys && message == globalKeyProbe) {
            const auto* root = Root();
            if (!root || !root->camera_mode) return {true, -1};
            if (command == 1) return {true, static_cast<LRESULT>(root->now_frame)};
            unsigned mask = 0;
            const auto scan = [&](const auto* pool, int index, auto frame, auto next, auto expectedValue) {
                if (!pool) return false;
                for (int slot = pool[0].*next, previousFrame = 0; slot;) {
                    if (slot < 0 || slot >= 10000 || pool[slot].*frame <= previousFrame) return false;
                    const auto& key = pool[slot];
                    previousFrame = key.*frame;
                    if (previousFrame == 15) {
                        if (!expectedValue(key)) return false;
                        mask |= 1u << index;
                        if (key.selected) mask |= 1u << (index + 10);
                    }
                    if (previousFrame == 31 && !key.selected) mask |= 1u << (index + 5);
                    slot = key.*next;
                }
                return true;
            };
            const bool valid =
                scan(root->camera_key_frame, 0, &mmp::CameraKeyFrameData::frame_no, &mmp::CameraKeyFrameData::next,
                    [](const auto& key) {
                        return key.distance == -67 && key.pos[0] == 7.25f && key.fov == 53 && key.interpolation[0][0] == 12;
                    }) &&
                scan(root->light_keyframe_list, 1, &mmp::LightKeyFrameData::frame, &mmp::LightKeyFrameData::next_id,
                    [](const auto& key) { return key.color_r == .375f; }) &&
                scan(root->shadow_keyframe_list, 2, &mmp::ShadowKeyFrameData::frame, &mmp::ShadowKeyFrameData::next_id,
                    [](const auto& key) { return key.shadow_param == .125f; }) &&
                scan(root->gravity_keyframe_list, 3, &mmp::GravityKeyFrameData::frame, &mmp::GravityKeyFrameData::next_id,
                    [](const auto& key) { return key.gravity == 7.75f; }) &&
                scan(root->accessory_keyframe_lists[0], 4, &mmp::AccessoryKeyFrameData::frame, &mmp::AccessoryKeyFrameData::next_id,
                    [](const auto& key) { return key.pos_x == 3.75f && key.scale == 1.25f; });
            return {true, valid ? LRESULT(mask) : -1};
        }
        if (mixedPose && (message == displayProbe || (message == WM_COMMAND &&
            LOWORD(command) >= displayCommand && LOWORD(command) <= displayCommand + 16)))
            return DisplayPool(message, command);
        if (mixedPose && (message == morphPoolProbe || message == growthProbe || (message == WM_COMMAND &&
            ((LOWORD(command) >= morphPoolCommand && LOWORD(command) <= morphPoolCommand + 16) ||
             (LOWORD(command) >= morphPoseCommand && LOWORD(command) <= morphPoseCommand + 8) ||
             (LOWORD(command) >= growthCommand && LOWORD(command) <= growthCommand + 3)))))
            return MorphPool(message, command);
        if (mixedPose && message == WM_COMMAND && LOWORD(command) >= bonePoolCommand &&
            LOWORD(command) <= bonePoolCommand + 7)
            return EditBonePool(LOWORD(command) - bonePoolCommand);
        if (mixedPose && message == WM_COMMAND && LOWORD(command) >= boneEditCommand &&
            LOWORD(command) <= boneEditCommand + 4) {
            auto& root = RequireRoot();
            auto& model = *root.model_data[1];
            if (root.camera_mode || model.bone_count != 2 || !model.bone_edited) return {true, 0x710};
            const auto action = LOWORD(command) - boneEditCommand;
            model.bone_edited[0] = action == 1 ? 0 : 1;
            if (action >= 2) {
                model.bone_current_data[0].keyframe_position.x = 3.75f;
                const float weight = -.75f;
                std::memcpy(SecondMorphWeight(model), &weight, sizeof(weight));
                if (action == 3) model.bone_edited[1] = 2;
                if (action == 4) return {false, 0};
            }
            return {true, 0x731};
        }
        if (mixedPose && message == WM_COMMAND && LOWORD(command) >= mixedPoseCommand &&
            LOWORD(command) <= mixedPoseCommand + 3) {
            auto& root = RequireRoot();
            if (root.camera_mode) return {true, 0x710};
            const auto action = LOWORD(command) - mixedPoseCommand;
            auto& model = *root.model_data[1];
            auto& pose = model.bone_current_data[0];
            pose.keyframe_position.x = 2.5f;
            pose.keyframe_rotation = D3DXQUATERNION(0, -.6f, 0, .8f);
            const float weight = action == 1 ? std::numeric_limits<float>::quiet_NaN() : 1.25f;
            std::memcpy(SecondMorphWeight(model), &weight, sizeof(weight));
            if (action == 2) pose.position.x += 5.f;
            if (action == 3) return {false, 0};
            return {true, 0x731};
        }
        if (bones && (message == boneProbe ||
            (message == WM_COMMAND && LOWORD(command) >= boneCommand && LOWORD(command) <= boneCommand + 2))) {
            auto* root = Root();
            if (restructureKeys) return RestructureKeys(root, message, command);
            auto* model = root ? root->model_data[1] : nullptr;
            unsigned bone = 0, keyIndex = 0;
            if (keys && root) {
                model = nullptr;
                for (auto* item : root->model_data) {
                    if (!item || !item->bone_keyframe_pool || !item->bone_current_data) continue;
                    for (int index = 0; index < item->bone_count && !model; ++index) {
                        const auto* pool = item->bone_keyframe_pool;
                        int last = -1;
                        for (int at = int(index); at >= 0 && at < 600000 && pool[at].frame_no > last;) {
                            last = pool[at].frame_no;
                            if (last == 30) { model = item; bone = unsigned(index); keyIndex = unsigned(at); break; }
                            if (!pool[at].next || last > 30) break;
                            at = pool[at].next;
                        }
                    }
                    if (model) break;
                }
            }
            if (!model || !model->bone_count || !model->bone_current_data || !model->bone_keyframe_pool)
                return {true, 0x710};
            auto& pose = model->bone_current_data[bone];
            auto& key = model->bone_keyframe_pool[keyIndex];
            if (keyFlags) {
                if (message == boneProbe) {
                    if (command == 4) return {true, root->camera_mode ? 0x710 : 0x731};
                    const float value = command == 0 ? key.selected : command == 1 ? key.physics_disabled :
                        command == 2 ? key.position[0] : command == 3 ? float(root->now_frame) :
                        command == 6 ? float(pose.kf_flag) :
                        command == 7 ? float(model->bone_keyframe_pool[bone].physics_disabled) :
                        float(model->bone_keyframe_pool[bone].selected);
                    uint32_t bits = 0;
                    std::memcpy(&bits, &value, sizeof(bits));
                    return {true, bits};
                }
                if (root->camera_mode) return {true, 0x710};
                const auto id = LOWORD(command);
                key.selected = !key.selected;
                key.physics_disabled = id == boneCommand + 1 ? 2 : !key.physics_disabled;
                if (id == boneCommand + 2) return {false, 0};
                return {true, 0x731};
            }
            if (insertKeys) {
                auto* pool = model->bone_keyframe_pool;
                const auto prior = key.prev;
                if (prior < 0 || prior >= 600000) return {true, 0x710};
                const bool present = pool[prior].frame_no == 15;
                if (message == boneProbe) {
                    if (command == 4) return {true, root->camera_mode ? 0x710 : 0x731};
                    const float value = command == 0 ? float(root->now_frame) : command == 1 ? float(present) :
                        !present ? 0.f : command == 2 ? pool[prior].position[0] :
                        command == 3 ? pool[prior].rotation[1] : command == 5 ? float(pool[prior].interpolation[0][0]) :
                        float(model->bone_keyframe_slot_flags[prior]);
                    uint32_t bits = 0;
                    std::memcpy(&bits, &value, sizeof(bits));
                    return {true, bits};
                }
                if (root->camera_mode) return {true, 0x710};
                const auto id = LOWORD(command);
                if (id == boneCommand + 2) {
                    if (present) pool[prior].position[0] = 99.f;
                    return {false, 0};
                }
                if (present || pool[prior].frame_no >= 15) return {true, 0x710};
                int freeSlot = model->bone_count;
                while (freeSlot < 600000 && model->bone_keyframe_slot_flags[freeSlot]) ++freeSlot;
                if (freeSlot == 600000) return {true, 0x710};
                auto& added = pool[freeSlot];
                added = key;
                added.frame_no = 15;
                added.prev = id == boneCommand ? prior : freeSlot;
                added.next = int(keyIndex);
                added.position[0] = 2.25f;
                added.rotation[0] = added.rotation[2] = 0;
                added.rotation[1] = .6f; added.rotation[3] = .8f;
                added.interpolation[0][0] = 94;
                added.selected = 1;
                pool[prior].next = freeSlot;
                key.prev = freeSlot;
                model->bone_keyframe_slot_flags[freeSlot] = 1;
                return {true, 0x731};
            }
            if (message == boneProbe) {
                if (command == 4) return {true, root->camera_mode ? 0x710 : 0x731};
                if (mixedPose && command == 6) {
                    uint32_t bits;
                    std::memcpy(&bits, SecondMorphWeight(*model), sizeof(bits));
                    return {true, bits};
                }
                if (mixedPose && command == 7) {
                    const auto* flags = model->bone_keyframe_slot_flags;
                    const auto* pool = model->bone_keyframe_pool;
                    if (!flags[0] || !flags[1] || flags[2] != (pool[2].frame_no != 0) ||
                        flags[3] != (pool[3].frame_no != 0)) return {true, -1};
                    return {true, flags[2] | (flags[3] << 1) | (pool[2].selected << 2) |
                        (pool[2].physics_disabled << 3) | (pool[2].frame_no << 8) | (pool[3].frame_no << 16)};
                }
                if (mixedPose && command == 8) {
                    if (model->bone_count != 2 || !model->bone_edited) return {true, -1};
                    return {true, 0x10000 | uint8_t(model->bone_edited[0]) | (uint8_t(model->bone_edited[1]) << 8)};
                }
                const float value = command == 0 ? pose.keyframe_position.x : command == 1 ? key.position[0] :
                    command == 2 ? pose.keyframe_rotation.y : command == 3 ? key.rotation[1] :
                    float(key.interpolation[0][0]);
                uint32_t bits = 0;
                std::memcpy(&bits, &value, sizeof(bits));
                return {true, bits};
            }
            if (root->camera_mode) return {true, 0x710};
            const auto id = LOWORD(command);
            if (keys) {
                key.position[0] = id == boneCommand ? 2.75f : 3.5f;
                key.rotation[0] = key.rotation[2] = 0;
                key.rotation[1] = .6f;
                key.rotation[3] = .8f;
                key.interpolation[0][0] = 96;
                if (id == boneCommand + 1) key.next = int(keyIndex);
            } else {
                pose.keyframe_position.x = id == boneCommand ? 1.25f : 3.5f;
                pose.keyframe_rotation = D3DXQUATERNION(0, .6f, 0, .8f);
                if (id == boneCommand + 1) pose.position.x += 5.f;
            }
            if (id == boneCommand + 2) return {false, 0};
            return {true, 0x731};
        }
        if (lighting && message == lightProbe) {
            auto* root = Root();
            if (!root) return {true, 0x710};
            uint32_t bits = 0;
            const float value = command == 0 ? root->light.ambient[0] : root->light_direction.x;
            std::memcpy(&bits, &value, sizeof(bits));
            return {true, bits};
        }
        if (lighting && message == WM_COMMAND && LOWORD(command) >= lightCommand && LOWORD(command) <= lightCommand + 2) {
            auto* root = Root();
            if (!root) return {true, 0x710};
            root->light.ambient[0] = LOWORD(command) == lightCommand ? .31f : .67f;
            root->light_direction.x = LOWORD(command) == lightCommand ? -.25f : -.63f;
            if (LOWORD(command) == lightCommand + 1) root->camera_pos.x += 5.f;
            if (LOWORD(command) == lightCommand + 2) return {false, 0};
            return {true, 0x731};
        }
        if (message != probe) return {false, 0};
        auto* root = Root();
        if (!root) return {true, 0x710};
        if (command == 3) {
            for (const auto* item : root->model_data) if (item) return {true, 0x716};
            return {true, 0x720};
        }
        const void* loaded = nullptr;
        unsigned models = 0;
        for (const auto* item : root->model_data) if (item && item->bone_current_data && item->index_array) {
            if (!loaded) loaded = item;
            ++models;
        }
        if (!models) return {true, 0x711};
        if (command == 0) {
            bool workerUnavailable = false;
            const auto worker = CreateThread(nullptr, 0, [](void* state) -> DWORD {
                *static_cast<bool*>(state) = Root() == nullptr; return 0;
            }, &workerUnavailable, 0, nullptr);
            if (!worker) return {true, 0x712};
            WaitForSingleObject(worker, INFINITE); CloseHandle(worker);
            if (!workerUnavailable) return {true, 0x713};
            main = root; model = loaded; camera = root->camera_pos.x;
            root->camera_pos.x += 987;
        } else if (command == 1) {
            if (root != main || loaded == model) return {true, 0x714};
        } else if (root != main || loaded != model || root->camera_pos.x != camera) return {true, 0x715};
        return {true, LRESULT(0x720 + models)};
    }
};
}
#ifdef MMS_TEST_SCENE_LISTENER
extern "C" __declspec(dllexport) const void* UiBones() {
    return cached->model_data[1]->bone_current_data;
}
// The SDK root is deliberately fetched only once. A successful multi-event
// wait must update this thread's projection without touching the UI mirror.
extern "C" __declspec(dllexport) DWORD WINAPI ProbeListener(void* opaque) {
    auto& test = *static_cast<ListenerProbe*>(opaque);
    auto* root = Root();
    if (!root || root == cached) return 1;
    HANDLE signals[]{test.request, test.finish};
    for (unsigned turn = 0;; ++turn) {
        if (turn) {
            const DWORD result = turn % 2
                ? WaitForMultipleObjects(2, signals, FALSE, INFINITE)
                : WaitForMultipleObjectsEx(2, signals, FALSE, INFINITE, FALSE);
            if (result == WAIT_OBJECT_0 + 1) return 0;
            if (result != WAIT_OBJECT_0) return 2;
        }
        test.root = root;
        test.model = root->model_data[1];
        test.frame = root->now_frame;
        test.camera = root->camera_pos.x;
        if (test.model) {
            const auto bones = root->model_data[1]->bone_current_data;
            if (!bones) return 3;
            test.bones = bones;
            test.bone = bones[0].keyframe_position.x;
        }
        wcscpy_s(test.project, root->pmm_path);
        if (test.checkRevoked) test.revoked = Root() == nullptr;
        else if (turn == 0) root->camera_pos.x = 987;
        SetEvent(test.ready);
    }
}
#endif

extern "C" __declspec(dllexport) int __cdecl version() {
    if (MMSNativeAutoDependency() != 42) return 99;
    if (OrdinaryProbe()) return 3;
    Event(0, &RequireRoot()); return 3;
}
extern "C" __declspec(dllexport) MMDPluginDLL3* __cdecl create3(IDirect3DDevice9*) {
    if (GetEnvironmentVariableW(L"MMS_TEST_ORDINARY_STARTUP", nullptr, 0))
        return new StartupGetterPlugin(GetEnvironmentVariableW(L"MMS_TEST_ORDINARY_DELAYED", nullptr, 0) != 0);
    return OrdinaryProbe() ? static_cast<MMDPluginDLL3*>(new OrdinaryGetterPlugin) : new Plugin;
}
extern "C" __declspec(dllexport) void __cdecl destroy3(MMDPluginDLL3* plugin) { delete plugin; }
extern "C" __declspec(dllexport) float CachedSceneValue() { return cached ? cached->camera_pos.x : -1; }
