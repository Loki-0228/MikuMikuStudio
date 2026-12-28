#pragma once

#include <filesystem>

namespace mikumikustudio {

class MMDApp;

namespace default_scene_preset {

enum class BlankCheck {
    Ok,
    HasModels,
    HasAccessories,
    HasNonZeroKeyframes,
    HasMedia,
    Unavailable,
};

enum class SaveResult {
    Ok,
    NotBlank,
    SaveFailed,
};

std::filesystem::path PresetPath();
bool HasPreset();
BlankCheck ValidateBlankScene(const MMDApp* app);
SaveResult SaveCurrentAsPreset(MMDApp* app, BlankCheck* reason = nullptr);
bool ClearPreset();
bool ApplyPresetOnNewOrStartup(MMDApp* app);

} // namespace default_scene_preset
} // namespace mikumikustudio
