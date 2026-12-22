#include "callbacks.hpp"
namespace mme_re::mmhack {
bool Callbacks::bind(HMODULE module, std::string& missing) {
  if (!module) { missing = "MMEffect.dll"; return false; }
  Callbacks candidate;
#define MME_CALLBACK(field, name) candidate.field = reinterpret_cast<decltype(candidate.field)>(GetProcAddress(module, name)); if (!candidate.field) { missing = name; return false; }
#include "effect_callbacks.inc"
#undef MME_CALLBACK
  *this = candidate;
  missing.clear();
  return true;
}
HMODULE load_effect_callbacks(const std::wstring& directory, Callbacks& callbacks, bool& debug, std::string& error) {
  if (directory.empty()) { error = "MMEffect directory is empty"; return nullptr; }
  const auto separator = directory.back() == L'\\' || directory.back() == L'/' ? L"" : L"\\";
  const auto prefix = directory + separator;
  HMODULE module = LoadLibraryW((prefix + L"MMEffect.dll").c_str());
  if (!module) {
    error = "LoadLibraryW(MMEffect.dll) failed (Win32 " + std::to_string(GetLastError()) + ")";
    return nullptr;
  }
  if (!callbacks.bind(module, error)) { FreeLibrary(module); return nullptr; }
  debug = GetFileAttributesW((prefix + L"MMEffect.debug").c_str()) != INVALID_FILE_ATTRIBUTES;
  return module;
}
}
