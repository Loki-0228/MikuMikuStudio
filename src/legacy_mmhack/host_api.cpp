#include "host_api.hpp"
namespace mme_re::mmhack {
namespace { BOOL (__cdecl* uses_baked_geometry)() = nullptr; }
bool HostUsesBakedGeometry() noexcept { return uses_baked_geometry && uses_baked_geometry(); }

bool HostApi::bind(HMODULE executable, std::string& missing) {
  if (!executable) executable = GetModuleHandleW(nullptr);
  HostApi candidate;
#define MME_BIND(field, name) candidate.field = reinterpret_cast<decltype(candidate.field)>(GetProcAddress(executable, name)); if (!candidate.field) { missing = name; return false; }
  MME_BIND(current_object, "ExpGetCurrentObject")
  MME_BIND(accessory_count, "ExpGetAcsNum")
  MME_BIND(accessory_order, "ExpGetAcsOrder")
  MME_BIND(accessory_world, "ExpGetAcsWorldMat")
  MME_BIND(current_material, "ExpGetCurrentMaterial")
  MME_BIND(current_technic, "ExpGetCurrentTechnic")
  MME_BIND(frame_time, "ExpGetFrameTime")
  MME_BIND(pmd_count, "ExpGetPmdNum")
  MME_BIND(pmd_id, "ExpGetPmdID")
  MME_BIND(accessory_id, "ExpGetAcsID")
  MME_BIND(pmd_filename, "ExpGetPmdFilename")
  MME_BIND(pmd_material_count, "ExpGetPmdMatNum")
  MME_BIND(accessory_filename, "ExpGetAcsFilename")
  MME_BIND(accessory_material_count, "ExpGetAcsMatNum")
  MME_BIND(pmd_order, "ExpGetPmdOrder")
#undef MME_BIND
  candidate.object_backing = reinterpret_cast<decltype(candidate.object_backing)>(GetProcAddress(executable, "MMSLegacyObjectBacking"));
  candidate.native_scene_host = GetProcAddress(executable, "MMSLegacyObjectBacking") != nullptr;
  if (const auto facade = GetModuleHandleW(L"MMDFacade.dll")) {
    if (candidate.native_scene_host) {
      // Create/delete, current object, names and attachments use the same
      // Facade numbering space. Draw order and backing still use host slots.
      candidate.pmd_id = reinterpret_cast<decltype(candidate.pmd_id)>(GetProcAddress(facade, "ExpGetPmdID"));
      candidate.accessory_id = reinterpret_cast<decltype(candidate.accessory_id)>(GetProcAddress(facade, "ExpGetAcsID"));
      if (!candidate.pmd_id || !candidate.accessory_id) {
        missing = !candidate.pmd_id ? "MMDFacade.ExpGetPmdID" : "MMDFacade.ExpGetAcsID";
        return false;
      }
      candidate.native_accessory_attachment = reinterpret_cast<decltype(candidate.native_accessory_attachment)>(
          GetProcAddress(facade, "MMSFacadeReadAccessoryAttachment"));
      candidate.model_name = reinterpret_cast<decltype(candidate.model_name)>(
          GetProcAddress(facade, "MMSFacadeReadObjectNameW"));
      candidate.object_source_path = reinterpret_cast<decltype(candidate.object_source_path)>(
          GetProcAddress(facade, "MMSFacadeReadObjectSourcePathW"));
      candidate.object_source_path_at = reinterpret_cast<decltype(candidate.object_source_path_at)>(
          GetProcAddress(facade, "MMSFacadeReadObjectSourcePathAtW"));
    }
  }
  candidate.device_dispatch = reinterpret_cast<decltype(candidate.device_dispatch)>(GetProcAddress(executable, "MMSLegacyMmdDispatchDeviceV1"));
  candidate.device_callback_active = reinterpret_cast<decltype(candidate.device_callback_active)>(
      GetProcAddress(executable, "MMSLegacyMmdDeviceCallbackActiveV1"));
  candidate.editor_viewport_present = reinterpret_cast<MmsLegacyEditorViewportPresentFnV1>(
      GetProcAddress(executable, MMS_LEGACY_EDITOR_VIEWPORT_PRESENT_V1_EXPORT));
  candidate.viewport_composition = reinterpret_cast<MmsLegacyViewportCompositionFnV1>(
      GetProcAddress(executable, MMS_LEGACY_VIEWPORT_COMPOSITION_V1_EXPORT));
  candidate.scene_clear_color = reinterpret_cast<MmsLegacySceneClearColorFnV1>(
      GetProcAddress(executable, MMS_LEGACY_SCENE_CLEAR_COLOR_V1_EXPORT));
  candidate.report_initialization_failure = reinterpret_cast<decltype(candidate.report_initialization_failure)>(
      GetProcAddress(executable, "MMSReportLegacyMmeInitializationFailure"));
  candidate.ui_language = reinterpret_cast<decltype(candidate.ui_language)>(GetProcAddress(executable, "ExpGetEnglishMode"));
  candidate.trace_reset = reinterpret_cast<HostApi::ResetTrace>(GetProcAddress(executable, "MMSTraceLegacyMmeReset"));
  uses_baked_geometry = reinterpret_cast<decltype(uses_baked_geometry)>(
      GetProcAddress(executable, "MMSUsesBakedLegacyGeometry"));
  *this = candidate;
  missing.clear();
  return true;
}
}
