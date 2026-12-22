#pragma once
#include <windows.h>
#include <d3d9.h>
#include <string>
#include <cstdint>
#include "../../sdk/mms/include/mms/legacy_viewport.h"
#include "../../sdk/mms/include/mms/plugin.h"

namespace mikumikustudio::legacy_mmd_plugin::device_dispatch { struct Invocation; }
namespace mme_re::mmhack {
// Signatures are inferred from the call sites in 0x27f0, 0x2de0 and 0x1330.
// They are recovery interfaces, not a claim that the original SDK was found.
struct HostApi {
  int (WINAPI* current_object)() = nullptr;
  int (WINAPI* accessory_count)() = nullptr;
  int (WINAPI* accessory_order)(int) = nullptr;
  float* (__cdecl* accessory_world)(float*, int) = nullptr;
  int (WINAPI* current_material)() = nullptr;
  int (WINAPI* current_technic)() = nullptr;
  float (WINAPI* frame_time)() = nullptr;
  int (WINAPI* pmd_count)() = nullptr;
  unsigned int (WINAPI* pmd_id)(int) = nullptr;
  unsigned int (WINAPI* accessory_id)(int) = nullptr;
  const char* (WINAPI* pmd_filename)(int) = nullptr;
  int (WINAPI* pmd_material_count)(int) = nullptr;
  const char* (WINAPI* accessory_filename)(int) = nullptr;
  int (WINAPI* accessory_material_count)(int) = nullptr;
  int (WINAPI* pmd_order)(int) = nullptr;
  void* (__cdecl* object_backing)(int kind, int index, const wchar_t** path, IUnknown** resource) = nullptr;
  MmsResult (__cdecl* native_accessory_attachment)(std::uint64_t id, std::uint64_t*, std::int32_t*) = nullptr;
  bool native_scene_host = false;
  std::uint32_t (__cdecl* model_name)(std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t, wchar_t*, std::uint32_t) = nullptr;
  MmsResult (__cdecl* object_source_path)(std::uint32_t, wchar_t*, std::uint32_t, std::uint32_t*) = nullptr;
  // Only after the caller has validated the complete current alias cohort.
  MmsResult (__cdecl* object_source_path_at)(std::uint32_t, std::uint32_t, std::uint32_t,
                                          wchar_t*, std::uint32_t, std::uint32_t*) = nullptr;
  void (__cdecl* device_dispatch)(IDirect3DDevice9*, mikumikustudio::legacy_mmd_plugin::device_dispatch::Invocation*) noexcept = nullptr;
  BOOL (__cdecl* device_callback_active)(IDirect3DDevice9*) noexcept = nullptr;
  MmsLegacyEditorViewportPresentFnV1 editor_viewport_present = nullptr;
  MmsLegacyViewportCompositionFnV1 viewport_composition = nullptr;
  MmsLegacySceneClearColorFnV1 scene_clear_color = nullptr;
  BOOL (__cdecl* report_initialization_failure)(BOOL missing_default_effect) = nullptr;
  int (__cdecl* ui_language)() = nullptr;
  using ResetTrace = void (__cdecl*)(HRESULT device_result, HRESULT effect_result);
  ResetTrace trace_reset = nullptr;
  // Transactional: on an unresolved name no partially bound API is published.
  bool bind(HMODULE executable, std::string& missing);
};
bool HostUsesBakedGeometry() noexcept;
}
