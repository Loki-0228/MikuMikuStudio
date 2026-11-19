#ifndef MMS_LEGACY_VIEWPORT_H
#define MMS_LEGACY_VIEWPORT_H

#include <d3d9.h>

#define MMS_LEGACY_EDITOR_VIEWPORT_PRESENT_V1_EXPORT "MMSLegacyEditorViewportPresentV1"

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

#endif
