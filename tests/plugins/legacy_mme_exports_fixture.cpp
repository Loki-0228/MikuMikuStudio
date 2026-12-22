// PE export fixtures for non-executing discovery only. Deliberately
// independent of the generated callback list used in the product.
#include <windows.h>

extern "C" {
__declspec(dllexport) void Initialize() {}
__declspec(dllexport) void Cleanup() {}
__declspec(dllexport) void OnCreateModel() {}
__declspec(dllexport) void OnDeleteModel() {}
__declspec(dllexport) void OnBeginScene() {}
__declspec(dllexport) void OnEndScene() {}
__declspec(dllexport) void OnClear() {}
__declspec(dllexport) void OnDrawPrimitive() {}
__declspec(dllexport) void OnDrawIndexedPrimitive() {}
__declspec(dllexport) void OnLostDevice() {}
#ifndef MMS_TEST_MME_INCOMPLETE
__declspec(dllexport) void OnResetDevice() {}
#endif
__declspec(dllexport) void ExtraFeature() {}
}

BOOL WINAPI DllMain(HINSTANCE, DWORD reason, LPVOID) {
    return reason != DLL_PROCESS_ATTACH;
}
