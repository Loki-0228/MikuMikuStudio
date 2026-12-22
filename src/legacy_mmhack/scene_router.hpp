#pragma once
#include "callbacks.hpp"
#include "host_api.hpp"
#include <vector>
namespace mme_re::mmhack {
bool set_project_preview(bool enabled) noexcept;
bool can_capture_assignments(const HostApi& host, const State& state) noexcept;
using AssignmentCaptureWriter = HRESULT (WINAPI*)(void*, const wchar_t*);
using AssignmentCaptureSink = HRESULT (WINAPI*)(void*, const void*, std::uint64_t);
HRESULT capture_assignments(const HostApi& host, State& state, const wchar_t* temporaryPmm,
    AssignmentCaptureWriter writer, void* writerContext, AssignmentCaptureSink sink, void* sinkContext) noexcept;
// Recovered operations shared by a future complete IDirect3DDevice9 wrapper.
class SceneRouter {
public:
  SceneRouter(IDirect3DDevice9* device, State& state, const Callbacks& callbacks) noexcept;
  HRESULT begin_scene(const HostApi& host, IDirect3DDevice9* host_device = nullptr);
  void mark_scene_started(IDirect3DSurface9* captured_render_target) noexcept;
  void finish_scene();
  void finish_if_target(IDirect3DSurface9* target);
  HRESULT draw_callback_primitive(D3DPRIMITIVETYPE, UINT start, UINT count);
  HRESULT draw_callback_indexed(D3DPRIMITIVETYPE, INT base, UINT minimum, UINT vertices, UINT start, UINT count);
  HRESULT draw_primitive(D3DPRIMITIVETYPE, UINT start_vertex, UINT primitive_count);
  HRESULT draw_indexed_primitive(const HostApi&, D3DPRIMITIVETYPE, INT base_vertex, UINT minimum_vertex, UINT vertex_count, UINT start_index, UINT primitive_count);
  HRESULT clear(DWORD count, const D3DRECT* rectangles, DWORD flags, D3DCOLOR color, float z, DWORD stencil);
  HRESULT reset(D3DPRESENT_PARAMETERS* presentation, HostApi::ResetTrace trace = nullptr);
  void cleanup();
  bool initialized() const noexcept { return initialized_; }
  bool scene_ended() const noexcept { return ended_; }
private:
  HRESULT initialize(const HostApi& host);
  HRESULT prepare_native_aliases(const HostApi& host, int& models, int& accessories) noexcept;
  HRESULT prepare_native_paths(const HostApi& host, int models) noexcept;
  // Reused scratch only. Failed preparation never publishes model/backing state.
  std::vector<ModelId> native_aliases_, native_alias_order_;
  struct NativePath { std::wstring source; std::string filename; };
  std::vector<NativePath> native_paths_;
  std::vector<wchar_t> native_path_scratch_;
  bool native_begin_active_ = false;
  const char* last_silent_init_error_ = nullptr;
  IDirect3DDevice9* device_; // borrowed
  State& state_;
  const Callbacks& callbacks_;
  ModelMap models_;
  std::unordered_map<int, ModelId> draw_orders_;
  IDirect3DSurface9* render_target_ = nullptr; // borrowed
  bool initialized_ = false;
  bool ended_ = false;
};
}
