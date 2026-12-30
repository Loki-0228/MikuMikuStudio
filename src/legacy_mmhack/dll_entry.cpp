#include "d3dx_hooks.hpp"
#ifdef MMS_COMBINED_LEGACY_BRIDGE
#include "isolated_classic_device.hpp"
#endif
#include "scene_router.hpp"
#include "../../sdk/mms/include/mms/cpp/crash_forwarding.hpp"
#include <filesystem>
#include <vector>
extern "C" BOOL WINAPI MMSSetMmeProjectPreview(BOOL enable) {
  return mme_re::mmhack::set_project_preview(enable != FALSE);
}
extern "C" BOOL WINAPI MMSSetMmeAccessoryPreparation(BOOL enabled) {
  return mme_re::mmhack::set_accessory_preparation(enabled);
}
#ifdef MMS_COMBINED_LEGACY_BRIDGE
extern "C" __declspec(dllexport) BOOL WINAPI MMSFinishIsolatedClassicFactory(IDirect3D9* wrapped, BOOL close, HRESULT* present, ULONG* count) noexcept {
    if (!mme_isolated::owner || mme_isolated::owner->wrapped != wrapped) return FALSE;
    if (present) *present = mme_isolated::owner->lastPresent;
    if (count) *count = mme_isolated::owner->presents;
    if (close) delete std::exchange(mme_isolated::owner, nullptr);
    return TRUE;
}
extern "C" __declspec(dllexport) IDirect3D9* WINAPI MMSCreateIsolatedClassicFactory(HWND window) noexcept {
    if (mme_isolated::owner) return nullptr;
    try {
        auto candidate = std::make_unique<mme_isolated::Owner>();
        if (!candidate->start(window)) return nullptr;
        auto* wrapped = mme_re::mmhack::runtime().wrap(candidate->factory);
        if (!wrapped || wrapped == candidate->factory) return nullptr;
        candidate->wrapped = wrapped;
        candidate->transferFactory();
        mme_isolated::owner = candidate.release();
        return wrapped;
    } catch (...) { return nullptr; }
}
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
extern "C" __declspec(dllexport) HRESULT WINAPI MMSCaptureMmeAssignments(const wchar_t* temporaryPmm,
    mme_re::mmhack::AssignmentCaptureWriter writer, void* writerContext,
    mme_re::mmhack::AssignmentCaptureSink sink, void* sinkContext) noexcept {
  auto& runtime = mme_re::mmhack::runtime();
  return mme_re::mmhack::capture_assignments(runtime.host, runtime.state, temporaryPmm,
      writer, writerContext, sink, sinkContext);
}

extern "C" BOOL WINAPI MMSQueueMmeSaveV1(const wchar_t* path,
    mme_re::mmhack::ValidateSaveNotification validate, std::uint64_t generation, std::uint64_t revision) noexcept {
  if (!path || !*path || !validate) return FALSE;
  try {
    mme_re::mmhack::state().pending_saved_pmms.push_back({path, validate, generation, revision});
    return TRUE;
  } catch (...) { return FALSE; }
}
extern "C" __declspec(dllexport) BOOL WINAPI MMSQueueMmeSaveTarget(const wchar_t* notification,
    const wchar_t* actualEmm, mme_re::mmhack::ValidateSaveNotification validate,
    std::uint64_t generation, std::uint64_t revision) noexcept {
  if (!notification || !*notification || !actualEmm || !*actualEmm || !validate) return FALSE;
  try {
    const auto target = mme_re::mmhack::saved_path_projection::Absolute(actualEmm);
    if (!mikumikustudio::pmm_paths::IsEffect(target)) return FALSE;
    mme_re::mmhack::SaveNotification pending{notification, validate, generation, revision};
    pending.actual_emm = target.native();
    mme_re::mmhack::state().pending_saved_pmms.push_back(std::move(pending));
    return TRUE;
  } catch (...) { return FALSE; }
}
#endif
extern "C" BOOL WINAPI MMSInitializeBuiltinMme(HMODULE module) {
  mms::InstallPluginCrashForwarding();
  try {
    std::string error;
    auto& runtime = mme_re::mmhack::runtime();
    if (!runtime.host.bind(GetModuleHandleW(nullptr), error)) return FALSE;
    runtime.state.set_native_host(runtime.host.native_scene_host);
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
  if (reason == DLL_PROCESS_ATTACH) mms::InstallPluginCrashForwarding();
  return reason != DLL_PROCESS_ATTACH || MMSInitializeBuiltinMme(module);
}
#endif
