#include <windows.h>
#include <mms/cpp/ui.hpp>
#include <string>

using mms::sdk::Header;
using mms::sdk::Text;
extern "C" __declspec(dllimport) int MMSNativeAutoDependency();
namespace {
struct Plugin { MmsUiApiV1 ui{}; std::string id, command; MmsHandle handle = 0; };
MmsResult MMS_CALL State(void*, MmsObjectRef, MmsCommandStateV1* out) {
    *out = {}; out->h = Header<MmsCommandStateV1>(); out->enabled = out->visible = 1; return MMS_OK;
}
MmsResult MMS_CALL Invoke(void*, MmsObjectRef, MmsSpan, MmsHandle) {
    SetEnvironmentVariableW(L"MMS_NATIVE_AUTO_INVOKED", L"1"); return MMS_OK;
}
MmsResult MMS_CALL Create(const MmsHostV1* host, const MmsCreateInfoV1* info, void** out) {
    *out = nullptr;
    if (MMSNativeAutoDependency() != 42) return MMS_E_FAILED;
    auto p = std::make_unique<Plugin>();
    p->id.assign(info->pluginId.data, size_t(info->pluginId.bytes)); p->command = p->id + ".ping";
    const auto result = host->queryService(host->context, Text("mms.ui"), 1, 0, sizeof(p->ui), &p->ui);
    if (result) return result;
    *out = p.release(); return MMS_OK;
}
MmsResult MMS_CALL Start(void* value) {
    auto& p = *static_cast<Plugin*>(value);
    MmsCommandDescV1 command{}; command.info.h = Header<MmsCommandDescV1>();
    command.info.id = {p.command.data(), p.command.size()}; command.info.ownerPlugin = {p.id.data(), p.id.size()};
    command.info.label = Text("Automatic discovery fixture"); command.getState = State; command.invoke = Invoke;
    return p.ui.registerCommand(p.ui.context, &command, &p.handle);
}
void MMS_CALL Event(void*, const MmsEventV1*) {}
MmsResult MMS_CALL Stop(void* value) {
    auto& p = *static_cast<Plugin*>(value);
    return p.handle ? p.ui.unregisterItem(p.ui.context, p.handle) : MMS_OK;
}
void MMS_CALL Destroy(void* value) { delete static_cast<Plugin*>(value); }
}
extern "C" MmsResult MMS_CALL MMSPluginGetApi(uint32_t major, uint32_t minor, uint32_t bytes, MmsPluginApiV1* out) {
    if (major != 1 || minor || bytes < sizeof(*out) || !out) return MMS_E_VERSION;
    *out = {Header<MmsPluginApiV1>(), Create, Start, Event, Stop, Destroy}; return MMS_OK;
}
BOOL WINAPI DllMain(HINSTANCE, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) SetEnvironmentVariableW(L"MMS_NATIVE_AUTO_ATTACHED", L"1");
    return TRUE;
}
