#include "../../src/plugins/manager.hpp"
#include <mms/animation_layers.h>
#include <mms/parameter_tracks.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>

#pragma comment(linker, "/EXPORT:MMSPluginGetApi")

namespace mikumikustudio {
bool D3D12NativeAvailable() { return false; }
}

namespace plugins = mikumikustudio::plugins;
namespace fs = std::filesystem;

namespace {
unsigned checks = 0;
#define CHECK(value) do { ++checks; if (!(value)) throw std::runtime_error( \
    std::string(__FILE__) + ":" + std::to_string(__LINE__) + " " #value); } while (false)

MmsString S(const char* text) { return {text, std::strlen(text)}; }
bool Near(double a, double b, double eps = 1e-6) { return std::fabs(a - b) <= eps; }

struct ProbePlugin {
    MmsHostV1 host{};
    MmsAnimationLayerApiV1 layers{};
    MmsParameterTrackApiV1 params{};
};

ProbePlugin* activeProbe = nullptr;

MmsResult MMS_CALL ProbeCreate(const MmsHostV1* host, const MmsCreateInfoV1*, void** out) {
    auto* p = new ProbePlugin();
    p->host = *host;
    activeProbe = p;
    *out = p;
    return MMS_OK;
}
MmsResult MMS_CALL ProbeStart(void* instance) {
    auto* p = static_cast<ProbePlugin*>(instance);
    if (p->host.queryService(p->host.context, S("mms.animation.layers"), 1, 0, sizeof(p->layers), &p->layers) != MMS_OK) return MMS_E_FAILED;
    if (p->host.queryService(p->host.context, S("mms.compute.parameters"), 1, 0, sizeof(p->params), &p->params) != MMS_OK) return MMS_E_FAILED;
    return MMS_OK;
}
void MMS_CALL ProbeOnEvent(void*, const MmsEventV1*) {}
MmsResult MMS_CALL ProbeStop(void*) { return MMS_OK; }
void MMS_CALL ProbeDestroy(void* instance) {
    auto* p = static_cast<ProbePlugin*>(instance);
    if (activeProbe == p) activeProbe = nullptr;
    delete p;
}
}  // namespace

extern "C" MmsResult MMS_CALL MMSPluginGetApi(
    uint32_t major, uint32_t minor, uint32_t bytes, MmsPluginApiV1* out) {
    if (major != 1 || minor != 0) return MMS_E_VERSION;
    if (!out || bytes < sizeof(MmsPluginApiV1)) return MMS_E_ARGUMENT;
    *out = {plugins::Header<MmsPluginApiV1>(), &ProbeCreate, &ProbeStart, &ProbeOnEvent, &ProbeStop, &ProbeDestroy};
    return MMS_OK;
}

int main() {
    try {
        const auto exe = GetModuleHandleW(nullptr);
        CHECK(exe != nullptr);
        wchar_t buf[32768]{};
        const auto len = GetModuleFileNameW(exe, buf, 32768);
        CHECK(len > 0 && len < 32768);
        const auto scratch = fs::path(buf).parent_path() /
            (L"layers-params-test-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
        fs::create_directories(scratch);

        plugins::Manager manager(scratch, [](const std::string&) {});
        CHECK(manager.AttachInternalPlugin(exe, "org.example.layers-params") == MMS_OK);
        CHECK(activeProbe != nullptr);
        auto& p = *activeProbe;

        // 1. mms.animation.layers 1.0
        const MmsObjectRef targetA{{100u, 1u}, 2u};
        const MmsObjectRef targetB{{200u, 2u}, 3u};

        MmsAnimationLayerDescV1 ldesc1{};
        ldesc1.h = plugins::Header<MmsAnimationLayerDescV1>();
        ldesc1.layerId = S("org.example.layer.additive");
        ldesc1.target = targetA;
        ldesc1.blendMode = MMS_LAYER_BLEND_ADDITIVE;
        ldesc1.order = 20;
        ldesc1.weight = 0.8f;
        ldesc1.muted = 0u;

        MmsHandle layer1 = 0;
        CHECK(p.layers.createLayer(p.layers.context, &ldesc1, &layer1) == MMS_OK);
        CHECK(layer1 != 0);
        // Duplicate layerId rejected
        MmsHandle dupLayer = 0;
        CHECK(p.layers.createLayer(p.layers.context, &ldesc1, &dupLayer) == MMS_E_CONFLICT);
        // Invalid weight rejected
        MmsAnimationLayerDescV1 badDesc = ldesc1;
        badDesc.layerId = S("org.example.layer.bad");
        badDesc.weight = 1.5f;
        CHECK(p.layers.createLayer(p.layers.context, &badDesc, &dupLayer) == MMS_E_ARGUMENT);
        badDesc.weight = 0.5f;
        badDesc.blendMode = 99u;
        CHECK(p.layers.createLayer(p.layers.context, &badDesc, &dupLayer) == MMS_E_ARGUMENT);

        MmsAnimationLayerDescV1 ldesc2 = ldesc1;
        ldesc2.layerId = S("org.example.layer.base");
        ldesc2.blendMode = MMS_LAYER_BLEND_OVERRIDE;
        ldesc2.order = 5;
        ldesc2.weight = 1.0f;
        MmsHandle layer2 = 0;
        CHECK(p.layers.createLayer(p.layers.context, &ldesc2, &layer2) == MMS_OK);

        MmsAnimationLayerDescV1 ldesc3 = ldesc1;
        ldesc3.layerId = S("org.example.layer.other");
        ldesc3.target = targetB;
        ldesc3.order = 1;
        MmsHandle layer3 = 0;
        CHECK(p.layers.createLayer(p.layers.context, &ldesc3, &layer3) == MMS_OK);

        // Enumerate filtered by targetA -> sorted by order asc (layer2 order=5, layer1 order=20)
        MmsSpan infos{};
        MmsHandle lease = 0;
        CHECK(p.layers.enumerateLayers(p.layers.context, targetA, &infos, &lease) == MMS_OK);
        CHECK(infos.count == 2u && infos.stride == sizeof(MmsAnimationLayerInfoV1) && infos.recordVersion == 1u);
        const auto* arr = static_cast<const MmsAnimationLayerInfoV1*>(infos.data);
        CHECK(arr[0].layerHandle == layer2 && arr[0].order == 5);
        CHECK(arr[1].layerHandle == layer1 && arr[1].order == 20 && arr[1].revision == 1u);
        CHECK(p.layers.releaseLease(p.layers.context, lease) == MMS_OK);
        CHECK(p.layers.releaseLease(p.layers.context, lease) == MMS_E_NOT_FOUND);

        // Enumerate all with zero target -> 3 layers
        MmsObjectRef allTargets{};
        CHECK(p.layers.enumerateLayers(p.layers.context, allTargets, &infos, &lease) == MMS_OK);
        CHECK(infos.count == 3u);
        CHECK(p.layers.releaseLease(p.layers.context, lease) == MMS_OK);

        // Evaluate weight without clips -> layer weight
        float w = -1.0f;
        CHECK(p.layers.evaluateLayerWeight(p.layers.context, layer1, -5.0, &w) == MMS_OK);
        CHECK(Near(w, 0.8f));

        // Add clips including signed negative frames
        MmsAnimationClipDescV1 clip1{};
        clip1.h = plugins::Header<MmsAnimationClipDescV1>();
        clip1.clipId = S("org.example.clip.intro");
        clip1.layerHandle = layer1;
        clip1.startFrame = -20;
        clip1.endFrame = 10;
        clip1.sourceStartFrame = -20;
        clip1.speed = 1.0f;
        clip1.weight = 0.5f;
        MmsHandle ch1 = 0;
        CHECK(p.layers.addClip(p.layers.context, &clip1, &ch1) == MMS_OK);
        CHECK(ch1 != 0);
        // Duplicate clipId rejected
        MmsHandle dupClip = 0;
        CHECK(p.layers.addClip(p.layers.context, &clip1, &dupClip) == MMS_E_CONFLICT);
        // Invalid range & speed rejected
        MmsAnimationClipDescV1 badClip = clip1;
        badClip.clipId = S("org.example.clip.bad");
        badClip.startFrame = 15;
        badClip.endFrame = 5;
        CHECK(p.layers.addClip(p.layers.context, &badClip, &dupClip) == MMS_E_ARGUMENT);
        badClip.startFrame = 5;
        badClip.endFrame = 15;
        badClip.speed = 0.0f;
        CHECK(p.layers.addClip(p.layers.context, &badClip, &dupClip) == MMS_E_ARGUMENT);

        // Evaluate weight inside and outside signed clip range
        CHECK(p.layers.evaluateLayerWeight(p.layers.context, layer1, -10.5, &w) == MMS_OK);
        CHECK(Near(w, 0.4f));  // 0.8 * 0.5
        CHECK(p.layers.evaluateLayerWeight(p.layers.context, layer1, 25.0, &w) == MMS_OK);
        CHECK(Near(w, 0.0f));
        CHECK(p.layers.evaluateLayerWeight(p.layers.context, layer1, std::numeric_limits<double>::quiet_NaN(), &w) == MMS_E_ARGUMENT);

        // Mute via updateLayer -> evaluates to 0.0
        ldesc1.muted = 1u;
        CHECK(p.layers.updateLayer(p.layers.context, layer1, &ldesc1) == MMS_OK);
        CHECK(p.layers.evaluateLayerWeight(p.layers.context, layer1, 0.0, &w) == MMS_OK);
        CHECK(Near(w, 0.0f));
        ldesc1.muted = 0u;
        CHECK(p.layers.updateLayer(p.layers.context, layer1, &ldesc1) == MMS_OK);

        // Remove clip -> falls back to layer weight
        CHECK(p.layers.removeClip(p.layers.context, ch1) == MMS_OK);
        CHECK(p.layers.removeClip(p.layers.context, ch1) == MMS_E_NOT_FOUND);
        CHECK(p.layers.evaluateLayerWeight(p.layers.context, layer1, 25.0, &w) == MMS_OK);
        CHECK(Near(w, 0.8f));

        // 2. mms.compute.parameters 1.0
        MmsParamTrackDescV1 tdesc{};
        tdesc.h = plugins::Header<MmsParamTrackDescV1>();
        tdesc.trackId = S("org.example.param.twist");
        tdesc.target = targetA;
        tdesc.layerHandle = layer1;
        tdesc.components = 2u;
        tdesc.defaultValues[0] = 0.25;
        tdesc.defaultValues[1] = -0.5;

        MmsHandle track = 0;
        CHECK(p.params.createTrack(p.params.context, &tdesc, &track) == MMS_OK);
        CHECK(track != 0);
        // Duplicate trackId rejected
        MmsHandle dupTrack = 0;
        CHECK(p.params.createTrack(p.params.context, &tdesc, &dupTrack) == MMS_E_CONFLICT);
        // Nonexistent layerHandle rejected
        MmsParamTrackDescV1 badTrack = tdesc;
        badTrack.trackId = S("org.example.param.badlayer");
        badTrack.layerHandle = 999999u;
        CHECK(p.params.createTrack(p.params.context, &badTrack, &dupTrack) == MMS_E_NOT_FOUND);
        // Invalid component count rejected
        badTrack.layerHandle = 0u;
        badTrack.components = 5u;
        CHECK(p.params.createTrack(p.params.context, &badTrack, &dupTrack) == MMS_E_ARGUMENT);

        // Empty track samples defaultValues and zeroes unused components
        double sampled[4] = {9.0, 9.0, 9.0, 9.0};
        CHECK(p.params.sample(p.params.context, track, 0.0, sampled) == MMS_OK);
        CHECK(Near(sampled[0], 0.25) && Near(sampled[1], -0.5) && Near(sampled[2], 0.0) && Near(sampled[3], 0.0));

        uint64_t rev = 0;
        CHECK(p.params.queryRevision(p.params.context, track, &rev) == MMS_OK);
        CHECK(rev == 1u);

        // Set keys with signed negative frames, step and linear interpolation
        MmsParamKeyV1 keys[3]{};
        keys[0] = {plugins::Header<MmsParamKeyV1>(), -10, MMS_PARAM_INTERP_STEP, 2u, 0u, {1.0, 2.0, 0.0, 0.0}};
        keys[1] = {plugins::Header<MmsParamKeyV1>(), 0, MMS_PARAM_INTERP_LINEAR, 2u, 0u, {3.0, 6.0, 0.0, 0.0}};
        keys[2] = {plugins::Header<MmsParamKeyV1>(), 20, MMS_PARAM_INTERP_LINEAR, 2u, 0u, {13.0, -4.0, 0.0, 0.0}};
        MmsSpan keySpan{keys, 3u, sizeof(MmsParamKeyV1), 1u};
        CHECK(p.params.setKeys(p.params.context, track, keySpan) == MMS_OK);
        CHECK(p.params.queryRevision(p.params.context, track, &rev) == MMS_OK);
        CHECK(rev == 2u);

        // Reject unsorted keys atomically (existing keys remain)
        MmsParamKeyV1 badKeys[2] = {keys[1], keys[0]};
        CHECK(p.params.setKeys(p.params.context, track, {badKeys, 2u, sizeof(MmsParamKeyV1), 1u}) == MMS_E_ARGUMENT);
        // Reject NaN key value atomically
        MmsParamKeyV1 nanKeys[1] = {keys[0]};
        nanKeys[0].values[1] = std::numeric_limits<double>::quiet_NaN();
        CHECK(p.params.setKeys(p.params.context, track, {nanKeys, 1u, sizeof(MmsParamKeyV1), 1u}) == MMS_E_ARGUMENT);

        // Verify sampling: clamp left, step segment, linear segment, clamp right
        CHECK(p.params.sample(p.params.context, track, -50.0, sampled) == MMS_OK);
        CHECK(Near(sampled[0], 1.0) && Near(sampled[1], 2.0));
        CHECK(p.params.sample(p.params.context, track, -3.5, sampled) == MMS_OK);
        CHECK(Near(sampled[0], 1.0) && Near(sampled[1], 2.0));  // step holds key[-10]
        CHECK(p.params.sample(p.params.context, track, 10.0, sampled) == MMS_OK);
        CHECK(Near(sampled[0], 8.0) && Near(sampled[1], 1.0));  // linear midpoint between (3,6) and (13,-4)
        CHECK(p.params.sample(p.params.context, track, 100.0, sampled) == MMS_OK);
        CHECK(Near(sampled[0], 13.0) && Near(sampled[1], -4.0));

        // writeLayerResult inserts new key at signed frame 5 and updates existing key at 0
        const double wbInsert[4] = {20.0, -10.0, 0.0, 0.0};
        CHECK(p.params.writeLayerResult(p.params.context, track, 5, wbInsert) == MMS_OK);
        CHECK(p.params.queryRevision(p.params.context, track, &rev) == MMS_OK);
        CHECK(rev == 3u);
        CHECK(p.params.sample(p.params.context, track, 5.0, sampled) == MMS_OK);
        CHECK(Near(sampled[0], 20.0) && Near(sampled[1], -10.0));

        const double wbUpdate[4] = {4.0, 8.0, 0.0, 0.0};
        CHECK(p.params.writeLayerResult(p.params.context, track, 0, wbUpdate) == MMS_OK);
        CHECK(p.params.queryRevision(p.params.context, track, &rev) == MMS_OK);
        CHECK(rev == 4u);
        CHECK(p.params.sample(p.params.context, track, 0.0, sampled) == MMS_OK);
        CHECK(Near(sampled[0], 4.0) && Near(sampled[1], 8.0));

        // Cleanup
        CHECK(p.params.removeTrack(p.params.context, track) == MMS_OK);
        CHECK(p.params.removeTrack(p.params.context, track) == MMS_E_NOT_FOUND);
        CHECK(p.layers.removeLayer(p.layers.context, layer1) == MMS_OK);
        CHECK(p.layers.removeLayer(p.layers.context, layer2) == MMS_OK);
        CHECK(p.layers.removeLayer(p.layers.context, layer3) == MMS_OK);

        CHECK(manager.Stop());
        std::error_code ec;
        fs::remove_all(scratch, ec);
        std::printf("layers_parameters_tests passed (%u checks)\n", checks);
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "layers_parameters_tests FAILED: %s\n", e.what());
        return 1;
    }
}
