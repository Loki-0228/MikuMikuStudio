#include MMS_MMD_REFERENCE_HEADER
#include <thread>

DWORD WINAPI Replacement() { return 99; }
DWORD Probe(bool invokeOriginal) {
    mmp::WinAPIHooker<decltype(&GetTickCount)> hook;
    hook.hook("kernel32.dll", "GetTickCount", Replacement);
    return invokeOriginal ? hook() : 0;
}
extern "C" __declspec(dllexport) DWORD CallerProbe(bool invokeOriginal, bool worker) {
    if (!worker) return Probe(invokeOriginal);
    DWORD result = 0;
    std::thread thread([&] { result = Probe(invokeOriginal); });
    thread.join();
    return result;
}
extern "C" __declspec(dllexport) DWORD WINAPI CallerExecute(DWORD value, HANDLE entered, HANDLE released, BOOL fail) noexcept(false) {
    if (entered) SetEvent(entered);
    if (released && WaitForSingleObject(released, 5000) != WAIT_OBJECT_0) return 0;
    if (fail) throw 77;
    return value + 100;
}
extern "C" __declspec(dllexport) DWORD WINAPI CallerReenter(void(__cdecl* callback)(void*), void* context) {
    callback(context);
    return 123;
}
extern "C" __declspec(dllexport) DWORD WINAPI CallerSetError(DWORD error) {
    SetLastError(error);
    return 0;
}
