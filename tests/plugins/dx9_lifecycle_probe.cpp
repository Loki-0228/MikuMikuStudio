#include <mms/dx9_material.h>
#include <array>
#include <cstring>
#include <cwchar>
#include <new>

namespace {
struct Probe {
    const MmsHostV1& host;
    std::array<unsigned, 3> materialCalls{};
    std::array<unsigned, 3> backgroundCalls{};
    uint64_t frame = 0;
    unsigned traversals = 0;
    bool declined = false;
    bool active = false;
    bool failed = false;
    bool effectInputs = false;
    bool materialNames = false;
    bool background = false;
    bool clear = false;
    unsigned primaryClears = 0;

    void Log(uint32_t level, const char* message) const {
        host.log(host.context, level, {message, std::strlen(message)});
    }

    MmsResult Fail(const char* message) {
        failed = true;
        Log(3, message);
        return MMS_E_FAILED;
    }
};

MmsResult MMS_CALL Material(void* opaque, const MmsDx9MaterialDrawV1* draw)
{
    auto& probe = *static_cast<Probe*>(opaque);
    if (!probe.active || draw->frameSerial != probe.frame)
        return probe.Fail("DX9 lifecycle invalid material callback");
    if (probe.background) {
        if (draw->h.major != 1 || draw->h.minor != MMS_DX9_MATERIAL_MME_COUNTS_MINOR ||
            draw->h.size != sizeof(MmsDx9MaterialDrawV1_9) || !draw->geometry ||
            !draw->objects || draw->objectIndex >= draw->objectCount)
            return probe.Fail("DX9 material 1.5 payload mismatch");
        const auto& counts = reinterpret_cast<const MmsDx9MaterialDrawV1_9&>(*draw).counts;
        const auto kind = draw->objects[draw->objectIndex].kind;
        if (kind == MMS_OBJECT_MODEL ? counts.vertexCount != 8 || counts.subsetCount != 2 :
            kind != MMS_OBJECT_ACCESSORY || counts.vertexCount != 4 || counts.subsetCount != 1)
            return probe.Fail("DX9 material 1.5 object counts mismatch");
        if (probe.traversals && draw->mode <= MMS_DX9_DRAW_OBJECT_SS &&
            probe.backgroundCalls[probe.traversals - 1] != 2)
            return probe.Fail("DX9 material started before its background");
    }
    if (probe.traversals && probe.traversals <= probe.materialCalls.size() &&
        draw->mode <= MMS_DX9_DRAW_OBJECT_SS)
        ++probe.materialCalls[probe.traversals - 1];
    return MMS_E_NOT_FOUND;
}

MmsResult MMS_CALL Background(void* opaque, const MmsDx9BackgroundDrawV1* draw)
{
    auto& probe = *static_cast<Probe*>(opaque);
    if (!probe.active || !probe.traversals || probe.traversals > probe.backgroundCalls.size() ||
        !draw || draw->h.major != 1 || draw->h.minor || draw->h.size != sizeof(*draw) ||
        !draw->device || draw->geometry.mesh)
        return probe.Fail("DX9 background callback outside a geometry traversal");
    const auto& geometry = draw->geometry;
    auto& count = probe.backgroundCalls[probe.traversals - 1];
    const bool expected = count == 0 ?
        draw->indexed == 1 && geometry.primitiveType == D3DPT_LINELIST &&
            geometry.baseVertexIndex == 0 && geometry.minimumVertex == 0 &&
            geometry.vertexCount == 90 && geometry.startIndex == 0 && geometry.primitiveCount == 45 :
        count == 1 && draw->indexed == 0 && geometry.primitiveType == D3DPT_TRIANGLELIST &&
            geometry.startIndex == 0 && geometry.primitiveCount == 2;
    if (!expected) return probe.Fail("DX9 background primitive or order mismatch");
    ++count;
    return MMS_E_NOT_FOUND;
}

MmsResult MMS_CALL Clear(void* opaque, const MmsDx9ClearV1* clear)
{
    auto& probe = *static_cast<Probe*>(opaque);
    if (!clear || clear->h.major != 1 || clear->h.minor != 0 || clear->h.size != sizeof(*clear) || !clear->device)
        return probe.Fail("DX9 clear payload layout mismatch");
    if (clear->mainTarget) {
        if (probe.active || clear->rectCount || clear->rectangles ||
            (clear->flags & (D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER)) != (D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER) ||
            clear->color != D3DCOLOR_XRGB(255,255,255) || clear->depth != 1.f || clear->stencil != 0)
            return probe.Fail("DX9 primary clear arguments or order mismatch");
        ++probe.primaryClears;
        // A declined first frame must still run its stock clear.
        if (!probe.declined && FAILED(clear->device->Clear(0, nullptr, D3DCLEAR_TARGET,
            D3DCOLOR_XRGB(192,32,224), 1.f, 0))) return probe.Fail("DX9 clear marker failed");
        return MMS_OK;
    }
    if (probe.active || clear->rectCount != 1 || !clear->rectangles ||
        clear->flags != (D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL) ||
        clear->color != D3DCOLOR_XRGB(32,64,224) || clear->depth != .75f || clear->stencil != 33)
        return probe.Fail("DX9 offscreen clear arguments mismatch");
    const auto& rect = clear->rectangles[0];
    if (rect.x1 != 8 || rect.y1 != 8 || rect.x2 != 48 || rect.y2 != 40)
        return probe.Fail("DX9 offscreen clear rectangle mismatch");
    probe.Log(1, "DX9 clear callback declined offscreen color, depth and stencil");
    return MMS_E_NOT_FOUND;
}

MmsResult MMS_CALL Scene(void* opaque, const MmsDx9SceneFrameV1* frame, uint32_t phase)
{
    auto& probe = *static_cast<Probe*>(opaque);
    const auto minor = probe.materialNames ? MMS_DX9_SCENE_MATERIAL_NAMES_MINOR :
        probe.effectInputs ? MMS_DX9_SCENE_EFFECT_INPUTS_MINOR : MMS_DX9_SCENE_FRAME_LIFECYCLE_MINOR;
    const auto size = probe.materialNames ? sizeof(MmsDx9SceneFrameV1_6) :
        probe.effectInputs ? sizeof(MmsDx9SceneFrameV1_5) : sizeof(MmsDx9SceneFrameV1_4);
    if (frame->h.minor != minor || frame->h.size != size)
        return probe.Fail("DX9 lifecycle missing frame payload");
    const auto& state = reinterpret_cast<const MmsDx9SceneFrameV1_4&>(*frame);
    if (phase == MMS_DX9_SCENE_CAPTURE_FRAME) {
        if (probe.clear) {
            if (!probe.primaryClears) return probe.Fail("DX9 primary clear was not sent before frame capture");
            --probe.primaryClears;
            probe.Log(1, "DX9 clear callback consumed primary clear before frame capture");
        }
        if (probe.materialNames && !probe.declined) {
            const auto& names = reinterpret_cast<const MmsDx9SceneFrameV1_6&>(*frame);
            if (!names.readMaterialName) return probe.Fail("DX9 material name reader missing");
            bool found = false;
            for (uint32_t i = 0; i < frame->objectCount; ++i) {
                if (frame->objects[i].kind != MMS_OBJECT_MODEL) continue;
                const auto context = names.effect.inputs.context;
                const wchar_t* name = nullptr;
                if (names.readMaterialName(context, i, 0, 0, &name) != MMS_OK || !name ||
                    std::wcscmp(name, L"material0") ||
                    names.readMaterialName(context, i, 0, 1, &name) != MMS_OK || !name ||
                    std::wcscmp(name, L"Material0") ||
                    names.readMaterialName(context, i, UINT32_MAX, 0, &name) != MMS_E_NOT_FOUND || name)
                    return probe.Fail("DX9 material name read failed");
                found = true;
            }
            if (!found) return probe.Fail("DX9 material name fixture did not load a model");
            probe.Log(1, "DX9 name payload matched both model languages");
        }
        if (probe.active || !state.setGeometryReplays || state.remainingGeometryReplays != 1 ||
            state.setGeometryReplays(state.replayContext, 3) != MMS_OK)
            return probe.Fail("DX9 lifecycle invalid frame entry");
        if (!probe.declined) {
            probe.declined = true;
            probe.Log(1, "DX9 lifecycle declined first frame");
            return MMS_E_NOT_FOUND;
        }
        probe.active = true;
        probe.frame = frame->frameSerial;
        probe.traversals = 0;
        probe.materialCalls = {};
        probe.backgroundCalls = {};
        return MMS_OK;
    }
    if (!probe.active || probe.frame != frame->frameSerial || state.setGeometryReplays)
        return probe.Fail("DX9 lifecycle unpaired frame callback");
    if (phase == MMS_DX9_SCENE_GEOMETRY_BEGIN) {
        if (probe.traversals >= probe.materialCalls.size() || state.remainingGeometryReplays != 2 - probe.traversals)
            return probe.Fail("DX9 lifecycle wrong replay countdown");
        ++probe.traversals;
        return MMS_OK;
    }
    if (phase != MMS_DX9_SCENE_FRAME_FINISH)
        return probe.Fail("DX9 lifecycle received ordinary scene phases");
    probe.active = false;
    if (probe.traversals != 3 || state.remainingGeometryReplays != 0 ||
        !probe.materialCalls[0] || probe.materialCalls[0] != probe.materialCalls[1] ||
        probe.materialCalls[1] != probe.materialCalls[2])
        return probe.Fail("DX9 lifecycle did not replay the same materials");
    if (probe.background) {
        if (probe.backgroundCalls != std::array<unsigned, 3>{2, 2, 2})
            return probe.Fail("DX9 lifecycle missing grid or ground draw");
        probe.Log(1, "DX9 material 1.5 received grid and ground before materials on all three traversals");
    }
    if (FAILED(frame->device->Clear(0, nullptr, D3DCLEAR_TARGET, D3DCOLOR_XRGB(15, 80, 200), 0, 0)))
        return probe.Fail("DX9 lifecycle frame finish was outside the scene");
    probe.Log(1, "DX9 lifecycle three traversals and pre-capture finish passed");
    return MMS_OK;
}

MmsResult MMS_CALL Create(const MmsHostV1* host, const MmsCreateInfoV1*, void** out)
{
    *out = new (std::nothrow) Probe{*host};
    return *out ? MMS_OK : MMS_E_MEMORY;
}

MmsResult MMS_CALL Start(void* opaque)
{
    auto& probe = *static_cast<Probe*>(opaque);
    const auto& host = probe.host;
    MmsDx9SceneApiV1_5 extended{};
    auto& scene = extended.effect.lifecycle;
    MmsDx9MaterialApiV1_6 clearApi{};
    auto& material = clearApi.background;
    probe.materialNames = GetEnvironmentVariableW(L"MMS_TEST_DX9_NAMES", nullptr, 0) != 0;
    probe.effectInputs = probe.materialNames || GetEnvironmentVariableW(L"MMS_TEST_DX9_EFFECT_INPUTS", nullptr, 0) != 0;
    probe.background = GetEnvironmentVariableW(L"MMS_TEST_DX9_BACKGROUND", nullptr, 0) != 0;
    probe.clear = GetEnvironmentVariableW(L"MMS_TEST_DX9_CLEAR", nullptr, 0) != 0;
    const auto minor = probe.materialNames ? MMS_DX9_SCENE_MATERIAL_NAMES_SERVICE_MINOR :
        probe.effectInputs ? MMS_DX9_SCENE_EFFECT_INPUTS_SERVICE_MINOR : MMS_DX9_SCENE_FRAME_LIFECYCLE_SERVICE_MINOR;
    const auto size = probe.materialNames ? sizeof(extended) : probe.effectInputs ? sizeof(extended.effect) : sizeof(scene);
    constexpr char sceneService[] = MMS_DX9_SCENE_SERVICE, materialService[] = MMS_DX9_MATERIAL_SERVICE;
    const auto materialMinor = probe.clear ? MMS_DX9_MATERIAL_CLEAR_SERVICE_MINOR :
        probe.background ? MMS_DX9_MATERIAL_BACKGROUND_SERVICE_MINOR :
        MMS_DX9_MATERIAL_ZPLOT_SERVICE_MINOR;
    const auto materialSize = probe.clear ? sizeof(clearApi) : probe.background ? sizeof(material) : sizeof(material.base);
    if (host.queryService(host.context, {sceneService, sizeof(sceneService) - 1}, 1,
            minor, static_cast<uint32_t>(size), &extended) != MMS_OK ||
        host.queryService(host.context, {materialService, sizeof(materialService) - 1}, 1,
            materialMinor, static_cast<uint32_t>(materialSize), &clearApi) != MMS_OK)
        return MMS_E_UNSUPPORTED;
    const auto& base = scene.carriers.frame.base;
    if (base.setRecorder(base.context, Scene, &probe) != MMS_OK ||
        material.base.setRecorder(material.base.context, Material, &probe) != MMS_OK)
        return MMS_E_FAILED;
    if (probe.background) {
        if (material.base.h.major != 1 || material.base.h.minor != materialMinor ||
            material.base.h.size != materialSize || !material.setBackgroundRecorder ||
            host.queryService(host.context, {materialService, sizeof(materialService) - 1}, 1,
                materialMinor, sizeof(material.base), &material.base) != MMS_E_ARGUMENT ||
            material.setBackgroundRecorder(material.base.context, Background, &probe) != MMS_OK)
            return probe.Fail("DX9 background service layout mismatch");
    }
    if (probe.clear && (material.base.h.minor != materialMinor || material.base.h.size != sizeof(clearApi) ||
        !clearApi.setClearRecorder || clearApi.setClearRecorder(material.base.context, Clear, &probe) != MMS_OK))
        return probe.Fail("DX9 clear service layout mismatch");
    if (const auto result = scene.setFrameLifecycle(base.context, 1); result != MMS_OK) return result;
    if (!probe.effectInputs) return MMS_OK;
    if (const auto result = extended.effect.setEffectInputs(base.context, 1); result != MMS_OK) return result;
    return probe.materialNames ? extended.setMaterialNames(base.context, 1) : MMS_OK;
}

void MMS_CALL Event(void*, const MmsEventV1*) {}
MmsResult MMS_CALL Stop(void* opaque) { return static_cast<Probe*>(opaque)->failed ? MMS_E_FAILED : MMS_OK; }
void MMS_CALL Destroy(void* opaque) { delete static_cast<Probe*>(opaque); }
}

extern "C" MmsResult MMS_CALL MMSPluginGetApi(uint32_t major, uint32_t minor,
    uint32_t bytes, MmsPluginApiV1* out)
{
    if (major != 1 || minor) return MMS_E_VERSION;
    if (!out || bytes < sizeof(*out)) return MMS_E_ARGUMENT;
    *out = {{sizeof(*out), 1, 0}, Create, Start, Event, Stop, Destroy};
    return MMS_OK;
}
