#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <mms/dx9_export_context.h>
#include <mms/dx9_material.h>
#include <d3d9on12.h>
#include <wrl/client.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <new>

namespace {
using Microsoft::WRL::ComPtr;
template<class T> constexpr MmsHeader Header() { return {sizeof(T), 1, 0}; }
MmsString Text(const char* text) { return {text, std::strlen(text)}; }

struct Probe {
    MmsHostV1 host;
    MmsDx9ExportContextApiV1 api{};
    MmsDx9ExportContextV1 captured{};
    uint64_t previousSession = UINT64_MAX;
    bool active{}, geometry{}, failed{}, adapterChecked{};

    void Log(const char* message) const { host.log(host.context, 1, Text(message)); }
    MmsResult Fail(const char* message) {
        if (!failed) {
            char line[256];
            std::snprintf(line, sizeof(line), "export-context FAIL %s", message);
            Log(line);
        }
        failed = true;
        return MMS_E_FAILED;
    }
    bool Outside(uint64_t serial) {
        MmsDx9ExportContextV1 value;
        std::memset(&value, 0xa5, sizeof(value));
        value.h = Header<MmsDx9ExportContextV1>();
        const auto before = value;
        const auto result = api.readCurrent(api.context, &value);
        if (result != MMS_E_NOT_READY || std::memcmp(&value, &before, sizeof(value))) {
            Fail("readCurrent outside recording did not return NOT_READY with untouched output");
            return false;
        }
        char line[128];
        std::snprintf(line, sizeof(line), "export-context outside serial=%llu result=%d", serial, result);
        Log(line);
        return true;
    }
};

bool VerifyDevice(Probe& p, IDirect3DDevice9* device) {
    ComPtr<IDirect3DDevice9On12> translated;
    if (device->QueryInterface(IID_PPV_ARGS(&translated)) != E_NOINTERFACE) return false;
    ComPtr<IDirect3D9> factory;
    D3DDEVICE_CREATION_PARAMETERS creation{};
    D3DADAPTER_IDENTIFIER9 adapter{};
    if (FAILED(device->GetCreationParameters(&creation)) || creation.DeviceType != D3DDEVTYPE_HAL ||
        FAILED(device->GetDirect3D(&factory)) ||
        FAILED(factory->GetAdapterIdentifier(creation.AdapterOrdinal, 0, &adapter)) ||
        !adapter.VendorId || !adapter.DeviceId || adapter.VendorId == 0x1414) return false;
    char line[768];
    std::snprintf(line, sizeof(line), "export-context hardware vendor=%04x device=%04x ordinal=%u driver=%s adapter=%s",
        adapter.VendorId, adapter.DeviceId, creation.AdapterOrdinal, adapter.Driver, adapter.Description);
    p.Log(line);
    return true;
}

struct Pending { Probe& probe; uint64_t serial; };
void MMS_CALL Outside(void* state) {
    auto* task = static_cast<Pending*>(state);
    task->probe.Outside(task->serial);
    delete task;
}
void MMS_CALL Cancel(void* state) { delete static_cast<Pending*>(state); }

MmsResult MMS_CALL Record(void* state, const MmsDx9SceneFrameV1* frame, uint32_t phase) {
    auto& p = *static_cast<Probe*>(state);
    if (p.failed) return MMS_E_FAILED;
    if (!frame || frame->h.size != sizeof(*frame) || frame->h.major != 1 || frame->h.minor ||
        !frame->device || !frame->deviceGeneration || !frame->frameSerial || !std::isfinite(frame->frameSeconds))
        return p.Fail("bad DX9 scene frame");
    MmsDx9ExportContextV1 info{Header<MmsDx9ExportContextV1>()};
    const auto result = p.api.readCurrent(p.api.context, &info);
    if (result != MMS_OK || info.h.size != sizeof(info) || info.h.major != 1 || info.h.minor || info.reserved ||
        info.deviceGeneration != frame->deviceGeneration || info.frameSerial != frame->frameSerial)
        return p.Fail("readCurrent did not agree with the live DX9 frame");
    if (phase == MMS_DX9_SCENE_CAPTURE_FRAME) {
        if (p.active) return p.Fail("overlapping frame capture");
        p.captured = info;
        p.active = true;
        p.geometry = false;
        if (!p.adapterChecked) {
            if (!VerifyDevice(p, frame->device)) return p.Fail("expected a physical native DX9 HAL device");
            p.adapterChecked = true;
        }
        return MMS_OK;
    }
    if (!p.active || std::memcmp(&p.captured, &info, sizeof(info)))
        return p.Fail("recording phases disagree");
    if (phase == MMS_DX9_SCENE_GEOMETRY_BEGIN) {
        p.geometry = true;
        return MMS_OK;
    }
    if (phase != MMS_DX9_SCENE_FRAME_FINISH || !p.geometry) return p.Fail("incomplete recording phases");
    p.active = false;
    D3DVIEWPORT9 vp{};
    if (FAILED(frame->device->GetViewport(&vp)) || vp.Width < 16 || vp.Height < 16)
        return p.Fail("empty viewport");
    // Mark every actual frame independently of its reported purpose. The runner matches the saved BMP to its serial.
    const LONG x = static_cast<LONG>(vp.X + vp.Width / 2), y = static_cast<LONG>(vp.Y + vp.Height / 2);
    const D3DRECT marker{x - 5, y - 5, x + 5, y + 5};
    const D3DCOLOR color = D3DCOLOR_XRGB(0xc7, (frame->frameSerial >> 8) & 255, frame->frameSerial & 255);
    if (FAILED(frame->device->Clear(1, &marker, D3DCLEAR_TARGET, color, 1.f, 0)))
        return p.Fail("failed to draw frame serial on render target");
    char line[384];
    std::snprintf(line, sizeof(line),
        "export-context frame serial=%llu generation=%llu session=%llu output=%llu sample=%u mode=%u isExport=%u "
        "seconds=%.9g viewport=%ux%u device=%p result=%d",
        info.frameSerial, info.deviceGeneration, info.exportSessionId, info.outputFrame, info.sampleIndex,
        info.exportMode, info.isExport, double(frame->frameSeconds), unsigned(vp.Width), unsigned(vp.Height),
        static_cast<void*>(frame->device), result);
    p.Log(line);
    if (p.previousSession != info.exportSessionId) {
        auto* task = new (std::nothrow) Pending{p, frame->frameSerial};
        if (!task) return p.Fail("allocate UI query task");
        MmsHandle handle{};
        if (p.host.enqueueUi(p.host.context, Outside, Cancel, task, &handle) != MMS_OK) {
            delete task;
            return p.Fail("queue query after callback");
        }
        p.previousSession = info.exportSessionId;
    }
    return MMS_OK;
}

MmsResult MMS_CALL Create(const MmsHostV1* host, const MmsCreateInfoV1*, void** out) {
    *out = new (std::nothrow) Probe{*host};
    return *out ? MMS_OK : MMS_E_MEMORY;
}
MmsResult MMS_CALL Material(void*, const MmsDx9MaterialDrawV1*) { return MMS_E_NOT_FOUND; }
MmsResult MMS_CALL Start(void* state) {
    auto& p = *static_cast<Probe*>(state);
    auto query = [&](const char* id, auto& api) {
        return p.host.queryService(p.host.context, Text(id), 1, 0, sizeof(api), &api);
    };
    MmsDx9SceneApiV1 scene{};
    MmsDx9MaterialApiV1 material{};
    if (query(MMS_DX9_EXPORT_CONTEXT_SERVICE, p.api) != MMS_OK || p.api.h.size != sizeof(p.api) ||
        p.api.h.major != 1 || p.api.h.minor || !p.api.readCurrent ||
        query(MMS_DX9_SCENE_SERVICE, scene) != MMS_OK ||
        query(MMS_DX9_MATERIAL_SERVICE, material) != MMS_OK) return p.Fail("query public DX9 services");
    if (!p.Outside(0)) return MMS_E_FAILED;
    if (scene.setRecorder(scene.context, Record, &p) != MMS_OK ||
        material.setRecorder(material.context, Material, &p) != MMS_OK) return p.Fail("register native DX9 owner");
    return scene.setFrameLifecycle(scene.context, 1);
}
void MMS_CALL Event(void*, const MmsEventV1*) {}
MmsResult MMS_CALL Stop(void* state) { return static_cast<Probe*>(state)->failed ? MMS_E_FAILED : MMS_OK; }
void MMS_CALL Destroy(void* state) { delete static_cast<Probe*>(state); }
}
extern "C" MmsResult MMS_CALL MMSPluginGetApi(uint32_t major, uint32_t minor, uint32_t bytes, MmsPluginApiV1* out) {
    if (major != 1 || minor) return MMS_E_VERSION;
    if (!out || bytes < sizeof(*out)) return MMS_E_ARGUMENT;
    *out = {Header<MmsPluginApiV1>(), Create, Start, Event, Stop, Destroy};
    return MMS_OK;
}
