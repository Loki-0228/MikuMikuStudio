#pragma once
#include <filesystem>
#include <string>
namespace mikumikustudio {
class MMDApp;
// An empty code is the one-click Help command. Settings supplies a registered code.
void SwitchUiLanguage(MMDApp* app, const std::string& code = {});
}
namespace mikumikustudio::language_preferences {
void LoadFrom(const std::filesystem::path& settings,const std::filesystem::path& legacy);
void SaveTo(const std::filesystem::path& settings);
}
