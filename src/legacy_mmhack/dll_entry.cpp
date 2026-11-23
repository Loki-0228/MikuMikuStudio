#include "d3dx_hooks.hpp"
#include "scene_router.hpp"
#include <filesystem>
#include <vector>
extern "C" BOOL WINAPI MMSSetMmeDx12PatchEnabled(BOOL enable) {
  return mme_re::mmhack::set_mme_dx12_patch(enable);
}
extern "C" BOOL WINAPI MMSSetMmeProjectPreview(BOOL enable) {
  return mme_re::mmhack::set_project_preview(enable != FALSE);
}
extern "C" BOOL WINAPI MMSSetMmeAccessoryPreparation(BOOL enabled) {
  return mme_re::mmhack::set_accessory_preparation(enabled);
}
#ifdef MMS_COMBINED_LEGACY_BRIDGE
// On success the wrapper takes ownership of the caller's factory reference.
// Device creation then follows the same MME path as the ordinary DX9 factory.
extern "C" IDirect3D9* WINAPI MMSWrapIsolatedMmeFactoryV1(IDirect3D9* factory) noexcept {
  try {
    auto* wrapped = mme_re::mmhack::runtime().wrap(factory);
    return wrapped != factory ? wrapped : nullptr;
  } catch (...) { return nullptr; }
}

extern "C" BOOL WINAPI MMSCanCaptureMmeAssignmentsV1() noexcept {
  const auto& runtime = mme_re::mmhack::runtime();
  return mme_re::mmhack::can_capture_assignments(runtime.host, runtime.state);
}

extern "C" BOOL WINAPI MMSQueueMmeSaveV1(const wchar_t* path,
    mme_re::mmhack::ValidateSaveNotification validate, std::uint64_t generation, std::uint64_t revision) noexcept {
  if (!path || !*path || !validate) return FALSE;
  try {
    mme_re::mmhack::state().pending_saved_pmms.push_back({path, validate, generation, revision});
    return TRUE;
  } catch (...) { return FALSE; }
}
#endif
extern "C" BOOL WINAPI MMSInitializeBuiltinMme(HMODULE module) {
  try {
    std::string error;
    auto& runtime = mme_re::mmhack::runtime();
    if (!runtime.host.bind(GetModuleHandleW(nullptr), error)) return FALSE;
    if (!mme_re::mmhack::install_host_hooks(error)) return FALSE;
    // Keep this off the loader thread stack: real MMD loads MMHack during a
    // deep DllMain chain, where a 64 KB local array can exhaust the stack.
    std::vector<wchar_t> path(32768);
    const auto length = GetModuleFileNameW(module, path.data(), static_cast<DWORD>(path.size()));
    if (!length || length >= path.size()) { mme_re::mmhack::uninstall_host_hooks(); return FALSE; }
    const auto directory = std::filesystem::path(path.data()).parent_path();
    if (!mme_re::mmhack::load_effect_callbacks(directory.wstring(), runtime.callbacks, runtime.state.debug, error)) {
      mme_re::mmhack::uninstall_host_hooks();
      return FALSE;
    }
    return TRUE;
  } catch (...) { mme_re::mmhack::uninstall_host_hooks(); return FALSE; }
}
#ifndef MMS_COMBINED_LEGACY_BRIDGE
BOOL WINAPI DllMain(HMODULE module, DWORD reason, LPVOID) {
  return reason != DLL_PROCESS_ATTACH || MMSInitializeBuiltinMme(module);
}
#endif
