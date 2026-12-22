#include "device_probe_base.hpp"
#include "../scene_router.hpp"
#include "../d3dx_hooks.hpp"
#include "../com_wrappers.hpp"
#include "../../legacy_adapter/object_aliases.hpp"
#include "../../../sdk/mms/include/mms/scene.h"
#include <d3dx9.h>
#include <array>
#include <cstring>
#include <cwchar>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <new>
#include <stdexcept>
#include <vector>

namespace { thread_local int allocation_failure_after = -1; }
void* operator new(size_t bytes) {
  if (!allocation_failure_after) throw std::bad_alloc();
  if (allocation_failure_after > 0) --allocation_failure_after;
  if (auto* result = std::malloc(bytes ? bytes : 1)) return result;
  throw std::bad_alloc();
}
void* operator new[](size_t bytes) { return ::operator new(bytes); }
void operator delete(void* value) noexcept { std::free(value); }
void operator delete[](void* value) noexcept { std::free(value); }
void operator delete(void* value, size_t) noexcept { std::free(value); }
void operator delete[](void* value, size_t) noexcept { std::free(value); }

using namespace mme_re::mmhack;
namespace {
void require(bool value) { if (!value) throw std::runtime_error("scene router regression"); }
struct Resource final : IUnknown {
  ULONG count = 1;
  unsigned add_calls = 0, release_calls = 0;
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void**) override { return E_NOINTERFACE; }
  ULONG STDMETHODCALLTYPE AddRef() override { ++add_calls; return ++count; }
  ULONG STDMETHODCALLTYPE Release() override { ++release_calls; return --count; }
};
struct Device final : test::DeviceProbeBase {
  ULONG references = 1;
  int begin_calls = 0, end_calls = 0, draw_calls = 0, reset_calls = 0;
  HRESULT reset_result = D3DERR_DEVICELOST;
  HRESULT STDMETHODCALLTYPE BeginScene() override { ++begin_calls; return S_OK; }
  HRESULT STDMETHODCALLTYPE EndScene() override { ++end_calls; return S_OK; }
  ULONG STDMETHODCALLTYPE AddRef() override { return ++references; }
  ULONG STDMETHODCALLTYPE Release() override { return --references; }
  HRESULT STDMETHODCALLTYPE GetTransform(D3DTRANSFORMSTATETYPE, D3DMATRIX* output) override { D3DXMatrixIdentity(reinterpret_cast<D3DXMATRIX*>(output)); return S_OK; }
  HRESULT STDMETHODCALLTYPE GetRenderTarget(DWORD, IDirect3DSurface9** target) override { *target = nullptr; return S_OK; }
  HRESULT STDMETHODCALLTYPE GetVertexShader(IDirect3DVertexShader9** output) override { *output = nullptr; return S_OK; }
  HRESULT STDMETHODCALLTYPE GetRenderState(D3DRENDERSTATETYPE, DWORD* output) override { *output = D3DBLEND_ONE; return S_OK; }
  HRESULT STDMETHODCALLTYPE GetTextureStageState(DWORD, D3DTEXTURESTAGESTATETYPE, DWORD* output) override { *output = D3DTOP_DISABLE; return S_OK; }
  HRESULT STDMETHODCALLTYPE DrawPrimitive(D3DPRIMITIVETYPE, UINT, UINT) override { ++draw_calls; return S_OK; }
  HRESULT STDMETHODCALLTYPE DrawIndexedPrimitive(D3DPRIMITIVETYPE type, INT base, UINT minimum, UINT vertices, UINT start, UINT count) override {
    require(type == D3DPT_TRIANGLELIST && base == -1 && minimum == 2 && vertices == 3 && start == 4 && count == 5);
    ++draw_calls;
    return D3DERR_DEVICELOST;
  }
  HRESULT STDMETHODCALLTYPE Reset(D3DPRESENT_PARAMETERS*) override { ++reset_calls; return reset_result; }
  HRESULT STDMETHODCALLTYPE GetCreationParameters(D3DDEVICE_CREATION_PARAMETERS* output) override { *output = {}; output->hFocusWindow = reinterpret_cast<HWND>(0x1111); return S_OK; }
};
struct Counters { int initialize = 0, create = 0, erase = 0, begin = 0, end = 0, draw = 0, indexed = 0, lost = 0, reset = 0, cleanup = 0; } counters;
void* host_memory[8]{};
int host_count = 1;
int host_order = 7;
const wchar_t* host_path = L"missing-wide-model.pmd";
float WINAPI frame_time() { return 3.5f; }
int WINAPI one() { return host_count; }
int WINAPI zero() { return 0; }
unsigned int WINAPI id(int) { return static_cast<unsigned int>(reinterpret_cast<std::uintptr_t>(host_memory)); }
const char* WINAPI filename(int) { return "missing-test.pmd"; }
void* __cdecl backing(int kind, int index, const wchar_t** path, IUnknown** resource) {
  require(kind == 1 && index == 0);
  *path = host_path;
  *resource = static_cast<IUnknown*>(host_memory[0]);
  return host_memory;
}
int WINAPI order(int) { return host_order; }
int WINAPI material_count(int) { return 1; }
int WINAPI current() { return 7; }
int WINAPI technic() { return 2; }
int WINAPI initialize(IDirect3DDevice9*) { ++counters.initialize; return 0; }
int WINAPI initialize_failure(IDirect3DDevice9*) { return 1; }
std::vector<BOOL> reported_init_failures;
BOOL show_init_dialog = FALSE;
BOOL __cdecl report_init_failure(BOOL missing_default_effect) {
  reported_init_failures.push_back(missing_default_effect);
  return show_init_dialog;
}
void WINAPI begin(IDirect3DDevice9*) { ++counters.begin; }
void WINAPI end(IDirect3DDevice9*) { ++counters.end; }
HRESULT WINAPI draw(IDirect3DDevice9*, D3DPRIMITIVETYPE type, UINT first, UINT count) { require(type == D3DPT_TRIANGLELIST && first == 4 && count == 5); ++counters.draw; return E_FAIL; }
HRESULT WINAPI indexed(IDirect3DDevice9*, D3DPRIMITIVETYPE type, INT base, UINT minimum, UINT vertices, UINT first, UINT count) { require(type == D3DPT_TRIANGLELIST && base == -1 && minimum == 2 && vertices == 3 && first == 4 && count == 5); ++counters.indexed; return E_FAIL; }
void WINAPI create(IDirect3DDevice9*, ModelId key, const char* file, std::uint32_t kind, std::uint32_t materials, std::uintptr_t extra1, IUnknown* extra2) { require(key == id(0) && std::string(file) == filename(0) && kind == 1 && materials == 1 && !extra1 && !extra2); ++counters.create; }
void WINAPI erase(IDirect3DDevice9*, ModelId key) { require(key == id(0)); ++counters.erase; }
void WINAPI lost(IDirect3DDevice9*) { ++counters.lost; }
HRESULT WINAPI reset(IDirect3DDevice9*) { ++counters.reset; return S_OK; }
void WINAPI cleanup(IDirect3DDevice9*) { ++counters.cleanup; }

void modern_require(bool value, const char* message) {
  if (!value) throw std::runtime_error(message);
}

void NativeBackingBoundary() {
  State value;
  modern_require(!value.native_host(), "classic state unexpectedly starts in native mode");
  // These addresses are metadata for record_host_output only. Neither address
  // is dereferenced or installed in a live model/object slot.
  const auto first = std::uintptr_t(UINT64_C(0x12345000));
  const auto second = first + (UINT64_C(1) << 32);
  value.record_host_output(reinterpret_cast<void*>(first), L"classic-first.pmd");
  value.record_host_output(reinterpret_cast<void*>(second), L"classic-second.pmd");
  modern_require(value.object_backing(uint32_t(first)).base == reinterpret_cast<std::byte*>(second),
                 "classic low-32 output recovery contract changed");
  value.set_native_host(true);
  modern_require(value.native_host() && value.object_backings.empty(), "entering native mode retained classic address guesses");
  value.record_host_output(reinterpret_cast<void*>(first), L"must-not-be-guessed.pmd");
  value.record_host_output(reinterpret_cast<void*>(second), L"must-not-overwrite.pmd");
  modern_require(value.object_backings.empty() && !value.object_backing(uint32_t(first)).base,
                 "native mode recorded a truncated address guess");
  for (const ModelId candidate : {ModelId(0), ModelId(0x1234), ModelId(UINT32_MAX) + 1}) {
    const auto missing = value.object_backing(candidate);
    modern_require(!missing.base && missing.filename.empty() &&
                   value.discover_resource(candidate, ModelKind::pmd) == nullptr,
                   "native unknown ID became a pointer or resource");
  }
  Resource known;
  std::array<void*, 8> storage{}; storage[0] = &known;
  value.index_buffers.insert(&known);
  value.object_backings[UINT32_C(0x80000000)] = {reinterpret_cast<std::byte*>(storage.data()), L"explicit.pmd"};
  modern_require(value.object_backing(UINT32_C(0x80000000)).base == reinterpret_cast<std::byte*>(storage.data()) &&
                 value.discover_resource(UINT32_C(0x80000000), ModelKind::pmd) == &known,
                 "native explicit backing rejected a legal high-bit ID");
  // Even an accidentally inserted map entry cannot legitimize a malformed ID.
  value.object_backings[0] = {reinterpret_cast<std::byte*>(storage.data()), L"invalid-zero.pmd"};
  value.object_backings[ModelId(UINT32_MAX) + 1] = {reinterpret_cast<std::byte*>(storage.data()), L"invalid-wide.pmd"};
  modern_require(!value.object_backing(0).base && !value.object_backing(ModelId(UINT32_MAX) + 1).base,
                 "native backing accepted zero or a greater-than-32-bit ID");
  value.set_native_host(true);
  modern_require(value.object_backing(UINT32_C(0x80000000)).base == reinterpret_cast<std::byte*>(storage.data()),
                 "reasserting native mode cleared a prepared explicit backing");
  value.set_native_host(false);
  value.record_host_output(reinterpret_cast<void*>(first), L"classic-restored.pmd");
  modern_require(!value.native_host() && value.object_backing(uint32_t(first)).base == reinterpret_cast<std::byte*>(first),
                 "returning to classic mode disabled its output recovery");
}

struct NativeHost {
  inline static NativeHost* active = nullptr;
  Device device;
  State state;
  std::array<Resource, 4> resources;
  std::array<std::array<void*, 8>, 4> storage{};
  std::array<unsigned, 4> base_offset{};
  std::array<unsigned, 2> model_ids{{UINT32_C(0x80000000), UINT32_MAX}};
  std::array<unsigned, 2> accessory_ids{{0x101, 0x102}};
  std::array<unsigned, 2> model_id_reads{}, accessory_id_reads{};
  std::array<std::wstring, 4> paths{{L"C:\\canonical\\native-model-0.pmx", L"C:\\canonical\\native-model-1.pmx",
                                  L"C:\\canonical\\native-accessory-0.x", L"C:\\canonical\\native-accessory-1.x"}};
  int models = 1, accessories = 0, model_count_reads = 0, accessory_count_reads = 0;
  bool drift_count = false, throw_id = false, throw_id_allocation = false, reenter_id = false;
  HRESULT reentry_result = S_OK;
  unsigned reentry_calls = 0;
  int current_order = 7;
  Counters calls;
  unsigned frame_reads = 0, color_reads = 0, backing_reads = 0, filename_reads = 0, order_reads = 0, material_reads = 0;
  unsigned source_path_reads = 0, point_path_reads = 0, backing_path_reads = 0;
  std::array<unsigned, 2> point_model_reads{}, point_accessory_reads{};
  unsigned point_expected_identity_reads = 0;
  bool poison_slow_path = false, drift_alias_after_point = false, drift_count_after_point = false;
  MmsResult path_result = MMS_OK, path_copy_result = MMS_OK;
  bool throw_path = false, throw_path_allocation = false, copy_size_drift = false, missing_path_nul = false;
  bool override_path_required = false, reenter_path = false;
  std::uint32_t path_required = 0;
  std::array<ModelId, 16> created{}, deleted{};
  std::array<std::string, 16> created_filenames;
  HostApi host;
  Callbacks callbacks;
  SceneRouter router{&device, state, callbacks};

  static NativeHost& Self() { modern_require(active != nullptr, "native test callback lost its fixture"); return *active; }
  static int WINAPI ModelCount() {
    auto& f = Self(); ++f.model_count_reads;
    return f.models + (f.drift_count && f.model_count_reads > 1 ? 1 : 0);
  }
  static int WINAPI AccessoryCount() { auto& f = Self(); ++f.accessory_count_reads; return f.accessories; }
  static unsigned WINAPI ModelIdentity(int index) {
    auto& f = Self();
    if (f.throw_id) throw std::runtime_error("intentional native ID callback failure");
    modern_require(index >= 0 && unsigned(index) < f.model_ids.size(), "native count guard called an out-of-range model getter");
    ++f.model_id_reads[index];
    if (f.throw_id_allocation) throw std::bad_alloc();
    if (f.reenter_id) {
      f.reenter_id = false;
      const auto before_device = f.device.begin_calls;
      const auto before_time = f.state.frame_time;
      const auto before_active = f.state.active_models;
      const auto before_callbacks = f.calls;
      ++f.reentry_calls;
      f.reentry_result = f.router.begin_scene(f.host, &f.device);
      modern_require(f.reentry_result == D3DERR_INVALIDCALL && f.device.begin_calls == before_device &&
                     f.state.frame_time == before_time && f.state.active_models == before_active &&
                     f.calls.initialize == before_callbacks.initialize && f.calls.create == before_callbacks.create &&
                     f.calls.erase == before_callbacks.erase && f.calls.begin == before_callbacks.begin,
                     "native ID getter reentry was not rejected before state and callback changes");
    }
    return f.model_ids[index];
  }
  static unsigned WINAPI AccessoryIdentity(int index) {
    auto& f = Self();
    modern_require(index >= 0 && unsigned(index) < f.accessory_ids.size(), "native count guard called an out-of-range accessory getter");
    ++f.accessory_id_reads[index]; return f.accessory_ids[index];
  }
  static float WINAPI Time() { ++Self().frame_reads; return 9.25f; }
  static int WINAPI Current() { return Self().current_order; }
  static const char* WINAPI Filename(int) { ++Self().filename_reads; return "POISON-EXE-FILENAME.pmd"; }
  static int WINAPI Materials(int) { ++Self().material_reads; return 1; }
  static int WINAPI ModelOrder(int index) { ++Self().order_reads; return 7 + index; }
  static int WINAPI AccessoryOrder(int index) { ++Self().order_reads; return -1 - index; }
  static BOOL __cdecl Color(IDirect3DDevice9*, D3DCOLOR* color) noexcept {
    ++active->color_reads; *color = D3DCOLOR_XRGB(1, 2, 3); return TRUE;
  }
  static void* __cdecl Backing(int kind, int index, const wchar_t** path, IUnknown** resource) {
    auto& f = Self();
    modern_require((kind == 0 || kind == 1) && index >= 0 && index < 2, "native backing got an invalid ordinal");
    ++f.backing_reads;
    const unsigned slot = kind ? unsigned(index) : unsigned(index) + 2;
    if (path) { ++f.backing_path_reads; *path = L"POISON-BORROWED-BACKING.pmd"; }
    modern_require(!path, "native registration requested the borrowed backing path");
    *resource = &f.resources[slot];
    return f.storage[slot].data() + f.base_offset[slot];
  }
  static MmsResult __cdecl SourcePath(std::uint32_t alias, wchar_t* output, std::uint32_t capacity, std::uint32_t* required) {
    auto& f = Self(); ++f.source_path_reads;
    if (f.poison_slow_path) return MMS_E_UNSUPPORTED;
    return SourcePathValue(alias, output, capacity, required);
  }
  static MmsResult __cdecl SourcePathAt(std::uint32_t kind, std::uint32_t index, std::uint32_t expectedAlias,
                                      wchar_t* output, std::uint32_t capacity, std::uint32_t* required) {
    auto& f = Self(); ++f.point_path_reads;
    const bool model = kind == MMS_OBJECT_MODEL;
    modern_require((model || kind == MMS_OBJECT_ACCESSORY) &&
                   index < std::uint32_t(model ? f.models : f.accessories),
                   "native point path received a wrong native kind or dense index");
    modern_require(expectedAlias == (model ? f.model_ids[index] : f.accessory_ids[index]),
                   "native point path did not receive the cached alias at its exact dense index");
    if (f.point_expected_identity_reads) {
      for (int i = 0; i < f.models; ++i)
        modern_require(f.model_id_reads[unsigned(i)] == f.point_expected_identity_reads,
                       "native point path ran before the full model cohort or reread aliases per point");
      for (int i = 0; i < f.accessories; ++i)
        modern_require(f.accessory_id_reads[unsigned(i)] == f.point_expected_identity_reads,
                       "native point path ran before the full accessory cohort or reread aliases per point");
    }
    ++(model ? f.point_model_reads[index] : f.point_accessory_reads[index]);
    const auto result = SourcePathValue(expectedAlias, output, capacity, required);
    // Capture checks accessories then models. Drift after its final successful
    // point read must still be rejected by the concluding whole-cohort check.
    if (output && result == MMS_OK && model && index + 1 == std::uint32_t(f.models)) {
      if (f.drift_alias_after_point) { f.model_ids[0] ^= 0x10; f.drift_alias_after_point = false; }
      if (f.drift_count_after_point) { ++f.models; f.drift_count_after_point = false; }
    }
    return result;
  }
  static MmsResult SourcePathValue(std::uint32_t alias, wchar_t* output, std::uint32_t capacity, std::uint32_t* required) {
    auto& f = Self();
    if (f.throw_path) throw std::runtime_error("intentional native path callback failure");
    if (f.throw_path_allocation) throw std::bad_alloc();
    if (f.reenter_path) {
      f.reenter_path = false; ++f.reentry_calls;
      f.reentry_result = f.router.begin_scene(f.host, &f.device);
      modern_require(f.reentry_result == D3DERR_INVALIDCALL, "native path callback reentry was not rejected");
    }
    if (f.path_result != MMS_OK) return f.path_result;
    unsigned slot = 4;
    for (int i = 0; i < f.models; ++i) if (alias == f.model_ids[unsigned(i)]) slot = unsigned(i);
    for (int i = 0; i < f.accessories; ++i) if (alias == f.accessory_ids[unsigned(i)]) slot = unsigned(i) + 2;
    modern_require(slot < f.paths.size() && required, "native source path received a foreign alias");
    const auto& value = f.paths[slot];
    const auto needed = std::uint32_t(value.size() + 1);
    if (!output && !capacity) {
      *required = f.override_path_required ? f.path_required : needed;
      return MMS_OK;
    }
    if (f.path_copy_result != MMS_OK) return f.path_copy_result;
    if (!output || capacity < needed) return MMS_E_MEMORY;
    std::wmemcpy(output, value.c_str(), needed);
    if (f.missing_path_nul) output[needed - 1] = wchar_t(0xFFFF);
    *required = f.copy_size_drift ? needed + 1 : needed;
    return MMS_OK;
  }
  static int WINAPI Initialize(IDirect3DDevice9*) { ++Self().calls.initialize; return 0; }
  static void WINAPI Begin(IDirect3DDevice9*) { ++Self().calls.begin; }
  static void WINAPI End(IDirect3DDevice9*) { ++Self().calls.end; }
  static void WINAPI Create(IDirect3DDevice9*, ModelId id, const char* filename, uint32_t kind, uint32_t materials, uintptr_t extra, IUnknown* object) {
    auto& f = Self();
    modern_require(id && id <= UINT32_MAX && kind <= 1 && materials == 1 && !extra && !object &&
                   size_t(f.calls.create) < f.created.size(), "native create callback received a malformed identity");
    unsigned slot = 4;
    for (int i = 0; i < (kind ? f.models : f.accessories); ++i)
      if (id == (kind ? f.model_ids[unsigned(i)] : f.accessory_ids[unsigned(i)])) slot = unsigned(i) + (kind ? 0 : 2);
    modern_require(filename && slot < f.paths.size(), "native create callback received no canonical path");
    const bool tagged = std::strncmp(filename, "\xEF\xBB\xBF", 3) == 0;
    const auto* payload = filename + (tagged ? 3 : 0);
    const auto page = tagged ? CP_UTF8 : GetACP();
    const int count = MultiByteToWideChar(page, MB_ERR_INVALID_CHARS, payload, -1, nullptr, 0);
    modern_require(count > 1, "native create callback filename is invalid or empty");
    std::wstring decoded(std::size_t(count), L'\0');
    modern_require(MultiByteToWideChar(page, MB_ERR_INVALID_CHARS, payload, -1, decoded.data(), count) == count,
                   "native create callback filename did not strictly decode");
    decoded.resize(decoded.size() - 1);
    modern_require(decoded == f.paths[slot], "native create callback filename lost canonical Unicode source identity");
    f.created[f.calls.create] = id;
    f.created_filenames[f.calls.create++] = filename;
  }
  static void WINAPI Delete(IDirect3DDevice9*, ModelId id) {
    auto& f = Self();
    modern_require(size_t(f.calls.erase) < f.deleted.size(), "native delete callback overflow");
    f.deleted[f.calls.erase++] = id;
  }
  static HRESULT WINAPI Indexed(IDirect3DDevice9*, D3DPRIMITIVETYPE, INT, UINT, UINT, UINT, UINT) {
    ++Self().calls.indexed; return S_OK;
  }
  static void WINAPI Cleanup(IDirect3DDevice9*) { ++Self().calls.cleanup; }

  NativeHost() {
    modern_require(!active, "nested native scene fixture"); active = this;
    for (unsigned slot = 0; slot < storage.size(); ++slot) {
      const auto low = uint32_t(reinterpret_cast<uintptr_t>(storage[slot].data()));
      base_offset[slot] = low == UINT32_C(0x80000000) || low == UINT32_MAX ? 1 : 0;
      storage[slot][base_offset[slot]] = &resources[slot];
    }
    host.native_scene_host = true;
    host.frame_time = Time; host.pmd_count = ModelCount; host.accessory_count = AccessoryCount;
    host.pmd_id = ModelIdentity; host.accessory_id = AccessoryIdentity;
    host.pmd_filename = host.accessory_filename = Filename;
    host.pmd_material_count = host.accessory_material_count = Materials;
    host.pmd_order = ModelOrder; host.accessory_order = AccessoryOrder;
    host.current_object = Current; host.current_material = zero; host.current_technic = technic;
    host.object_backing = Backing; host.scene_clear_color = Color; host.object_source_path = SourcePath;
    callbacks.initialize = Initialize; callbacks.begin_scene = Begin; callbacks.end_scene = End;
    callbacks.create_model = Create; callbacks.delete_model = Delete;
    callbacks.draw_indexed_primitive = Indexed; callbacks.cleanup = Cleanup;
  }
  ~NativeHost() { router.cleanup(); active = nullptr; }
  void ResetInputs() {
    models = 1; accessories = 0; model_ids = {UINT32_C(0x80000000), UINT32_MAX};
    accessory_ids = {0x101, 0x102}; drift_count = throw_id = throw_id_allocation = reenter_id = false;
    reentry_calls = 0; reentry_result = S_OK;
    model_count_reads = accessory_count_reads = 0; model_id_reads = {}; accessory_id_reads = {};
    host.object_source_path = SourcePath; path_result = path_copy_result = MMS_OK;
    host.object_source_path_at = nullptr; point_model_reads = {}; point_accessory_reads = {};
    point_expected_identity_reads = 0; poison_slow_path = drift_alias_after_point = drift_count_after_point = false;
    throw_path = throw_path_allocation = copy_size_drift = missing_path_nul = override_path_required = reenter_path = false;
    path_required = 0;
  }
  void EnablePoint() {
    host.object_source_path_at = SourcePathAt;
    poison_slow_path = true;
    point_expected_identity_reads = 1;
  }
  void Warm() {
    modern_require(router.begin_scene(host, &device) == S_OK && state.native_host(), "native scene did not start and establish its state mode");
    modern_require(model_id_reads[0] == 1 && !model_id_reads[1] && !accessory_id_reads[0] && !accessory_id_reads[1],
                   "native registration reread an ID after its preflight");
    router.finish_scene();
    modern_require(state.active_models && state.active_models->size() == 1 && state.assignments_ready && resources[0].count == 2,
                   "native warm cache did not hold exactly the validated object");
    modern_require(!filename_reads && !backing_path_reads && source_path_reads >= 2,
                   "native registration consumed a poisoned old path instead of the owned source service");
  }
  void Reject(HRESULT expected, const char* label, int allocation_after = -1) {
    // Give early writes and reset_draw_context distinguishable sentinel values.
    state.frame_time = -13.5f; state.current_model = model_ids[0] ? model_ids[0] : 0x9876;
    state.current_model_kind = ModelKind::accessory; state.subset = 17; state.draw_type = 19;
    state.blend_mode = 23; state.playing = true; state.clear_color = D3DCOLOR_XRGB(5, 6, 7);
    const State before = state;
    const ModelMap previous = state.active_models ? *state.active_models : ModelMap{};
    const auto before_calls = calls;
    const auto before_frame = frame_reads, before_color = color_reads, before_backing = backing_reads;
    const auto before_names = filename_reads, before_order = order_reads, before_materials = material_reads;
    const auto before_device = device.begin_calls;
    const auto before_ended = router.scene_ended(), before_initialized = router.initialized();
    const auto before_native = state.native_host();
    std::array<std::array<unsigned long, 3>, 4> refs{};
    for (unsigned i = 0; i < resources.size(); ++i) refs[i] = {resources[i].count, resources[i].add_calls, resources[i].release_calls};
    model_count_reads = accessory_count_reads = 0; model_id_reads = {}; accessory_id_reads = {};
    HRESULT result;
    const auto previous_fault = allocation_failure_after;
    allocation_failure_after = allocation_after;
    try { result = router.begin_scene(host, &device); }
    catch (...) { allocation_failure_after = previous_fault; throw; }
    allocation_failure_after = previous_fault;
    modern_require(result == expected, label);
    modern_require(device.begin_calls == before_device && router.scene_ended() == before_ended &&
                   router.initialized() == before_initialized && frame_reads == before_frame && color_reads == before_color &&
                   backing_reads == before_backing && filename_reads == before_names && order_reads == before_order && material_reads == before_materials,
                   "rejected native identity preparation entered device, time, metadata or initialization work");
    modern_require(calls.initialize == before_calls.initialize && calls.create == before_calls.create && calls.erase == before_calls.erase &&
                   calls.begin == before_calls.begin && calls.end == before_calls.end && calls.indexed == before_calls.indexed &&
                   calls.cleanup == before_calls.cleanup, "rejected native identity preparation dispatched callbacks");
    modern_require(state.native_host() == before_native && state.active_models == before.active_models && state.assignments_ready == before.assignments_ready &&
                   state.frame_time == before.frame_time && state.current_model == before.current_model &&
                   state.current_model_kind == before.current_model_kind && state.subset == before.subset &&
                   state.draw_type == before.draw_type && state.blend_mode == before.blend_mode && state.playing == before.playing &&
                   state.disabled == before.disabled && state.clear_color == before.clear_color && state.host_model_name == before.host_model_name,
                   "rejected native identity preparation changed draw or scene state");
    modern_require(state.object_backings.size() == before.object_backings.size(), "rejected native IDs changed backing-map size");
    for (const auto& item : before.object_backings) {
      const auto found = state.object_backings.find(item.first);
      modern_require(found != state.object_backings.end() && found->second.base == item.second.base && found->second.filename == item.second.filename,
                     "rejected native IDs overwrote a previous backing");
    }
    modern_require((state.active_models ? state.active_models->size() : 0) == previous.size(), "rejected native IDs replaced model cache");
    for (const auto& item : previous) {
      const auto found = state.active_models->find(item.first);
      modern_require(found != state.active_models->end() && found->second.id == item.second.id && found->second.kind == item.second.kind &&
                     found->second.source == item.second.source && found->second.retained_resource == item.second.retained_resource &&
                     found->second.source_path == item.second.source_path && found->second.filename == item.second.filename &&
                     found->second.order == item.second.order, "rejected native IDs mutated an existing model");
    }
    for (unsigned i = 0; i < resources.size(); ++i)
      modern_require(refs[i] == std::array<unsigned long, 3>{resources[i].count, resources[i].add_calls, resources[i].release_calls},
                     "rejected native identity preparation changed resource ownership");
    for (unsigned reads : model_id_reads) modern_require(reads <= 1, "native preparation reread a model ID");
    for (unsigned reads : accessory_id_reads) modern_require(reads <= 1, "native preparation reread an accessory ID");
  }
};

void NativeIdentityPreflight() {
  {
    NativeHost f;
    f.state.set_native_host(true);
    f.model_ids[0] = 0;
    f.Reject(E_INVALIDARG, "cold native zero ID was not rejected");
    modern_require(!f.router.initialized() && !f.calls.initialize, "cold ID rejection initialized MME");
    f.ResetInputs(); f.Warm();
  }
  for (int allocation_after : {0, 1}) {
    NativeHost f;
    f.state.set_native_host(true);
    f.Reject(E_OUTOFMEMORY, "cold native preflight allocation failure was not translated", allocation_after);
    f.ResetInputs(); f.Warm();
  }
  NativeHost f;
  f.Warm();
  f.ResetInputs(); f.throw_id_allocation = true;
  f.Reject(E_OUTOFMEMORY, "warm native getter allocation failure was not translated", 0);
  modern_require(f.model_id_reads[0] == 1,
                 "stable native alias capacity allocated scratch before reaching its ID getter");
  f.ResetInputs(); f.Warm();
  for (int scenario = 0; scenario < 12; ++scenario) {
    f.ResetInputs();
    switch (scenario) {
      case 0: f.models = 2; f.model_ids[1] = f.model_ids[0]; break;
      case 1: f.accessories = 1; f.accessory_ids[0] = f.model_ids[0]; break;
      case 2: f.accessories = 2; f.accessory_ids[1] = f.accessory_ids[0]; break;
      case 3: f.model_ids[0] = 0; break;
      case 4: f.accessories = 1; f.accessory_ids[0] = 0; break;
      case 5: f.models = -1; break;
      case 6: f.accessories = -1; break;
      case 7: f.models = 65536; f.accessories = 1; break;
      case 8: f.models = (std::numeric_limits<int>::max)(); f.accessories = (std::numeric_limits<int>::max)(); break;
      case 9: f.drift_count = true; break;
      case 10: f.throw_id = true; break;
      case 11: f.throw_id_allocation = true; break;
    }
    f.Reject(scenario == 10 ? E_FAIL : scenario == 11 ? E_OUTOFMEMORY : E_INVALIDARG,
             "warm invalid native identity set was not rejected");
    f.ResetInputs(); f.Warm();
  }
  f.ResetInputs(); f.reenter_id = true; f.state.frame_time = -61.0f;
  modern_require(f.router.begin_scene(f.host, &f.device) == S_OK && f.reentry_calls == 1 &&
                 f.reentry_result == D3DERR_INVALIDCALL && f.model_id_reads[0] == 1 &&
                 f.state.active_models->size() == 1 && f.resources[0].count == 2,
                 "native ID getter reentry prevented the validated outer begin from recovering");
  f.router.finish_scene();
  f.ResetInputs(); f.models = 2;
  const auto created_before = f.calls.create;
  modern_require(f.router.begin_scene(f.host, &f.device) == S_OK && f.model_id_reads[0] == 1 && f.model_id_reads[1] == 1 &&
                 f.calls.create == created_before + 1 && f.created[f.calls.create - 1] == UINT32_MAX &&
                 f.state.active_models->size() == 2 && f.resources[0].count == 2 && f.resources[1].count == 2,
                 "valid high-bit native IDs did not register independently after failures");
  for (unsigned index = 0; index < 2; ++index) {
    const auto& record = f.state.active_models->at(f.model_ids[index]);
    modern_require(uint32_t(reinterpret_cast<uintptr_t>(record.source)) != f.model_ids[index],
                   "native high-bit ID test accidentally used a truncated backing address");
    f.current_order = 7 + index;
    modern_require(f.router.draw_indexed_primitive(f.host, D3DPT_TRIANGLELIST, -1, 2, 3, 4, 5) == S_OK &&
                   f.state.current_model == f.model_ids[index], "native draw order did not recover the exact unsigned ID");
  }
  f.router.finish_scene();
  f.ResetInputs(); f.models = 2; f.accessories = 1;
  const auto before_accessory_create = f.calls.create;
  modern_require(f.router.begin_scene(f.host, &f.device) == S_OK && f.calls.create == before_accessory_create + 1 &&
                 f.created[f.calls.create - 1] == 0x101 && f.model_id_reads[0] == 1 && f.model_id_reads[1] == 1 &&
                 f.accessory_id_reads[0] == 1 && f.state.active_models->size() == 3 && f.resources[2].count == 2,
                 "valid distinct model and accessory IDs did not coexist");
  f.current_order = -1;
  modern_require(f.router.draw_indexed_primitive(f.host, D3DPT_TRIANGLELIST, -1, 2, 3, 4, 5) == S_OK &&
                 f.state.current_model == 0x101 && f.state.current_model_kind == ModelKind::accessory,
                 "native accessory draw did not recover its independent ID");
  f.router.finish_scene();
  f.ResetInputs(); f.models = 2;
  const auto before_accessory_delete = f.calls.erase;
  modern_require(f.router.begin_scene(f.host) == S_OK && f.calls.erase == before_accessory_delete + 1 &&
                 f.deleted[f.calls.erase - 1] == 0x101 && f.state.active_models->size() == 2 && f.resources[2].count == 1,
                 "native accessory removal affected model identities or retained its resource");
  f.router.finish_scene();
  const auto deleted_before = f.calls.erase;
  f.ResetInputs(); f.models = 0;
  modern_require(f.router.begin_scene(f.host) == S_OK && f.calls.erase == deleted_before + 2 &&
                 f.state.active_models->empty() && f.resources[0].count == 1 && f.resources[1].count == 1,
                 "native high-bit ID removal leaked resources or callbacks");
  const auto first_deleted = f.deleted[deleted_before], second_deleted = f.deleted[deleted_before + 1];
  modern_require((first_deleted == UINT32_C(0x80000000) && second_deleted == UINT32_MAX) ||
                 (second_deleted == UINT32_C(0x80000000) && first_deleted == UINT32_MAX),
                 "native deletion changed unsigned ID values");
  f.router.finish_scene();
}

void ProjectedAliasesAcrossSceneFrames() {
  mikumikustudio::facade_native::ObjectAliases aliases;
  const MmsObjectRef modelA{{UINT64_C(0x100000005), 17}, 2};
  const MmsObjectRef modelB{{UINT64_C(0x200000005), 17}, 2};
  MmsObjectRef accessory{{UINT64_C(0x100000005), 18}, 2};
  NativeHost f;
  f.models = 2;
  f.accessories = 1;
  f.model_ids = {aliases.project(MMS_OBJECT_MODEL, modelA), aliases.project(MMS_OBJECT_MODEL, modelB)};
  f.accessory_ids[0] = aliases.project(MMS_OBJECT_ACCESSORY, accessory);
  const unsigned first = f.model_ids[0], second = f.model_ids[1], child = f.accessory_ids[0];
  modern_require(first && second && child && first != second && first != child && second != child,
                 "colliding full native references did not receive independent aliases");

  auto draw = [&](int order, unsigned alias, ModelKind kind) {
    f.current_order = order;
    modern_require(f.router.draw_indexed_primitive(f.host, D3DPT_TRIANGLELIST, -1, 2, 3, 4, 5) == S_OK &&
                   f.state.current_model == alias && f.state.current_model_kind == kind,
                   "draw routed a projected alias to the wrong object");
  };
  modern_require(f.router.begin_scene(f.host, &f.device) == S_OK && f.calls.create == 3 &&
                 f.state.active_models->size() == 3, "Router rejected coexisting low-32 collisions");
  draw(7, first, ModelKind::pmd);
  draw(8, second, ModelKind::pmd);
  draw(-1, child, ModelKind::accessory);
  f.router.finish_scene();

  f.accessories = 0;
  modern_require(f.router.begin_scene(f.host, &f.device) == S_OK && f.calls.create == 3 && f.calls.erase == 1 &&
                 f.deleted[0] == child && f.state.active_models->count(child) == 0 && f.resources[2].count == 1,
                 "removal failed to retire the colliding accessory independently");
  f.router.finish_scene();

  ++accessory.generation;
  f.accessories = 1;
  f.accessory_ids[0] = aliases.project(MMS_OBJECT_ACCESSORY, accessory);
  const auto replacement = f.accessory_ids[0];
  modern_require(replacement && replacement != child && replacement != first && replacement != second &&
                 aliases.project(MMS_OBJECT_MODEL, modelB) == second && aliases.project(MMS_OBJECT_MODEL, modelA) == first,
                 "same-slot reconstruction reused an alias or disturbed a surviving model");
  modern_require(f.router.begin_scene(f.host, &f.device) == S_OK && f.calls.create == 4 && f.calls.erase == 1 &&
                 f.created[3] == replacement && f.state.active_models->count(child) == 0,
                 "new generation failed to produce a distinct creation callback");
  draw(-1, replacement, ModelKind::accessory);
  f.router.finish_scene();
}

void NativeSourcePathPreflight() {
  {
    NativeHost f;
    f.state.object_backings[0xDEAD] = {reinterpret_cast<std::byte*>(f.storage[3].data()), L"retained-classic-path"};
    f.throw_path_allocation = true;
    f.Reject(E_OUTOFMEMORY, "cold native source-path allocation failure was not translated");
    modern_require(!f.state.native_host() && !f.router.initialized() && f.source_path_reads == 1,
                   "cold native source failure published a mode transition or initialized MME");
    f.ResetInputs(); f.Warm();
  }
  {
    NativeHost f;
    f.models = 0; f.host.object_source_path = nullptr;
    f.host.pmd_filename = f.host.accessory_filename = nullptr;
    modern_require(f.router.begin_scene(f.host, &f.device) == S_OK && !f.source_path_reads && !f.calls.create,
                   "empty native startup required a path callback or queried an old filename");
    f.router.finish_scene();
    modern_require(can_capture_assignments(f.host, f.state), "empty native assignments were not capture-ready");
    modern_require(!set_project_preview(true), "native empty preview fixture was already enabled");
    const auto before_initialize = f.calls.initialize;
    modern_require(f.router.begin_scene(f.host, &f.device) == S_OK && f.calls.initialize == before_initialize && !f.source_path_reads,
                   "empty native preview changed its original device-only behavior");
    modern_require(set_project_preview(false), "native empty preview flag was not restored");
  }
  {
    NativeHost f;
    f.host.object_source_path = nullptr;
    modern_require(!set_project_preview(true), "native path rejection preview fixture was already enabled");
    f.Reject(E_UNEXPECTED, "nonempty native preview bypassed the missing source-path service");
    modern_require(set_project_preview(false), "native path rejection preview flag was not restored");
  }
  {
    NativeHost f;
    f.Warm();
    const auto original = f.paths[0];
    for (int scenario = 0; scenario != 17; ++scenario) {
      f.ResetInputs(); f.paths[0] = original;
      HRESULT expected = E_INVALIDARG;
      int allocation_after = -1;
      switch (scenario) {
        case 0: f.host.object_source_path = nullptr; expected = E_UNEXPECTED; break;
        case 1: f.path_result = MMS_E_NOT_READY; expected = E_FAIL; break;
        case 2: f.path_copy_result = MMS_E_STALE; expected = E_FAIL; break;
        case 3: f.path_copy_result = MMS_E_MEMORY; expected = E_OUTOFMEMORY; break;
        case 4: f.copy_size_drift = true; break;
        case 5: f.missing_path_nul = true; break;
        case 6: f.paths[0].clear(); break;
        case 7: f.paths[0] = std::wstring{L'C', L':', L'\\', wchar_t(0xD800)}; break;
        case 8: f.paths[0] = std::wstring(L"C:\\visible\0hidden.pmx", 21); break;
        case 9: f.override_path_required = true; f.path_required = 1; break;
        case 10: f.override_path_required = true; f.path_required = 1024 * 1024 + 2; break;
        case 11: f.throw_path = true; expected = E_FAIL; break;
        case 12: f.throw_path_allocation = true; expected = E_OUTOFMEMORY; break;
        case 13: allocation_after = 0; expected = E_OUTOFMEMORY; break;
        case 14: f.path_result = MMS_E_UNSUPPORTED; expected = E_FAIL; break;
        case 15: f.paths[0] = std::wstring(400000, L'\u540D'); break;
        case 16: f.paths[0] = L"C:\\canonical\\" + std::wstring(110, L'\u540D') + L"\U0001F642-model.pmx"; break;
      }
      const auto failureLabel = "warm invalid native source path entered registration; scenario=" + std::to_string(scenario);
      f.Reject(expected, failureLabel.c_str(), allocation_after);
      modern_require(can_capture_assignments(f.host, f.state) == (scenario == 13),
                     "assignment readiness did not reflect the current source-path service after rejection");
      f.ResetInputs(); f.paths[0] = original; f.Warm();
      modern_require(can_capture_assignments(f.host, f.state), "native paths did not recover after rejection");
    }
  }
  {
    NativeHost f;
    f.models = f.accessories = 1;
    f.paths[0] = L"C:\\canonical\\" + std::wstring(30, L'\u540D') + L"\U0001F642-model.pmx";
    f.paths[2] = L"C:\\canonical\\" + std::wstring(35, L'\u5F62') + L"\U0001F600-accessory.x";
    // Native registration must not depend on the legacy filename getters.
    f.host.pmd_filename = f.host.accessory_filename = nullptr;
    modern_require(f.router.begin_scene(f.host, &f.device) == S_OK && f.calls.create == 2 &&
                   f.state.active_models->size() == 2 && !f.filename_reads && !f.backing_path_reads,
                   "native model and accessory paths depended on poisoned legacy filename/backing fields");
    for (unsigned i = 0; i < 2; ++i) {
      const unsigned slot = i ? 2 : 0;
      const auto alias = i ? f.accessory_ids[0] : f.model_ids[0];
      const auto& record = f.state.active_models->at(alias);
      modern_require(f.created_filenames[i].size() < 256 && record.filename == f.created_filenames[i] &&
                     record.source_path == f.paths[slot] && f.state.object_backing(alias).filename == f.paths[slot],
                     "native create callback lost its safe complete Unicode model/accessory filename");
    }
    f.router.finish_scene();
    modern_require(can_capture_assignments(f.host, f.state), "full Unicode native registration was not capture-ready");
    const auto source = f.state.active_models->at(f.model_ids[0]).source;
    const auto before_create = f.calls.create, before_delete = f.calls.erase;
    f.paths[0] += L".changed";
    modern_require(!can_capture_assignments(f.host, f.state), "same-alias path drift borrowed the old registered source path");
    modern_require(f.router.begin_scene(f.host, &f.device) == S_OK && f.calls.create == before_create + 1 &&
                   f.calls.erase == before_delete + 1 && f.state.active_models->at(f.model_ids[0]).source == source &&
                   f.state.active_models->at(f.model_ids[0]).source_path == f.paths[0],
                   "same-alias/resource path change did not register its new complete canonical filename");
    f.router.finish_scene();
    modern_require(can_capture_assignments(f.host, f.state), "new canonical filename was not capture-ready after registration");
    const auto before_source_create = f.calls.create;
    f.base_offset[0] = f.base_offset[0] ? 0 : 1;
    f.storage[0][f.base_offset[0]] = &f.resources[0];
    modern_require(!can_capture_assignments(f.host, f.state), "same alias and resource hid a changed native source address");
    modern_require(f.router.begin_scene(f.host, &f.device) == S_OK && f.calls.create == before_source_create + 1 &&
                   f.state.active_models->at(f.model_ids[0]).source == f.storage[0].data() + f.base_offset[0],
                   "native source replacement did not refresh the registered canonical object");
    f.router.finish_scene();
    const auto prior_alias = f.model_ids[0];
    f.model_ids[0] = UINT32_C(0x80000001);
    modern_require(!can_capture_assignments(f.host, f.state), "an ordinal replacement reused a previous alias snapshot");
    modern_require(f.router.begin_scene(f.host, &f.device) == S_OK && !f.state.active_models->count(prior_alias) &&
                   f.state.active_models->at(f.model_ids[0]).source_path == f.paths[0] && !f.filename_reads && !f.backing_path_reads,
                   "same-slot alias replacement used an old filename or source identity");
    f.router.finish_scene();
    f.reenter_path = true; f.reentry_calls = 0;
    modern_require(f.router.begin_scene(f.host, &f.device) == S_OK && f.reentry_calls == 1 && f.reentry_result == D3DERR_INVALIDCALL,
                   "source-path callback reentry corrupted the prepared outer scene");
    f.router.finish_scene();
    modern_require(can_capture_assignments(f.host, f.state), "path callback reentry prevented final capture readiness");
  }
}

void NativePointSourcePathPreflight() {
  {
    NativeHost f;
    f.models = f.accessories = 2;
    f.EnablePoint();
    f.host.object_source_path = nullptr;
    modern_require(f.router.begin_scene(f.host, &f.device) == S_OK && f.calls.create == 4 && !f.source_path_reads &&
                   f.point_path_reads == 8 && f.point_model_reads == std::array<unsigned, 2>{2, 2} &&
                   f.point_accessory_reads == std::array<unsigned, 2>{2, 2},
                   "native point registration did not read exactly its model/accessory dense rows after one alias preflight");
    f.router.finish_scene();
    f.host.object_source_path = NativeHost::SourcePath;
    const auto capture = [&](bool expected) {
      f.model_count_reads = f.accessory_count_reads = 0;
      f.model_id_reads = {}; f.accessory_id_reads = {};
      const State before = f.state;
      const ModelMap before_models = *f.state.active_models;
      const auto before_calls = f.calls;
      std::array<unsigned long, 4> before_refs{};
      for (unsigned i = 0; i < f.resources.size(); ++i) before_refs[i] = f.resources[i].count;
      modern_require(can_capture_assignments(f.host, f.state) == expected, "native point capture returned the wrong cohort result");
      modern_require(f.state.active_models == before.active_models && f.state.assignments_ready == before.assignments_ready &&
                     f.state.native_host() == before.native_host() && f.state.frame_time == before.frame_time &&
                     f.state.current_model == before.current_model && f.state.current_model_kind == before.current_model_kind &&
                     f.state.subset == before.subset && f.state.draw_type == before.draw_type &&
                     f.state.disabled == before.disabled && f.state.object_backings.size() == before.object_backings.size() &&
                     f.calls.initialize == before_calls.initialize && f.calls.create == before_calls.create &&
                     f.calls.erase == before_calls.erase && f.calls.begin == before_calls.begin && f.calls.end == before_calls.end,
                     "native point capture changed scene state or dispatched callbacks");
      for (const auto& item : before_models) {
        const auto found = f.state.active_models->find(item.first);
        modern_require(found != f.state.active_models->end() && found->second.source == item.second.source &&
                       found->second.source_path == item.second.source_path && found->second.filename == item.second.filename &&
                       found->second.retained_resource == item.second.retained_resource && found->second.kind == item.second.kind &&
                       found->second.order == item.second.order,
                       "native point capture changed a registered object");
      }
      for (const auto& item : before.object_backings) {
        const auto found = f.state.object_backings.find(item.first);
        modern_require(found != f.state.object_backings.end() && found->second.base == item.second.base &&
                       found->second.filename == item.second.filename, "native point capture changed an owned backing");
      }
      for (unsigned i = 0; i < f.resources.size(); ++i)
        modern_require(f.resources[i].count == before_refs[i], "native point capture changed COM ownership");
    };
    const auto before_capture = f.point_path_reads;
    capture(true);
    modern_require(f.point_path_reads == before_capture + 8 && !f.source_path_reads &&
                   f.model_id_reads == std::array<unsigned, 2>{2, 2} && f.accessory_id_reads == std::array<unsigned, 2>{2, 2},
                   "native point capture repeated whole-alias queries per object or used the poisoned slow service");
    auto before_reject = f.point_path_reads;
    const auto original = f.model_ids[0];
    f.model_ids[0] = 0;
    capture(false);
    modern_require(f.point_path_reads == before_reject && !f.source_path_reads,
                   "zero native capture alias reached the trusted point service");
    f.model_ids[0] = original;
    const auto accessory = f.accessory_ids[1];
    f.accessory_ids[1] = f.model_ids[0];
    capture(false);
    modern_require(f.point_path_reads == before_reject && !f.source_path_reads,
                   "cross-kind duplicate capture aliases reached the trusted point service");
    f.accessory_ids[1] = accessory;
    f.drift_alias_after_point = true;
    capture(false);
    modern_require(f.point_path_reads == before_reject + 8 && f.model_ids[0] != original && !f.source_path_reads,
                   "native capture missed alias drift after its last point read");
    f.model_ids[0] = original;
    before_reject = f.point_path_reads;
    f.drift_count_after_point = true;
    capture(false);
    modern_require(f.point_path_reads == before_reject + 8 && f.models == 3 && !f.source_path_reads,
                   "native capture missed count drift after its last point read");
    f.models = 2;
    capture(true);
  }
  {
    NativeHost f;
    f.Warm();
    for (int scenario = 0; scenario != 8; ++scenario) {
      f.ResetInputs(); f.EnablePoint();
      HRESULT expected = E_FAIL;
      int allocation_after = -1;
      switch (scenario) {
        case 0: f.path_result = MMS_E_STALE; break;
        case 1: f.path_result = MMS_E_NOT_READY; break;
        case 2: f.path_result = MMS_E_MEMORY; expected = E_OUTOFMEMORY; break;
        case 3: f.path_copy_result = MMS_E_STALE; break;
        case 4: f.copy_size_drift = true; expected = E_INVALIDARG; break;
        case 5: f.missing_path_nul = true; expected = E_INVALIDARG; break;
        case 6: f.throw_path_allocation = true; expected = E_OUTOFMEMORY; break;
        case 7: allocation_after = 0; expected = E_OUTOFMEMORY; break;
      }
      const auto slow_before = f.source_path_reads, point_before = f.point_path_reads;
      f.Reject(expected, "failed point path query published state or fell back to a poisoned slow query", allocation_after);
      modern_require(f.source_path_reads == slow_before && f.point_path_reads > point_before,
                     "native point failure was retried through the generic alias service");
      f.ResetInputs(); f.Warm();
    }
    for (int scenario = 0; scenario != 4; ++scenario) {
      f.ResetInputs(); f.EnablePoint();
      switch (scenario) {
        case 0: f.model_ids[0] = 0; break;
        case 1: f.models = 2; f.model_ids[1] = f.model_ids[0]; break;
        case 2: f.accessories = 1; f.accessory_ids[0] = f.model_ids[0]; break;
        case 3: f.drift_count = true; break;
      }
      const auto slow_before = f.source_path_reads, point_before = f.point_path_reads;
      f.Reject(E_INVALIDARG, "native identity validation did not precede point projection");
      modern_require(f.source_path_reads == slow_before && f.point_path_reads == point_before,
                     "an invalid alias cohort reached a native path callback");
      f.ResetInputs(); f.Warm();
    }
  }
}
}
#include "saved_path_projection_checks.inc"
int main() {
  try {
    {
      State names;
      names.models[123].kind = ModelKind::pmd;
      names.models[123].materials.push_back({L"", L"stale disk name", L"stale English"});
      names.host_model_name = [](std::uint32_t id, std::uint32_t kind, std::uint32_t index,
                                std::uint32_t language, std::uint32_t mode, wchar_t* out, std::uint32_t capacity) -> std::uint32_t {
        require(id == 123 && kind == 4 && mode == 1);
        if (index) return 0;
        const wchar_t* value = language ? L"Live English" : L"更新材质_😀";
        const auto required = std::uint32_t(std::wcslen(value) + 1);
        if (out && capacity >= required) std::memcpy(out, value, required * sizeof(wchar_t));
        return required;
      };
      require(std::wcscmp(names.material_name(123, 0, false), L"更新材质_😀") == 0);
      require(std::wcscmp(names.material_name(123, 0, true), L"Live English") == 0);
      require(names.material_name(123, 1, false) == nullptr);
      names.models[123].kind = ModelKind::accessory;
      require(std::wcscmp(names.material_name(123, 0, false), L"更新材质_😀") == 0);
      names.host_model_name = nullptr;
      require(names.material_name(123, 0, false) == nullptr);
      names.models.erase(123);
      require(names.material_name(123, 0, false) == nullptr);
    }

    State state;
    Resource resource;
    host_memory[0] = &resource;
    state.index_buffers.insert(&resource);
    state.record_host_output(host_memory, L"missing-test.pmd");
    state.observe_file_open(L"existing.pmm", GENERIC_READ);
    require(set_accessory_preparation(TRUE) == FALSE);
    const BOOL nested = set_accessory_preparation(TRUE);
    require(nested == TRUE);
    state.record_host_output(host_memory, L"private.x");
    state.observe_file_open(L"private.pmm", GENERIC_READ);
    record_texture_output(state, L"private.bmp", nullptr);
    require(set_accessory_preparation(nested) == TRUE && accessory_preparation_active());
    require(set_accessory_preparation(FALSE) == TRUE);
    require(state.object_backing(id(0)).filename == L"missing-test.pmd" && state.toon_textures.empty());
    const auto* opened = state.take_loaded_pmm();
    require(opened && std::wcscmp(opened, L"existing.pmm") == 0);
    record_texture_output(state, L"published.bmp", nullptr);
    require(state.toon_textures.size() == 1);
    HostApi host;
    host.frame_time = frame_time;
    host.pmd_count = one; host.accessory_count = zero;
    host.pmd_id = id; host.accessory_id = id;
    host.pmd_filename = filename; host.accessory_filename = filename;
    host.pmd_material_count = material_count; host.accessory_material_count = material_count;
    host.pmd_order = order; host.accessory_order = order;
    host.current_object = current; host.current_material = zero; host.current_technic = technic;
    Callbacks callbacks;
    callbacks.initialize = initialize; callbacks.begin_scene = begin; callbacks.end_scene = end;
    callbacks.create_model = create; callbacks.delete_model = erase;
    callbacks.draw_primitive = draw; callbacks.draw_indexed_primitive = indexed;
    callbacks.lost_device = lost; callbacks.reset_device = reset; callbacks.cleanup = cleanup;
    {
      Device preview_device;
      SceneRouter preview(&preview_device, state, callbacks);
      require(!set_project_preview(true));
      require(preview.begin_scene(host) == S_OK && preview_device.begin_calls == 1);
      require(preview.draw_primitive(D3DPT_TRIANGLELIST, 4, 5) == S_OK && preview_device.draw_calls == 1);
      preview.finish_scene();
      require(!preview.initialized() && counters.create == 0 && counters.begin == 0 && counters.end == 0);
      preview_device.reset_result = S_OK;
      require(preview.reset(nullptr) == S_OK && preview_device.reset_calls == 1);
      if (counters.lost != 0 || counters.reset != 0)
        throw std::runtime_error("reset dispatched MME callbacks before initialization");
      require(set_project_preview(false));
    }
    Device device;
    SceneRouter router(&device, state, callbacks);
    require(router.begin_scene(host) == S_OK);
    require(counters.initialize == 1 && counters.create == 1 && counters.begin == 1 && device.begin_calls == 1 && state.frame_time == 3.5f && resource.count == 2 && state.active_models && state.active_models->size() == 1);
    // The first submission may be the plugin's own draw. It must reach
    // the active scene once, with no host assignment, even on failure.
    static State* nestedState;
    static unsigned nestedCalls;
    nestedState = &state;
    static const auto checkNested = []() {
      const auto& s = *nestedState;
      require(!s.current_model && s.subset == ~std::uint32_t{} && !s.draw_type && !s.effect_file_used &&
              !s.blend_mode && !s.texture && !s.sphere_texture && !s.sphere_used && !s.texture_used);
      ++nestedCalls;
    };
    callbacks.draw_indexed_primitive = [](IDirect3DDevice9*, D3DPRIMITIVETYPE, INT, UINT, UINT, UINT, UINT) {
      checkNested();
      return E_FAIL;
    };
    callbacks.draw_primitive = [](IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT) {
      checkNested();
      return D3DERR_DEVICELOST;
    };
    state.current_model = 17;
    state.current_model_kind = ModelKind::pmd;
    state.draw_type = 2;
    state.subset = 23;
    state.blend_mode = 1;
    state.sphere_texture = state.texture = reinterpret_cast<IDirect3DBaseTexture9*>(0x4444);
    state.effect_file_used = state.texture_used = state.sphere_used = true;
    require(router.draw_callback_indexed(D3DPT_TRIANGLELIST, -1, 2, 3, 4, 5) == E_FAIL);
    require(router.draw_callback_primitive(D3DPT_TRIANGLELIST, 4, 5) == D3DERR_DEVICELOST);
    require(nestedCalls == 2 && state.current_model == 17 && state.current_model_kind == ModelKind::pmd &&
            state.draw_type == 2 && state.subset == 23 && state.blend_mode == 1 && state.texture &&
            state.sphere_texture == state.texture && state.effect_file_used && state.texture_used && state.sphere_used);
    callbacks.draw_indexed_primitive = indexed;
    callbacks.draw_primitive = draw;
    require(router.draw_indexed_primitive(host, D3DPT_TRIANGLELIST, -1, 2, 3, 4, 5) == S_OK);
    require(counters.indexed == 1 && state.current_model == id(0) && state.subset == 0 && state.draw_type == 2 && state.blend_mode == 1);
    require(router.draw_primitive(D3DPT_TRIANGLELIST, 4, 5) == S_OK && counters.draw == 1 && state.current_model == 0 && state.subset == 0xffffffff);
    router.finish_scene(); router.finish_scene();
    require(counters.end == 1);
    require(router.draw_primitive(D3DPT_TRIANGLELIST, 4, 5) == S_OK && device.draw_calls == 1);
    require(router.reset(nullptr) == D3DERR_DEVICELOST && counters.lost == 1 && counters.reset == 1 && device.reset_calls == 1 && state.reset_window == reinterpret_cast<HWND>(0x1111));
    host_count = 0;
    require(router.begin_scene(host) == S_OK && counters.initialize == 1 && counters.erase == 1 && resource.count == 1 && state.active_models && state.active_models->empty());
    router.cleanup(); require(counters.cleanup == 1 && !router.initialized());
    IDirect3DTexture9* output = reinterpret_cast<IDirect3DTexture9*>(0x4444);
    record_texture_output(state, L"DATA\\toon02.bmp", &output);
    require(state.toon_textures.count(L"toon02.bmp") == 1 && state.toon_textures.count(L"DATA/toon02.bmp") == 0);
    record_texture_output(state, L"custom\\toon02.bmp", &output);
    require(state.toon_textures.count(L"custom/toon02.bmp") == 1);
    output = reinterpret_cast<IDirect3DTexture9*>(0x5555);
    record_texture_output(state, L"custom\\toon02.bmp", &output);
    require(state.toon_textures.at(L"custom/toon02.bmp").resolve() == output);
    output = nullptr;
    record_texture_output(state, L"custom\\toon02.bmp", &output);
    require(state.toon_textures.at(L"custom/toon02.bmp").resolve() == nullptr);
    IDirect3DTexture9* sharedFirst[]{reinterpret_cast<IDirect3DTexture9*>(0x6666), nullptr};
    IDirect3DTexture9* sharedReload[]{reinterpret_cast<IDirect3DTexture9*>(0x7777), nullptr};
    record_texture_output(state, L"data\\toon01.bmp", sharedFirst + 1);
    require(state.toon_textures.at(L"").resolve() == sharedFirst[0]);
    record_texture_output(state, L"data\\toon01.bmp", sharedReload + 1);
    require(state.toon_textures.at(L"").resolve() == sharedReload[0]);
    Runtime runtime(state);
    runtime.callbacks = callbacks;
    auto* wrapper = runtime.wrap(&device);
    require(wrapper && wrapper != &device && runtime.wrap(&device) == wrapper && runtime.unwrap(wrapper) == &device && device.references == 2);
    // Draws issued inside a device callback use their own render state.
    // The next host draw must still reach MME just once.
    runtime.host = host;
    runtime.host.current_object = zero;
    static IDirect3DDevice9* callbackDevice = nullptr;
    runtime.host.device_callback_active = [](IDirect3DDevice9* d) noexcept -> BOOL { return d == callbackDevice; };
    callbackDevice = wrapper;
    const auto nativeDraws = device.draw_calls, routed = counters.draw, indexedDraws = counters.indexed;
    state.current_model = 17;
    state.subset = 23;
    require(wrapper->DrawPrimitive(D3DPT_TRIANGLELIST, 4, 5) == S_OK);
    require(wrapper->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, -1, 2, 3, 4, 5) == D3DERR_DEVICELOST);
    require(counters.draw == routed && counters.indexed == indexedDraws && device.draw_calls == nativeDraws + 2);
    require(state.current_model == 17 && state.subset == 23);
    callbackDevice = nullptr;
    require(wrapper->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, -1, 2, 3, 4, 5) == S_OK);
    require(wrapper->DrawPrimitive(D3DPT_TRIANGLELIST, 4, 5) == S_OK);
    require(counters.draw == routed + 1 && counters.indexed == indexedDraws + 1 && device.draw_calls == nativeDraws + 2);
    require(wrapper->Release() == 0 && runtime.device_wrappers.empty());
    host_count = 1;
    host.object_backing = backing;
    State native_state;
    native_state.clear_color = D3DCOLOR_XRGB(255, 255, 255);
    host.scene_clear_color = [](IDirect3DDevice9*, D3DCOLOR* color) noexcept -> BOOL {
      *color = 0;
      return TRUE;
    };
    SceneRouter native_router(&device, native_state, callbacks);
    require(native_router.begin_scene(host, &device) == S_OK && native_state.active_models->size() == 1);
    require(!can_capture_assignments(host, native_state));
    native_router.finish_scene();
    require(can_capture_assignments(host, native_state));
    native_state.observe_file_open(L"pending-project.pmm", GENERIC_READ);
    require(!can_capture_assignments(host, native_state));
    require(native_state.take_loaded_pmm());
    host_path = L"replaced-model.pmd";
    require(!can_capture_assignments(host, native_state));
    host_path = L"missing-wide-model.pmd";
    ++host_order;
    require(!can_capture_assignments(host, native_state));
    --host_order;
    require(can_capture_assignments(host, native_state));
    require(native_state.clear_color == 0);
    host.scene_clear_color = [](IDirect3DDevice9*, D3DCOLOR* color) noexcept -> BOOL {
      *color = D3DCOLOR_XRGB(255, 255, 255);
      return FALSE;
    };
    require(native_state.object_backing(id(0)).base == reinterpret_cast<std::byte*>(host_memory));
    require(native_state.object_backing(id(0)).filename == L"missing-wide-model.pmd");
    const auto createdBeforeReplacement = counters.create, deletedBeforeReplacement = counters.erase;
    Resource replacement;
    host_memory[0] = &replacement;
    require(!can_capture_assignments(host, native_state));
    // PMM reload can reuse the object address while the old GPU resource is
    // still retained by an effect. Its nonzero reference count is not identity.
    require(native_router.begin_scene(host, &device) == S_OK && native_state.clear_color == 0);
    require(counters.erase == deletedBeforeReplacement + 1 && counters.create == createdBeforeReplacement + 1 &&
        resource.count == 1 && replacement.count == 2 &&
        native_state.active_models->at(id(0)).retained_resource == &replacement);
    require(native_router.begin_scene(host) == S_OK && counters.create == createdBeforeReplacement + 1 &&
        counters.erase == deletedBeforeReplacement + 1);
    native_router.cleanup();
    require(replacement.count == 1);
    host_count = 0;
    State failed_state;
    Device failed_device;
    Callbacks failed_callbacks = callbacks;
    failed_callbacks.initialize = initialize_failure;
    SceneRouter failed_router(&failed_device, failed_state, failed_callbacks);
    require(failed_router.begin_scene(host) == S_OK && failed_device.begin_calls == 0 && failed_state.disabled && !failed_router.initialized());
    host.report_initialization_failure = report_init_failure;
    require(failed_router.begin_scene(host) == S_OK && failed_router.begin_scene(host) == S_OK);
    require(reported_init_failures == std::vector<BOOL>{TRUE});
    failed_state.effect = reinterpret_cast<ID3DXEffect*>(&resource); // presence only during failed initialization
    require(failed_router.begin_scene(host) == S_OK && failed_router.begin_scene(host) == S_OK);
    require(reported_init_failures == std::vector<BOOL>{TRUE, FALSE} && failed_device.begin_calls == 0);
    failed_state.effect = nullptr;
    show_init_dialog = TRUE;
    // No owner window in this fixture. An interactive host is consulted again for each retry.
    require(failed_router.begin_scene(host) == S_OK && failed_router.begin_scene(host) == S_OK);
    require(reported_init_failures == std::vector<BOOL>{TRUE, FALSE, TRUE, TRUE});
    const auto lostBefore = counters.lost, resetBefore = counters.reset;
    require(failed_router.reset(nullptr) == D3DERR_DEVICELOST && failed_device.reset_calls == 1);
    require(counters.lost == lostBefore && counters.reset == resetBefore);
    SavedPathProjectionChecks();
    NativeBackingBoundary();
    NativeIdentityPreflight();
    ProjectedAliasesAcrossSceneFrames();
    NativeSourcePathPreflight();
    NativePointSourcePathPreflight();
    std::cout << "Model discovery/lifecycle, draw ABI, reset-on-failure, texture aliases and COM lifetime passed\n";
    return 0;
  } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
