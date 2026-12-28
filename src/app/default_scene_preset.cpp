#include "mikumikustudio/default_scene_preset.hpp"
#include "mikumikustudio/autosave.hpp"
#include "mikumikustudio/build_profile.hpp"
#include "mikumikustudio/key_pool.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/runtime_log.hpp"
#include "mikumikustudio/system_settings.hpp"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <system_error>

namespace mikumikustudio::default_scene_preset {
namespace {

template <class Key>
bool HasNonZeroFrame(const Key* pool) {
    if (!pool) return false;
    const auto capacity = mdl::KeyPoolCapacity(pool);
    for (std::size_t i = 1; i < capacity; ++i) {
        if (pool[i].frame != 0) return true;
    }
    return false;
}

} // namespace

std::filesystem::path PresetPath() {
#if MMD_ORIGINAL_PROFILE
    return {};
#else
    const auto settings = system_settings::Path();
    if (settings.empty()) return {};
    return settings.parent_path() / L"default_scene.pmm";
#endif
}

bool HasPreset() {
#if MMD_ORIGINAL_PROFILE
    return false;
#else
    const auto path = PresetPath();
    if (path.empty()) return false;
    std::error_code ec;
    const auto status = std::filesystem::status(path, ec);
    if (ec || !std::filesystem::is_regular_file(status)) return false;
    const auto size = std::filesystem::file_size(path, ec);
    return !ec && size > 0;
#endif
}

BlankCheck ValidateBlankScene(const MMDApp* app) {
#if MMD_ORIGINAL_PROFILE
    (void)app;
    return BlankCheck::Unavailable;
#else
    if (!app) return BlankCheck::Unavailable;
    for (int i = 0; i < 100; ++i) {
        if (app->ModelSlot(i) != nullptr) return BlankCheck::HasModels;
    }
    for (int i = 0; i < 255; ++i) {
        if (app->AccessorySlot(i) != nullptr) return BlankCheck::HasAccessories;
    }
    auto* mutableApp = const_cast<MMDApp*>(app);
    if (HasNonZeroFrame(mutableApp->CameraKeys()) ||
        HasNonZeroFrame(mutableApp->LightKeys()) ||
        HasNonZeroFrame(mutableApp->GravityKeys()) ||
        HasNonZeroFrame(mutableApp->ShadowKeys())) {
        return BlankCheck::HasNonZeroKeyframes;
    }
    const auto* wave = mutableApp->WavePath();
    if (wave && wave[0] != L'\0') return BlankCheck::HasMedia;
    return BlankCheck::Ok;
#endif
}

SaveResult SaveCurrentAsPreset(MMDApp* app, BlankCheck* reason) {
#if MMD_ORIGINAL_PROFILE
    (void)app;
    if (reason) *reason = BlankCheck::Unavailable;
    return SaveResult::NotBlank;
#else
    const BlankCheck check = ValidateBlankScene(app);
    if (reason) *reason = check;
    if (check != BlankCheck::Ok) return SaveResult::NotBlank;

    const auto path = PresetPath();
    if (path.empty()) return SaveResult::SaveFailed;
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    if (ec) {
        runtime_log::Write("default_scene_preset: failed to create preset directory: %ls",
                           path.parent_path().c_str());
        return SaveResult::SaveFailed;
    }

    if (!SaveSceneCopy(app, path.c_str())) {
        runtime_log::Write("default_scene_preset: SaveSceneCopy failed for %ls", path.c_str());
        return SaveResult::SaveFailed;
    }
    runtime_log::Write("default_scene_preset: saved default blank scene preset to %ls", path.c_str());
    return SaveResult::Ok;
#endif
}

bool ClearPreset() {
#if MMD_ORIGINAL_PROFILE
    return false;
#else
    const auto path = PresetPath();
    if (path.empty()) return false;
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) return !ec;
    std::filesystem::remove(path, ec);
    if (!ec) runtime_log::Write("default_scene_preset: cleared preset %ls", path.c_str());
    return !ec;
#endif
}

bool ApplyPresetOnNewOrStartup(MMDApp* app) {
#if MMD_ORIGINAL_PROFILE
    (void)app;
    return false;
#else
    if (!app || !HasPreset()) return false;
    static thread_local bool applying = false;
    if (applying) return false;
    struct Scope {
        bool& flag;
        explicit Scope(bool& f) : flag(f) { flag = true; }
        ~Scope() { flag = false; }
    } scope(applying);

    const auto path = PresetPath();
    if (!LoadSceneFile(path.c_str())) {
        runtime_log::Write("default_scene_preset: failed to load preset %ls; using built-in defaults",
                           path.c_str());
        return false;
    }
    // Keep the new/startup scene untitled and unmodified so Ctrl+S prompts for Save As
    // instead of overwriting the default preset file.
    if (auto* env = app->EnvFileName()) env[0] = L'\0';
    app->SceneModified() = 0;
    app->PathWorkspace().projectDirectory[0] = L'\0';
    if (HWND main = app->MainWindow()) SetWindowTextW(main, L"MikuMikuDance");
    runtime_log::Write("default_scene_preset: applied preset %ls", path.c_str());
    return true;
#endif
}

} // namespace mikumikustudio::default_scene_preset
