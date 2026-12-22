#include "isolated_classic_device.hpp"
#include "scene_router.hpp"
#include "light_matrix.hpp"
#include "material_parser.hpp"
#include "technique_table.hpp"
#include "../../include/mikumikustudio/legacy_path_encoding.hpp"
#include "../../sdk/mms/include/mms/scene.h"
#include <d3dx9.h>
#include <array>
#include <algorithm>
#include <cstdio>
#include <cwchar>
#include <exception>
#include <new>
#include <unordered_set>
namespace mme_re::mmhack {
namespace {
thread_local bool project_preview = false;
HRESULT ReadNativeSourcePath(const HostApi& host, ModelId alias, std::vector<wchar_t>& scratch, std::wstring& path,
                             std::uint32_t nativeKind = 0, std::uint32_t denseIndex = 0) {
  const bool point = nativeKind && host.object_source_path_at;
  if ((!point && !host.object_source_path) || !alias || alias > UINT32_MAX) return E_UNEXPECTED;
  const auto read = [&](wchar_t* output, std::uint32_t capacity, std::uint32_t* required) {
    return point ? host.object_source_path_at(nativeKind, denseIndex, std::uint32_t(alias), output, capacity, required)
                 : host.object_source_path(std::uint32_t(alias), output, capacity, required);
  };
  std::uint32_t required = 0;
  const auto described = read(nullptr, 0, &required);
  if (described != MMS_OK) return described == MMS_E_MEMORY ? E_OUTOFMEMORY : E_FAIL;
  if (required < 2 || required > MMS_SCENE_SOURCE_PATH_MAX_UTF8_BYTES + 1) return E_INVALIDARG;
  scratch.resize(required);
  // An incomplete successful copy cannot inherit the previous frame's NUL.
  std::fill(scratch.begin(), scratch.end(), wchar_t(0xFFFF));
  std::uint32_t copied = 0;
  const auto result = read(scratch.data(), required, &copied);
  if (result != MMS_OK) return result == MMS_E_MEMORY ? E_OUTOFMEMORY : E_FAIL;
  if (copied != required || scratch.back() || std::wmemchr(scratch.data(), L'\0', required - 1)) return E_INVALIDARG;
  const int utf8Bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, scratch.data(), int(required - 1),
      nullptr, 0, nullptr, nullptr);
  if (!utf8Bytes || std::uint64_t(utf8Bytes) > MMS_SCENE_SOURCE_PATH_MAX_UTF8_BYTES) return E_INVALIDARG;
  path.assign(scratch.data(), required - 1);
  return S_OK;
}
}
bool set_project_preview(bool enabled) noexcept {
  const bool previous = project_preview;
  project_preview = enabled;
  return previous;
}
namespace {
bool CanCaptureAssignments(const HostApi& host, const State& state) {
  if (project_preview || !state.assignments_ready || !state.active_models ||
      state.disabled || !state.pending_loaded_pmm.empty() || !host.object_backing ||
      !host.pmd_count || !host.accessory_count || !host.pmd_id || !host.accessory_id ||
      !host.pmd_order || !host.accessory_order) return false;
  const int models = host.pmd_count(), accessories = host.accessory_count();
  const auto& registered = *state.active_models;
  if (models < 0 || accessories < 0 || registered.size() != std::size_t(models) + std::size_t(accessories)) return false;
  const bool point = host.native_scene_host && host.object_source_path_at;
  if (host.native_scene_host && !registered.empty() && !point && !host.object_source_path) return false;
  std::vector<ModelId> aliases;
  if (point) {
    if (std::uint64_t(models) + std::uint64_t(accessories) > 65536) return false;
    aliases.resize(std::size_t(models) + std::size_t(accessories));
    for (int i = 0; i < models; ++i) {
      const auto id = host.pmd_id(i);
      if (!id) return false;
      aliases[std::size_t(i)] = id;
    }
    for (int i = 0; i < accessories; ++i) {
      const auto id = host.accessory_id(i);
      if (!id) return false;
      aliases[std::size_t(models) + std::size_t(i)] = id;
    }
    auto ordered = aliases;
    std::sort(ordered.begin(), ordered.end());
    if (std::adjacent_find(ordered.begin(), ordered.end()) != ordered.end() ||
        host.pmd_count() != models || host.accessory_count() != accessories) return false;
  }
  std::vector<wchar_t> scratch;
  std::wstring ownedPath;
  for (int kind = 0; kind < 2; ++kind) {
    const int count = kind ? models : accessories;
    for (int index = 0; index < count; ++index) {
      const auto id = point ? aliases[std::size_t(kind ? 0 : models) + std::size_t(index)]
                            : kind ? host.pmd_id(index) : host.accessory_id(index);
      const auto order = kind ? host.pmd_order(index) : host.accessory_order(index);
      const auto found = registered.find(id);
      if (found == registered.end() || found->second.kind != static_cast<ModelKind>(kind) ||
          found->second.order != order) return false;
      IUnknown* resource = nullptr;
      const wchar_t* path = nullptr;
      const auto* source = host.object_backing(kind, index, host.native_scene_host ? nullptr : &path, &resource);
      if (host.native_scene_host) {
        const auto result = ReadNativeSourcePath(host, id, scratch, ownedPath,
            point ? (kind ? MMS_OBJECT_MODEL : MMS_OBJECT_ACCESSORY) : 0, std::uint32_t(index));
        if (result == E_OUTOFMEMORY) throw std::bad_alloc();
        if (FAILED(result)) return false;
      }
      if (!source || found->second.source != source || found->second.retained_resource != resource ||
          (host.native_scene_host ? found->second.source_path != ownedPath : found->second.source_path != (path ? path : L""))) return false;
    }
  }
  if (point) {
    if (host.pmd_count() != models || host.accessory_count() != accessories) return false;
    for (int i = 0; i < models; ++i) if (host.pmd_id(i) != aliases[std::size_t(i)]) return false;
    for (int i = 0; i < accessories; ++i)
      if (host.accessory_id(i) != aliases[std::size_t(models) + std::size_t(i)]) return false;
    if (host.pmd_count() != models || host.accessory_count() != accessories) return false;
  }
  return true;
}
}
bool can_capture_assignments(const HostApi& host, const State& state) noexcept {
  try { return CanCaptureAssignments(host, state); }
  catch (...) { return false; }
}
HRESULT capture_assignments(const HostApi& host, State& state, const wchar_t* temporaryPmm,
    AssignmentCaptureWriter writer, void* writerContext, AssignmentCaptureSink sink, void* sinkContext) noexcept {
  // Native metadata services enforce their owner-thread boundary. Keep the
  // complete synchronous transaction guarded, including both host callbacks.
  static thread_local bool active = false;
  if (active) return E_PENDING;
  if (!temporaryPmm || !*temporaryPmm || !writer || !sink) return E_INVALIDARG;
  if (!host.native_scene_host || !state.native_host()) return E_NOINTERFACE;
  if (!state.native_owner_thread() || state.native_owner_thread() != GetCurrentThreadId()) return RPC_E_WRONG_THREAD;
  struct Leave { bool& flag; ~Leave() { flag = false; } } leave{active};
  active = true;
  try {
    namespace path = saved_path_projection;
    path::Require(CanCaptureAssignments(host, state), E_PENDING);
    // Only this private writer convention is established: scene.pmm -> scene.emm.
    const auto length = wcsnlen_s(temporaryPmm, 32768);
    path::Require(length && length < 32768);
    const auto project = path::Absolute({temporaryPmm, length});
    path::Require(_wcsicmp(project.extension().c_str(), L".pmm") == 0 && !project.stem().empty());
    const auto emm = mikumikustudio::pmm_paths::Effect(project);
    path::Require(!path::Stamp(emm).exists, HRESULT_FROM_WIN32(ERROR_FILE_EXISTS));
    path::Paths paths;
    std::array<wchar_t, 256> decoded{};
    for (const auto& entry : *state.active_models)
      path::Add(paths, path::DecodeFilename(entry.second.filename, decoded), entry.second.source_path);

    // The caller owns a new, private temporary directory. This function never
    // writes, replaces, removes or backs up the writer's raw sidecar.
    const auto written = writer(writerContext, project.c_str());
    if (written != S_OK) return written;
    const auto produced = path::Stamp(emm);
    path::Require(produced.exists, HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND));
    path::Handle input{CreateFileW(path::FileSpelling(emm).c_str(), GENERIC_READ, FILE_SHARE_READ,
        nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN, nullptr)};
    if (input.value == INVALID_HANDLE_VALUE) throw path::Error{path::FileError()};
    path::Require(GetFileType(input.value) == FILE_TYPE_DISK, HRESULT_FROM_WIN32(ERROR_FILE_INVALID));
    path::FileStamp opened; opened.exists = true;
    path::Check(GetFileInformationByHandle(input.value, &opened.info));
    path::Require(!(opened.info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) &&
        path::Same(produced, opened), HRESULT_FROM_WIN32(ERROR_FILE_INVALID));
    path::Require(!opened.info.nFileSizeHigh && opened.info.nFileSizeLow && opened.info.nFileSizeLow <= path::MaxBytes);
    std::string bytes(opened.info.nFileSizeLow, '\0');
    DWORD count = 0;
    path::Check(ReadFile(input.value, bytes.data(), DWORD(bytes.size()), &count, nullptr));
    path::Require(count == bytes.size(), HRESULT_FROM_WIN32(ERROR_HANDLE_EOF));
    char extra = 0;
    path::Check(ReadFile(input.value, &extra, 1, &count, nullptr));
    path::Require(!count, HRESULT_FROM_WIN32(ERROR_FILE_INVALID));
    path::FileStamp read; read.exists = true;
    path::Check(GetFileInformationByHandle(input.value, &read.info));
    path::Require(path::Same(opened, read) && path::Same(read, path::Stamp(emm)), HRESULT_FROM_WIN32(ERROR_FILE_INVALID));
    const auto canonical = path::Rewrite(bytes, paths);
    path::Require(CanCaptureAssignments(host, state), E_PENDING);
    // The sink borrows this complete owned buffer only for the synchronous call.
    return sink(sinkContext, canonical.data(), std::uint64_t(canonical.size()));
  } catch (const saved_path_projection::Error& error) { return error.result; }
    catch (const std::bad_alloc&) { return E_OUTOFMEMORY; }
    catch (...) { return E_FAIL; }
}
SceneRouter::SceneRouter(IDirect3DDevice9* device, State& value, const Callbacks& callbacks) noexcept : device_(device), state_(value), callbacks_(callbacks) {}
HRESULT SceneRouter::initialize(const HostApi& host) {
  state_.set_native_host(host.native_scene_host);
  if (initialized_) return S_OK;
  if (!device_ || !callbacks_.initialize) return E_UNEXPECTED;
  const int init_rc = callbacks_.initialize(device_);
  if (init_rc != 0) {
    D3DDEVICE_CREATION_PARAMETERS creation{};
    const HRESULT cp_hr = device_->GetCreationParameters(&creation);
    const HWND main_hwnd = state_.main_window;
    const HWND focus_hwnd = SUCCEEDED(cp_hr) ? creation.hFocusWindow : nullptr;
    const DWORD last_err = GetLastError();
    char diag[512]{};
    std::snprintf(diag, sizeof(diag),
        "MMHack SceneRouter::initialize failed: rc=%d lastErr=%lu effect=%d main=%p(menu=%d) focus=%p(menu=%d) cpHr=0x%08lX\n",
        init_rc, last_err, state_.effect ? 1 : 0,
        static_cast<void*>(main_hwnd), (main_hwnd && GetMenu(main_hwnd)) ? 1 : 0,
        static_cast<void*>(focus_hwnd), (focus_hwnd && GetMenu(focus_hwnd)) ? 1 : 0,
        static_cast<unsigned long>(cp_hr));
    OutputDebugStringA(diag);
    const char* message = state_.effect ? "Initialize Error" : "Initialize Error: failed to load default effect file. Please check video card capability.";
    // BeginScene retries initialization. Persist a background failure once per distinct cause.
    if (message != last_silent_init_error_) {
      const bool show = !host.report_initialization_failure || host.report_initialization_failure(!state_.effect);
      last_silent_init_error_ = show ? nullptr : message;
      if (show && state_.main_window) {
        const int language = host.ui_language ? host.ui_language() : 1;
        const wchar_t* text = state_.effect
            ? (language == 0 ? L"エフェクトの初期化に失敗しました。" :
               language == 2 ? L"效果初始化失败。" : L"Effect initialization failed.")
            : (language == 0 ? L"標準エフェクトを読み込めません。グラフィックカードの対応状況を確認してください。" :
               language == 2 ? L"无法加载默认效果文件，请检查显卡兼容性。" :
               L"Failed to load the default effect file. Check your graphics card's capabilities.");
        MessageBoxW(state_.main_window, text, L"MikuMikuEffect", MB_ICONERROR);
      }
    }
    state_.disabled = true;
    return E_FAIL;
  }
  last_silent_init_error_ = nullptr;
  initialized_ = true;
  return S_OK;
}
HRESULT SceneRouter::prepare_native_aliases(const HostApi& host, int& models, int& accessories) noexcept {
  try {
    const auto model_count = host.pmd_count();
    const auto accessory_count = host.accessory_count();
    if (model_count < 0 || accessory_count < 0 ||
        std::uint64_t(model_count) + std::uint64_t(accessory_count) > 65536) return E_INVALIDARG;
    const auto count = std::size_t(model_count) + std::size_t(accessory_count);
    if (count && !host.object_backing) return E_UNEXPECTED;
    native_aliases_.resize(count);
    native_alias_order_.resize(count);
    for (int i = 0; i < model_count; ++i) {
      const auto id = host.pmd_id(i);
      if (!id) return E_INVALIDARG;
      native_aliases_[std::size_t(i)] = id;
    }
    for (int i = 0; i < accessory_count; ++i) {
      const auto id = host.accessory_id(i);
      if (!id) return E_INVALIDARG;
      native_aliases_[std::size_t(model_count) + std::size_t(i)] = id;
    }
    std::copy(native_aliases_.begin(), native_aliases_.end(), native_alias_order_.begin());
    std::sort(native_alias_order_.begin(), native_alias_order_.end());
    if (std::adjacent_find(native_alias_order_.begin(), native_alias_order_.end()) != native_alias_order_.end())
      return E_INVALIDARG;
    if (host.pmd_count() != model_count || host.accessory_count() != accessory_count) return E_INVALIDARG;
    models = model_count; accessories = accessory_count;
    return S_OK;
  } catch (const std::bad_alloc&) { return E_OUTOFMEMORY; }
    catch (...) { return E_FAIL; }
}
HRESULT SceneRouter::prepare_native_paths(const HostApi& host, int models) noexcept {
  try {
    if (!native_aliases_.empty() && !host.object_source_path_at && !host.object_source_path) return E_UNEXPECTED;
    native_paths_.resize(native_aliases_.size());
    for (std::size_t index = 0; index < native_aliases_.size(); ++index) {
      auto& path = native_paths_[index];
      const bool model = index < std::size_t(models);
      const auto denseIndex = std::uint32_t(model ? index : index - std::size_t(models));
      if (const auto result = ReadNativeSourcePath(host, native_aliases_[index], native_path_scratch_, path.source,
          model ? MMS_OBJECT_MODEL : MMS_OBJECT_ACCESSORY, denseIndex); FAILED(result))
        return result;
      // Legacy default-file construction reserves 260 narrow bytes. Keep
      // extension headroom and reject before publishing or entering callbacks.
      // The native source and backing retain the complete canonical spelling.
      DWORD projectionFailure = ERROR_SUCCESS;
      if (!mikumikustudio::legacy_path_encoding::ProjectFilename(path.source.c_str(),
          256, path.filename, nullptr, &projectionFailure) || path.filename.empty())
        return projectionFailure == ERROR_NOT_ENOUGH_MEMORY ? E_OUTOFMEMORY : E_INVALIDARG;
    }
    return S_OK;
  } catch (const std::bad_alloc&) { return E_OUTOFMEMORY; }
    catch (...) { return E_FAIL; }
}
HRESULT SceneRouter::begin_scene(const HostApi& host, IDirect3DDevice9* host_device) {
  if (native_begin_active_) return D3DERR_INVALIDCALL;
  struct CancelSavedOnUnwind {
    State& state;
    int depth = std::uncaught_exceptions();
    ~CancelSavedOnUnwind() {
      if (std::uncaught_exceptions() > depth) state.cancel_saved_pmms();
    }
  } saved_on_unwind{state_};
  struct EndPreparation {
    bool& active;
    ~EndPreparation() { active = false; }
  } preparation{native_begin_active_};
  native_begin_active_ = host.native_scene_host;
  const bool native = host.native_scene_host;
  if (native && (!host.pmd_count || !host.accessory_count || !host.pmd_id || !host.accessory_id)) return E_UNEXPECTED;
  if (!project_preview && (!host.frame_time || !host.pmd_count || !host.accessory_count || !host.pmd_id || !host.accessory_id ||
      (!native && (!host.pmd_filename || !host.accessory_filename)) || !host.pmd_order || !host.accessory_order ||
      !host.pmd_material_count || !host.accessory_material_count)) return E_UNEXPECTED;
  int pmd_count = 0, accessory_count = 0;
  if (native) {
    const auto prepared = prepare_native_aliases(host, pmd_count, accessory_count);
    if (FAILED(prepared)) return prepared;
    const auto paths = prepare_native_paths(host, pmd_count);
    if (FAILED(paths)) return paths;
  }
  state_.set_native_host(host.native_scene_host);
  if (project_preview) {
    ended_ = true;
    return device_->BeginScene();
  }
  const auto object_id = [&](bool model, int index) -> ModelId {
    if (native) return native_aliases_[std::size_t(model ? 0 : pmd_count) + std::size_t(index)];
    return model ? host.pmd_id(index) : host.accessory_id(index);
  };
  ended_ = false;
  state_.host_model_name = host.model_name;
  state_.playing = detect_playback(state_);
  state_.frame_time = host.frame_time();
  // The host can clear a different viewport surface before BeginScene captures it.
  D3DCOLOR scene_clear = 0;
  if (host_device && host.scene_clear_color && host.scene_clear_color(host_device, &scene_clear))
    state_.clear_color = scene_clear;
  state_.active_models = &models_;
  state_.assignments_ready = false;
  const auto initialized = initialize(host);
  // 0x2de0 marks effects disabled and returns zero before calling the device.
  if (FAILED(initialized)) return S_OK;
  const auto result = device_->BeginScene();
  if (result != S_OK) return result;
  struct BalanceBeginOnFailure {
    IDirect3DDevice9* device;
    bool& ended;
    bool committed = false;
    ~BalanceBeginOnFailure() {
      if (!committed) { ended = true; device->EndScene(); }
    }
  } balance_begin{device_, ended_};
  if (!native) {
    pmd_count = host.pmd_count(); accessory_count = host.accessory_count();
  }
  // Refresh the full native pointer and wide path each frame, before any
  // resource discovery. Exp IDs remain the legacy unsigned 32-bit values.
  std::unordered_map<ModelId, IUnknown*> host_resources;
  if (host.object_backing) {
    state_.object_backings.clear();
    for (int kind = 0; kind < 2; ++kind) {
      const int count = kind ? pmd_count : accessory_count;
      for (int i = 0; i < count; ++i) {
        const auto id = object_id(kind != 0, i);
        const wchar_t* path = nullptr; IUnknown* resource = nullptr;
        auto* base = host.object_backing(kind, i, native ? nullptr : &path, &resource);
        if (base) {
          if (native)
            state_.object_backings[id] = {static_cast<std::byte*>(base), native_paths_[std::size_t(kind ? 0 : pmd_count) + std::size_t(i)].source};
          else state_.object_backings[id] = {static_cast<std::byte*>(base), path ? path : L""};
        }
        host_resources[id] = resource;
      }
    }
  }
  std::unordered_set<ModelId> present;
  for (int i = 0; i < pmd_count; ++i) present.insert(object_id(true, i));
  for (int i = 0; i < accessory_count; ++i) present.insert(object_id(false, i));
  std::vector<ModelRecord> removed_models;
  for (auto iterator = models_.begin(); iterator != models_.end();) {
    auto& model = iterator->second;
    bool remove = present.find(iterator->first) == present.end();
    // Reloading a project can reuse its object ID/address while an effect
    // still holds the previous resource alive. The host's current backing,
    // not the old resource's reference count, identifies that replacement.
    if (!remove && host.object_backing)
      remove = host_resources[iterator->first] != model.retained_resource;
    if (!remove && native) {
      const auto backing = state_.object_backing(iterator->first);
      remove = backing.base != model.source || backing.filename != model.source_path;
    }
    if (!remove && model.retained_resource) {
      // The original probes the retained COM reference using Release/AddRef.
      const auto count = model.retained_resource->Release();
      if (count == 0) { model.retained_resource = nullptr; remove = true; }
      else model.retained_resource->AddRef();
    }
    if (!remove) { ++iterator; continue; }
    removed_models.emplace_back(std::move(model));
    iterator = models_.erase(iterator);
  }
  // The original removes all records first and dispatches deletions from a
  // separate vector; getters cannot see a model inside OnDeleteModel.
  HRESULT saved_result = S_OK;
  for (auto& model : removed_models) {
    if (callbacks_.delete_model) {
      callbacks_.delete_model(device_, model.id);
      const auto result = state_.complete_saved_pmms();
      if (FAILED(result)) saved_result = result;
    }
    if (model.retained_resource) model.retained_resource->Release();
  }
  if (FAILED(saved_result)) return saved_result;
  auto add_models = [&](ModelKind kind, int count) -> HRESULT {
    for (int i = 0; i < count; ++i) {
      const ModelId id = object_id(kind == ModelKind::pmd, i);
      if (models_.find(id) != models_.end() || !callbacks_.create_model) continue;
      IUnknown* resource = host.object_backing ? host_resources[id] : state_.discover_resource(id, kind);
      if (!resource) continue;
      const auto* filename = native ? native_paths_[std::size_t(kind == ModelKind::pmd ? 0 : pmd_count) + std::size_t(i)].filename.c_str()
                                   : kind == ModelKind::pmd ? host.pmd_filename(i) : host.accessory_filename(i);
      const int materials = kind == ModelKind::pmd ? host.pmd_material_count(i) : host.accessory_material_count(i);
      ModelRecord model;
      model.id = id; model.kind = kind;
      if (filename) model.filename = filename;
      model.retained_resource = resource;
      const auto backing = state_.object_backing(id);
      model.source = backing.base;
      model.source_path = backing.filename;
      resource->AddRef();
      if (kind == ModelKind::pmd) {
        MaterialTable table;
        std::string error;
        if (!backing.filename.empty() && parse_material_table(backing.filename, table, error)) model.materials = std::move(table.materials);
      }
      auto inserted = models_.emplace(id, std::move(model));
      callbacks_.create_model(device_, id, inserted.first->second.filename.c_str(), static_cast<std::uint32_t>(kind), static_cast<std::uint32_t>(materials), 0, nullptr);
      if (const auto result = state_.complete_saved_pmms(); FAILED(result)) return result;
    }
    return S_OK;
  };
  if (const auto result = add_models(ModelKind::pmd, pmd_count); FAILED(result)) return result;
  if (const auto result = add_models(ModelKind::accessory, accessory_count); FAILED(result)) return result;
  draw_orders_.clear();
  for (int i = 0; i < pmd_count; ++i) {
    const ModelId id = object_id(true, i);
    if (auto item = models_.find(id); item != models_.end()) {
      item->second.order = host.pmd_order(i);
      draw_orders_[item->second.order] = id;
    }
  }
  for (int i = 0; i < accessory_count; ++i) {
    const ModelId id = object_id(false, i);
    if (auto item = models_.find(id); item != models_.end()) {
      item->second.order = host.accessory_order(i);
      draw_orders_[item->second.order] = id;
    }
  }
  device_->GetTransform(D3DTS_WORLD, &state_.world_matrix);
  D3DXMatrixInverse(reinterpret_cast<D3DXMATRIX*>(&state_.world_inverse), nullptr, reinterpret_cast<const D3DXMATRIX*>(&state_.world_matrix));
  IDirect3DSurface9* target = nullptr;
  device_->GetRenderTarget(0, &target);
  if (target) target->Release();
  mark_scene_started(target);
  state_.subset = ~std::uint32_t{};
  if (callbacks_.begin_scene) callbacks_.begin_scene(device_);
  if (const auto result = state_.complete_saved_pmms(); FAILED(result)) {
    finish_scene();
    return result;
  }
  balance_begin.committed = true;
  return S_OK;
}
void SceneRouter::mark_scene_started(IDirect3DSurface9* target) noexcept { render_target_ = target; ended_ = false; }
void SceneRouter::finish_scene() {
  if (!ended_) {
    if (callbacks_.end_scene) callbacks_.end_scene(device_);
    ended_ = true;
    if (state_.active_models == &models_)
      state_.assignments_ready = SUCCEEDED(state_.saved_pmm_result());
  }
}
void SceneRouter::finish_if_target(IDirect3DSurface9* target) { if (target == render_target_) finish_scene(); }

namespace {
// A nested draw can be the first draw of the scene. Keep it in MME's
// rendering sequence without selecting the surrounding object's effect.
struct CallbackDrawScope {
  MaterialDrawContext& current;
  MaterialDrawContext saved;
  explicit CallbackDrawScope(MaterialDrawContext& context) noexcept
      : current(context), saved(context) { current = {}; }
  ~CallbackDrawScope() { current = saved; }
};
}
HRESULT SceneRouter::draw_callback_primitive(D3DPRIMITIVETYPE type, UINT start, UINT count) {
  if (!initialized_ || ended_ || state_.disabled || !callbacks_.draw_primitive)
    return device_->DrawPrimitive(type, start, count);
  CallbackDrawScope scope(state_);
  return callbacks_.draw_primitive(device_, type, start, count);
}
HRESULT SceneRouter::draw_callback_indexed(D3DPRIMITIVETYPE type, INT base, UINT minimum, UINT vertices, UINT start, UINT count) {
  if (!initialized_ || ended_ || state_.disabled || !callbacks_.draw_indexed_primitive)
    return device_->DrawIndexedPrimitive(type, base, minimum, vertices, start, count);
  CallbackDrawScope scope(state_);
  return callbacks_.draw_indexed_primitive(device_, type, base, minimum, vertices, start, count);
}

HRESULT SceneRouter::draw_primitive(D3DPRIMITIVETYPE primitive, UINT start, UINT count) {
  if (!state_.disabled && !ended_) {
    if (!callbacks_.draw_primitive) return E_UNEXPECTED;
    state_.reset_draw_context();
    callbacks_.draw_primitive(device_, primitive, start, count);
    return S_OK;
  }
  return device_->DrawPrimitive(primitive, start, count);
}
HRESULT SceneRouter::draw_indexed_primitive(const HostApi& host, D3DPRIMITIVETYPE primitive, INT base, UINT minimum, UINT vertices, UINT start, UINT count) {
  if (state_.disabled || ended_) return device_->DrawIndexedPrimitive(primitive, base, minimum, vertices, start, count);
  if (HostUsesBakedGeometry()) {
    state_.reset_draw_context();
    return device_->DrawIndexedPrimitive(primitive, base, minimum, vertices, start, count);
  }
  if (!callbacks_.draw_indexed_primitive || !host.current_object || !host.current_material || !host.current_technic) return E_UNEXPECTED;
  IDirect3DVertexShader9* shader = nullptr;
  device_->GetVertexShader(&shader);
  if (shader) shader->Release();
  const int current = host.current_object();
  if (!current) state_.reset_draw_context();
  else {
    auto order = draw_orders_.find(current);
    if (order == draw_orders_.end()) return E_UNEXPECTED;
    auto model = models_.find(order->second);
    if (model == models_.end()) return E_UNEXPECTED;
    state_.current_model = model->second.id;
    state_.current_model_kind = model->second.kind;
    state_.subset = static_cast<std::uint32_t>(host.current_material());
    state_.draw_type = static_cast<std::uint32_t>(host.current_technic());
  }
  DWORD blend = D3DBLEND_INVSRCALPHA;
  device_->GetRenderState(D3DRS_DESTBLEND, &blend);
  state_.blend_mode = blend == D3DBLEND_ONE ? 1 : 0;
  state_.texture = nullptr; state_.sphere_texture = nullptr;
  if (!shader) {
    state_.effect_file_used = false;
    state_.texture_used = false; state_.sphere_used = false; state_.sphere_subtexture = false;
    state_.toon_disabled = state_.current_model_kind != ModelKind::pmd;
    state_.sphere_add = false;
    for (DWORD stage = state_.current_model_kind == ModelKind::pmd ? 1 : 0; stage < 3; ++stage) {
      DWORD operation = D3DTOP_DISABLE;
      device_->GetTextureStageState(stage, D3DTSS_COLOROP, &operation);
      if (operation == D3DTOP_DISABLE) break;
      IDirect3DBaseTexture9* texture = nullptr;
      device_->GetTexture(stage, &texture);
      if (!texture) continue;
      texture->Release();
      DWORD coordinates = 0;
      device_->GetTextureStageState(stage, D3DTSS_TEXTURETRANSFORMFLAGS, &coordinates);
      if (coordinates == D3DTTFF_COUNT2) {
        state_.sphere_texture = texture;
        state_.sphere_used = true;
        device_->GetTextureStageState(stage, D3DTSS_TEXCOORDINDEX, &coordinates);
        if (coordinates == D3DTSS_TCI_CAMERASPACENORMAL) state_.sphere_add = operation == D3DTOP_ADD;
        else { state_.sphere_subtexture = true; state_.sphere_add = false; }
      } else { state_.texture_used = true; state_.texture = texture; }
    }
  } else {
    if (!state_.effect) return E_UNEXPECTED;
    const auto handle = state_.effect->GetCurrentTechnique();
    const auto found = state_.technique_indices.find(handle);
    // Exact flags are extracted from the retained 0x18005bdf0 table.
    const DWORD value = found != state_.technique_indices.end() && found->second < technique_table.size() ? technique_table[found->second].flags : 0;
    state_.texture_used = (value & 0xff) != 0;
    state_.sphere_used = (value & 0xff00) != 0;
    state_.sphere_subtexture = (value & 0xff0000) != 0;
    state_.toon_disabled = (value & 0xff000000) != 0;
    if (state_.texture_used) { device_->GetTexture(1, &state_.texture); if (state_.texture) state_.texture->Release(); }
    if (state_.sphere_used) { device_->GetTexture(state_.texture_used ? 2 : 1, &state_.sphere_texture); if (state_.sphere_texture) state_.sphere_texture->Release(); }
    BOOL add = FALSE;
    state_.effect->GetBool("spadd", &add);
    state_.sphere_add = add != FALSE;
    state_.effect_file_used = true;
  }
  callbacks_.draw_indexed_primitive(device_, primitive, base, minimum, vertices, start, count);
  return S_OK;
}
HRESULT SceneRouter::clear(DWORD count, const D3DRECT* rectangles, DWORD flags, D3DCOLOR color, float z, DWORD stencil) {
  if (project_preview) return device_->Clear(count, rectangles, flags, color, z, stencil);
  IDirect3DSurface9* current = nullptr;
  device_->GetRenderTarget(0, &current);
  if (current) current->Release();
  if (render_target_ && initialized_ && !state_.disabled && callbacks_.clear) {
    const BOOL primary = current == render_target_ && (flags & D3DCLEAR_TARGET) != 0;
    if (primary) state_.clear_color = color;
    return callbacks_.clear(device_, count, rectangles, flags, color, z, stencil, primary);
  }
  return device_->Clear(count, rectangles, flags, color, z, stencil);
}
HRESULT SceneRouter::reset(D3DPRESENT_PARAMETERS* presentation, HostApi::ResetTrace trace) {
  if (state_.active_models == &models_) state_.assignments_ready = false;
  // Early preview frames can bypass MME while effects are still preparing.
  // The native device may reset then, before MME owns any device resources.
  const bool notify = initialized_ && callbacks_.lost_device && callbacks_.reset_device;
  if (notify) callbacks_.lost_device(device_);
  const auto result = mme_isolated::reset(device_, presentation);
  // Original calls OnResetDevice even when Reset failed.
  if (notify) {
    const HRESULT effect_result = callbacks_.reset_device(device_);
    if (trace) trace(result, effect_result);
  }
  if (presentation && presentation->hDeviceWindow) state_.reset_window = presentation->hDeviceWindow;
  else {
    D3DDEVICE_CREATION_PARAMETERS creation{};
    if (SUCCEEDED(device_->GetCreationParameters(&creation))) state_.reset_window = creation.hFocusWindow;
  }
  return result;
}
void SceneRouter::cleanup() {
  if (state_.active_models == &models_) state_.cancel_saved_pmms(S_OK);
  if (callbacks_.cleanup) callbacks_.cleanup(device_);
  for (auto& pair : models_) if (pair.second.retained_resource) pair.second.retained_resource->Release();
  models_.clear();
  draw_orders_.clear();
  if (state_.active_models == &models_) {
    state_.active_models = nullptr;
    state_.assignments_ready = false;
  }
  if (state_.effect_device == device_) {
    state_.effect = nullptr;
    state_.effect_device = nullptr;
    state_.technique_indices.clear();
    state_.reset_draw_context();
    state_.texture = nullptr;
    state_.sphere_texture = nullptr;
    state_.toon_textures.clear();
  }
  render_target_ = nullptr;
  initialized_ = false;
  last_silent_init_error_ = nullptr;
}
}
