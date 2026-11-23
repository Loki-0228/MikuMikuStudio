#ifndef MMS_LEGACY_VIEWPORT_H
#define MMS_LEGACY_VIEWPORT_H

#include <d3d9.h>

#define MMS_LEGACY_EDITOR_VIEWPORT_PRESENT_V1_EXPORT "MMSLegacyEditorViewportPresentV1"
#define MMS_LEGACY_VIEWPORT_COMPOSITION_V1_EXPORT "MMSLegacyViewportCompositionV1"
#define MMS_LEGACY_SCENE_CLEAR_COLOR_V1_EXPORT "MMSLegacySceneClearColorV1"

/* Optional host export. During the host's BeginScene for this device, return
   TRUE and the ARGB color used to clear that scene. FALSE leaves color alone. */
typedef BOOL (__cdecl *MmsLegacySceneClearColorFnV1)(IDirect3DDevice9* device, D3DCOLOR* color)
#ifdef __cplusplus
    noexcept
#endif
    ;

/* Optional host export resolved from GetModuleHandleW(NULL). Call from the
   device's Present implementation with the original device, window, and
   rectangle pointers. TRUE requests nonblocking editor presentation. Return
   D3DERR_WASSTILLDRAWING when busy so the host can schedule a retry. The
   request applies only to that call. FALSE or an absent export selects the
   device's ordinary presentation behavior. */
typedef BOOL (__cdecl *MmsLegacyEditorViewportPresentFnV1)(
    IDirect3DDevice9* device, HWND window, const RECT* source, const RECT* destination)
#ifdef __cplusplus
    noexcept
#endif
    ;

/* Optional host export for an editor viewport producer. During the active
   editor Present on the window's UI thread, publish a windowless DXGI swap
   chain and the matching destination rectangle in client pixels. Before
   retiring the chain, call again on that thread with the same owner and NULL
   content. An unsupported publication can use the regular Present path. */
typedef HRESULT (__cdecl *MmsLegacyViewportCompositionFnV1)(
    const void* owner, HWND window, const RECT* destination, IUnknown* content)
#ifdef __cplusplus
    noexcept
#endif
    ;

#endif
