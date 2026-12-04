#include "state.hpp"
#include "d3dx_hooks.hpp"
#include "../../sdk/mms/include/mms/scene.h"
#include <cwchar>
#include <utility>
#include <cstdio>

namespace mme_re::mmhack {
IDirect3DTexture9* TextureRecord::resolve() noexcept {
  if (!texture && creation_output) texture = *creation_output;
  return texture;
}
State& state() noexcept { static State instance; return instance; }
void State::set_native_host(bool enabled) noexcept {
  if (native_host_ == enabled) return;
  // Backings belong to one host ID domain. Repeated mode synchronization must
  // preserve the current host-supplied map; a transition retires the old map.
  object_backings.clear();
  cancel_saved_pmms(S_OK);
  native_host_ = enabled;
  native_owner_thread_ = enabled ? GetCurrentThreadId() : 0;
}
void State::record_host_output(void* output_slot, const std::wstring& filename) {
  if (native_host_ || accessory_preparation_active()) return;
  const auto address = reinterpret_cast<std::uintptr_t>(output_slot);
  for (std::uintptr_t offset = 0; offset < 64; offset += 8) {
    const auto candidate = address - offset;
    const ModelId key = static_cast<std::uint32_t>(candidate);
    object_backings[key] = {reinterpret_cast<std::byte*>(candidate), filename};
  }
}
const ObjectBacking State::object_backing(ModelId id) const {
  if (native_host_ && (!id || id > UINT32_MAX)) return {};
  auto found = object_backings.find(id);
  if (found != object_backings.end()) return found->second;
  if (native_host_) return {};
  return {reinterpret_cast<std::byte*>(static_cast<std::uintptr_t>(id)), {}};
}
IUnknown* State::discover_resource(ModelId id, ModelKind kind) const {
  const auto backing = object_backing(id);
  if (!backing.base) return nullptr;
  for (std::size_t i = 0; i < 8; ++i) {
    IUnknown* candidate = nullptr;
    SIZE_T read = 0;
    if (!ReadProcessMemory(GetCurrentProcess(), backing.base + i * sizeof(void*), &candidate, sizeof(candidate), &read) || read != sizeof(candidate) || !candidate) continue;
    const auto& known = kind == ModelKind::pmd ? index_buffers : wrapped_meshes;
    if (known.find(candidate) != known.end()) return candidate;
  }
  return nullptr;
}
void State::reset_draw_context() noexcept {
  subset = ~std::uint32_t{};
  current_model = 0;
  current_model_kind = ModelKind::accessory;
  draw_type = 0;
  effect_file_used = false;
}
IDirect3DTexture9* State::toon_texture() {
  if (current_model_kind != ModelKind::pmd) return nullptr;
  auto find_texture = [this](const std::wstring& key) -> IDirect3DTexture9* {
    auto found = toon_textures.find(key);
    return found == toon_textures.end() ? nullptr : found->second.resolve();
  };
  const auto& current_models = active_models ? *active_models : models;
  auto model = current_models.find(current_model);
  if (model != current_models.end() && subset < model->second.materials.size()) {
    const auto& name = model->second.materials[subset].toon_texture;
    if (!name.empty()) {
      // The fallback to toon10 only occurs when the requested key exists.
      auto found = toon_textures.find(name);
      if (found != toon_textures.end()) {
        if (auto result = found->second.resolve()) return result;
        if (auto result = find_texture(L"toon10.bmp")) return result;
      }
    }
  }
  return find_texture(L"");
}
const wchar_t* State::material_name(ModelId model, std::uint32_t index, bool alternate) const {
  const auto& current_models = active_models ? *active_models : models;
  auto found = current_models.find(model);
  if (found == current_models.end()) return nullptr;
  if (model > UINT32_MAX) return nullptr;
  if (native_host_ && !host_model_name) return nullptr;
  if (host_model_name) {
    // Live metadata wins over disk parse caches. Do not resurrect a deleted
    // model's old name when the host rejects an ID or index.
    try {
      const auto required = host_model_name(static_cast<std::uint32_t>(model), MMS_SCENE_NAME_RENDER_MATERIAL,
          index, alternate ? MMS_SCENE_NAME_ALTERNATE : MMS_SCENE_NAME_PRIMARY, MMS_SCENE_NAME_DISPLAY, nullptr, 0);
      if (!required || required > MMS_SCENE_NAME_MAX_UTF8_BYTES + 1) return nullptr;
      auto& material_name_result = found->second.displayed_names[index][alternate ? 1 : 0];
      material_name_result.resize(required);
      if (host_model_name(static_cast<std::uint32_t>(model), MMS_SCENE_NAME_RENDER_MATERIAL,
          index, alternate ? MMS_SCENE_NAME_ALTERNATE : MMS_SCENE_NAME_PRIMARY, MMS_SCENE_NAME_DISPLAY,
          material_name_result.data(), required) != required) return nullptr;
      return material_name_result[0] ? material_name_result.c_str() : nullptr;
    } catch (...) { return nullptr; }
  }
  if (found->second.kind != ModelKind::pmd || index >= found->second.materials.size()) return nullptr;
  const auto& value = alternate ? found->second.materials[index].alternate_name : found->second.materials[index].name;
  return value.empty() ? nullptr : value.c_str();
}
void State::observe_file_open(const wchar_t* filename, DWORD access) {
  if (accessory_preparation_active() || !filename) return;
  if (access == GENERIC_READ) last_read_file = filename;
  const auto length = std::wcslen(filename);
  // The original subtracts four without a length check. Keep valid-input
  // behavior while avoiding an out-of-bounds read on a short path.
  if (length < 4 || _wcsicmp(filename + length - 4, L".pmm") != 0) return;
  if (access == GENERIC_READ) pending_loaded_pmm = filename;
  else if (access == GENERIC_WRITE) pending_saved_pmms.push_back({filename});
}
const wchar_t* State::take_loaded_pmm() {
  loaded_result.clear();
  if (pending_loaded_pmm.empty()) return nullptr;
  loaded_result = std::move(pending_loaded_pmm);
  pending_loaded_pmm.clear();
  return loaded_result.c_str();
}
void State::saved_pmm_failed(HRESULT result) noexcept {
  saved_pmm_result_ = FAILED(result) ? result : E_FAIL;
  assignments_ready = false;
  char message[128]{};
  std::snprintf(message, sizeof(message), "MMDFacade: saved EMM canonical path publication failed (0x%08lX)\n",
      static_cast<unsigned long>(saved_pmm_result_));
  OutputDebugStringA(message);
}
const wchar_t* State::take_saved_pmm() noexcept {
  namespace path = saved_path_projection;
  saved_result.clear();
  if (completing_saved_pmms_) { saved_pmm_failed(E_PENDING); return nullptr; }
  try {
  while (!pending_saved_pmms.empty()) {
    auto pending = std::move(pending_saved_pmms.front());
    pending_saved_pmms.pop_front();
    if (pending.validate && !pending.validate(pending.path.c_str(), pending.generation, pending.revision)) continue;
    bool projected = false;
    if (native_host_ && active_models) {
      std::array<wchar_t, 256> decoded{};
      for (const auto& entry : *active_models) {
        const auto& model = entry.second;
        if (model.filename.empty() && model.source_path.empty()) continue;
        const auto filename = path::DecodeFilename(model.filename, decoded);
        if (!path::Equal(filename, model.source_path)) { projected = true; break; }
      }
    }
    if (projected) {
      path::ConsumedSave consumed;
      if (pending.actual_emm.empty()) {
        const auto notification = path::Absolute(pending.path);
        const auto leaf = notification.filename().native();
        path::Require(leaf.size() < 5 || _wcsnicmp(leaf.c_str(), L"~mms-", 5) != 0);
        path::Require(_wcsicmp(notification.extension().c_str(), L".pmm") == 0);
        consumed.emm = notification; consumed.emm.replace_extension(L".emm");
      } else {
        consumed.emm = path::Absolute(pending.actual_emm);
        path::Require(mikumikustudio::pmm_paths::IsEffect(consumed.emm));
      }
      std::array<wchar_t, 256> decoded{};
      for (const auto& entry : *active_models) {
        const auto& model = entry.second;
        path::Add(consumed.paths, path::DecodeFilename(model.filename, decoded), model.source_path);
      }
      path::Require(!consumed.paths.parents.empty());
      const auto bytes = consumed.paths.bytes + consumed.emm.native().size() * sizeof(wchar_t) + sizeof(consumed);
      path::Require(consumed_saved_pmms_.size() < 4096 && bytes <= path::MaxBytes &&
          consumed_saved_bytes_ <= path::MaxBytes - bytes, E_OUTOFMEMORY);
      consumed.before = path::Stamp(consumed.emm);
      consumed_saved_pmms_.push_back(std::move(consumed));
      consumed_saved_bytes_ += bytes;
    }
    saved_result = std::move(pending.path);
    return saved_result.c_str();
  }
  return nullptr;
  } catch (const path::Error& error) { saved_pmm_failed(error.result); }
    catch (const std::bad_alloc&) { saved_pmm_failed(E_OUTOFMEMORY); }
    catch (...) { saved_pmm_failed(E_FAIL); }
  consumed_saved_pmms_.clear(); consumed_saved_bytes_ = 0;
  return nullptr;
}
HRESULT State::complete_saved_pmms() noexcept {
  namespace path = saved_path_projection;
  if (completing_saved_pmms_) { saved_pmm_failed(E_PENDING); return saved_pmm_result_; }
  struct End { bool& active; ~End() { active = false; } } end{completing_saved_pmms_};
  completing_saved_pmms_ = true;
  bool completed = false;
  try {
    while (!consumed_saved_pmms_.empty()) {
      const auto& consumed = consumed_saved_pmms_.front();
      const auto result = path::Complete(consumed);
      if (result == S_OK) completed = true;
      consumed_saved_pmms_.pop_front();
    }
    consumed_saved_bytes_ = 0;
    if (completed) saved_pmm_result_ = S_OK;
  } catch (const path::Error& error) { saved_pmm_failed(error.result); }
    catch (const std::bad_alloc&) { saved_pmm_failed(E_OUTOFMEMORY); }
    catch (...) { saved_pmm_failed(E_FAIL); }
  consumed_saved_pmms_.clear(); consumed_saved_bytes_ = 0;
  if (FAILED(saved_pmm_result_)) assignments_ready = false;
  return saved_pmm_result_;
}
void State::cancel_saved_pmms(HRESULT reason) noexcept {
  consumed_saved_pmms_.clear(); consumed_saved_bytes_ = 0;
  pending_saved_pmms.clear();
  if (FAILED(reason)) saved_pmm_failed(reason);
  else saved_pmm_result_ = S_OK;
}
SHORT filter_key_state(int key, SHORT (WINAPI* original)(int)) {
  const SHORT value = original(key);
  if (key == 'E' && value < 0 && original(VK_CONTROL) < 0 && original(VK_SHIFT) < 0) return 0;
  return value;
}
SHORT WINAPI filtered_get_key_state(int key) { return filter_key_state(key, &::GetKeyState); }
HANDLE WINAPI tracked_create_file_w(LPCWSTR file, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES security, DWORD creation, DWORD flags, HANDLE template_file) {
  state().observe_file_open(file, access);
  return ::CreateFileW(file, access, share, security, creation, flags, template_file);
}
}
using mme_re::mmhack::state;
extern "C" {
std::uint64_t WINAPI GetCurrentModelID() { return static_cast<std::uint32_t>(state().current_model); }
std::uint32_t WINAPI GetCurrentDrawType() { return state().draw_type; }
HWND WINAPI GetMMDMainWindow() { return state().main_window; }
HWND WINAPI GetDrawnWindow() { return state().drawn_window; }
BOOL WINAPI IsEditMode() { return state().playing ? FALSE : TRUE; }
float WINAPI GetCurrentFrameTime() { return state().frame_time; }
IDirect3DBaseTexture9* WINAPI GetTexture() { return state().texture; }
IDirect3DTexture9* WINAPI GetToonTexture() { return state().toon_texture(); }
IDirect3DBaseTexture9* WINAPI GetSphereMapTexture() { return state().sphere_texture; }
std::uint8_t WINAPI GetSphereMapMode() { return !state().sphere_used ? 0 : state().sphere_subtexture ? 3 : state().sphere_add ? 2 : 1; }
BOOL WINAPI IsToonUsed() { return (state().draw_type == 1 || state().draw_type == 2) && !state().toon_disabled ? TRUE : FALSE; }
const wchar_t* WINAPI GetMaterialName(std::uint64_t model, std::uint32_t index, int alternate) { return state().material_name(model, index, alternate != 0); }
ID3DXEffect* WINAPI GetCurrentEffect() { return state().effect; }
BOOL WINAPI IsEffectFileUsed() { return state().effect_file_used ? TRUE : FALSE; }
std::uint32_t WINAPI GetCurrentSubsetIndex() { return state().subset; }
std::uint32_t WINAPI GetBlendMode() { return state().blend_mode; }
BOOL WINAPI IsDebugMode() { return state().debug ? TRUE : FALSE; }
D3DCOLOR WINAPI GetClearColor() { return state().clear_color; }
const wchar_t* WINAPI LoadedPMMFile() { return state().take_loaded_pmm(); }
const wchar_t* WINAPI SavedPMMFile() {
  try { return state().take_saved_pmm(); }
  catch (...) { OutputDebugStringA("MMDFacade: SavedPMMFile state initialization failed\n"); return nullptr; }
}
}
