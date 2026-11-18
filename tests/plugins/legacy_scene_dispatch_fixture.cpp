#include <Windows.h>
#include <mmsystem.h>
#define MMDPLUGIN_D3DX9_HOOK
#include MMS_MMD_REFERENCE_HEADER
#include <stdexcept>
#include <cstring>
extern "C" __declspec(dllimport) int MMSNativeAutoDependency();

namespace {
// Exercise the actual reference-header import while the loader initializes the
// DLL, before any plugin factory or host scene callback can provide context.
const int providerVersionAtLoad = getMMDPluginVersion();
constexpr UINT probe = WM_APP + 0x511, command = WM_APP + 0x512;
constexpr UINT installEffect = WM_APP + 0x513;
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
void Edit(mmp::MMDMainData& root) {
    root.camera_pos.x += 3;
    root.model_data[1]->bone_current_data[0].keyframe_position.x += 2;
    root.model_data[1]->bone_edited[0] = 1;
    // The reference exposes morph_data as an opaque 0xC0-stride array.
    auto* weight = static_cast<unsigned char*>(root.model_data[1]->morph_data) + 0xC0 + 0x38;
    float value; std::memcpy(&value, weight, sizeof(value)); value += .25f;
    std::memcpy(weight, &value, sizeof(value));
}
HWND effectWindow = nullptr;
int effectMode = 0;
bool insideEffect = false;
mmp::HookEffectGetDescPF originalDescription = nullptr;
HRESULT WINAPI SceneDescription(ID3DXEffect* effect, D3DXEFFECT_DESC* description) {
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
struct Plugin final : MMDPluginDLL3 {
    Plugin() {
        cached = &RequireRoot(); cachedBones = cached->model_data[1]->bone_current_data;
        Event(1, cached);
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
    void WndProc(CWPSTRUCT* message) override {
        if (message->message == probe && message->wParam != 6) Event(7, &RequireRoot());
    }
    std::pair<bool, LRESULT> WndProc(HWND window, UINT message, WPARAM wp, LPARAM lp) override {
        if (message == WM_APP + 0x515) {
            auto& root = RequireRoot();
            root.light_direction.x = -.27f; root.light.ambient[0] = .75f;
            root.light.direction[1] = -2.f; root.light.diffuse[2] = 10.f;
            return {true, 0x704};
        }
        if (message == WM_APP + 0x514) {
            auto& root = RequireRoot();
            auto* target = static_cast<unsigned char*>(root.model_data[1]->morph_data) + 0xC0 + 0x38;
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

struct OrdinaryGetterPlugin final : MMDPluginDLL3 {
    mmp::MMDMainData* main = nullptr;
    const void* model = nullptr;
    float camera = 0;
    const char* getPluginTitle() const override { return "ordinary scene getter probe"; }
    std::pair<bool, LRESULT> WndProc(HWND, UINT message, WPARAM command, LPARAM) override {
        if (message != probe) return {false, 0};
        auto* root = Root();
        if (!root) return {true, 0x710};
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
extern "C" __declspec(dllexport) int __cdecl version() {
    if (MMSNativeAutoDependency() != 42) return 99;
    if (OrdinaryProbe()) return 3;
    Event(0, &RequireRoot()); return 3;
}
extern "C" __declspec(dllexport) MMDPluginDLL3* __cdecl create3(IDirect3DDevice9*) {
    return OrdinaryProbe() ? static_cast<MMDPluginDLL3*>(new OrdinaryGetterPlugin) : new Plugin;
}
extern "C" __declspec(dllexport) void __cdecl destroy3(MMDPluginDLL3* plugin) { delete plugin; }
extern "C" __declspec(dllexport) float CachedSceneValue() { return cached ? cached->camera_pos.x : -1; }
