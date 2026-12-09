#include "../../src/plugins/manager.hpp"
#include <mms/format_provider.h>
#include <mms/compute_deformer.h>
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

struct ProbePlugin {
    MmsHostV1 host{};
    MmsFormatRegistryApiV1 formats{};
    MmsComputeDeformerApiV1 deformers{};
    bool emitNan = false;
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
    if (p->host.queryService(p->host.context, S("mms.formats"), 1, 0, sizeof(p->formats), &p->formats) != MMS_OK) return MMS_E_FAILED;
    if (p->host.queryService(p->host.context, S("mms.compute.deformer"), 1, 0, sizeof(p->deformers), &p->deformers) != MMS_OK) return MMS_E_FAILED;
    return MMS_OK;
}
void MMS_CALL ProbeOnEvent(void*, const MmsEventV1*) {}
MmsResult MMS_CALL ProbeStop(void*) { return MMS_OK; }
void MMS_CALL ProbeDestroy(void* instance) {
    auto* p = static_cast<ProbePlugin*>(instance);
    if (activeProbe == p) activeProbe = nullptr;
    delete p;
}

MmsResult MMS_CALL TestProbeFormat(void*, MmsString path, MmsFormatProbeResultV1* out) {
    const bool match = path.bytes >= 4 && std::memcmp(path.data + path.bytes - 4, ".vmm", 4) == 0;
    out->supported = match ? 1u : 0u;
    out->confidence = match ? 95u : 0u;
    out->lossFlags = match ? MMS_FORMAT_LOSS_PARTIAL : MMS_FORMAT_LOSS_NONE;
    return MMS_OK;
}

MmsResult MMS_CALL DeformAddX(void*, const MmsDeformerEvalInputV1* in, MmsDeformerEvalOutputV1* out) {
    for (uint32_t i = 0; i < in->vertexCount; ++i) {
        out->outPositions[i * 3 + 0] = in->positions[i * 3 + 0] + 2.0f;
        out->outPositions[i * 3 + 1] = in->positions[i * 3 + 1];
        out->outPositions[i * 3 + 2] = in->positions[i * 3 + 2];
    }
    out->changedCount = in->vertexCount;
    return MMS_OK;
}

MmsResult MMS_CALL DeformScaleX(void* ctx, const MmsDeformerEvalInputV1* in, MmsDeformerEvalOutputV1* out) {
    auto* p = static_cast<ProbePlugin*>(ctx);
    for (uint32_t i = 0; i < in->vertexCount; ++i) {
        out->outPositions[i * 3 + 0] = p->emitNan ? std::numeric_limits<float>::quiet_NaN() : in->positions[i * 3 + 0] * 3.0f;
        out->outPositions[i * 3 + 1] = in->positions[i * 3 + 1];
        out->outPositions[i * 3 + 2] = in->positions[i * 3 + 2];
    }
    out->changedCount = in->vertexCount;
    return MMS_OK;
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
            (L"format-compute-test-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
        fs::create_directories(scratch);

        plugins::Manager manager(scratch, [](const std::string&) {});
        CHECK(manager.AttachInternalPlugin(exe, "org.example.format-compute") == MMS_OK);
        CHECK(activeProbe != nullptr);
        auto& p = *activeProbe;

        // 1. mms.formats 1.0
        MmsFormatProviderDescV1 fdesc{};
        fdesc.h = plugins::Header<MmsFormatProviderDescV1>();
        fdesc.formatId = S("org.example.vmm");
        fdesc.displayName = S("VMM Legacy Config");
        fdesc.extensions = S(".vmm;.vem");
        fdesc.capabilities = MMS_FORMAT_CAP_READ | MMS_FORMAT_CAP_CONVERT;
        fdesc.priority = 10;
        fdesc.context = &p;
        fdesc.probe = &TestProbeFormat;
        MmsHandle fh = 0;
        CHECK(p.formats.registerProvider(p.formats.context, &fdesc, &fh) == MMS_OK && fh != 0);
        CHECK(p.formats.registerProvider(p.formats.context, &fdesc, &fh) == MMS_E_CONFLICT);

        MmsSpan infos{}; MmsHandle enumLease = 0;
        CHECK(p.formats.enumerate(p.formats.context, &infos, &enumLease) == MMS_OK && infos.count == 1u && enumLease != 0);
        const auto& info = static_cast<const MmsFormatInfoV1*>(infos.data)[0];
        CHECK(info.priority == 10 && info.capabilities == (MMS_FORMAT_CAP_READ | MMS_FORMAT_CAP_CONVERT));
        CHECK(p.formats.releaseLease(p.formats.context, enumLease) == MMS_OK);

        MmsFormatProbeResultV1 probeRes{}; probeRes.h = plugins::Header<MmsFormatProbeResultV1>();
        CHECK(p.formats.probePath(p.formats.context, S("org.example.vmm"), S("C:/scene/test.vmm"), &probeRes) == MMS_OK);
        CHECK(probeRes.supported == 1u && probeRes.confidence == 95u && probeRes.lossFlags == MMS_FORMAT_LOSS_PARTIAL);
        CHECK(p.formats.probePath(p.formats.context, S("org.example.vmm"), S("C:/scene/test.txt"), &probeRes) == MMS_OK);
        CHECK(probeRes.supported == 0u && probeRes.confidence == 0u);
        CHECK(p.formats.unregisterProvider(p.formats.context, fh) == MMS_OK);
        CHECK(p.formats.probePath(p.formats.context, S("org.example.vmm"), S("C:/scene/test.vmm"), &probeRes) == MMS_E_NOT_FOUND);

        // 2. mms.compute.deformer 1.0
        MmsComputeCapsV1 caps{}; caps.h = plugins::Header<MmsComputeCapsV1>();
        CHECK(p.deformers.getCapabilities(p.deformers.context, &caps) == MMS_OK);
        CHECK(caps.cpuThreads >= 1u && caps.maxDeformersPerPlugin >= 32u);
        CHECK((caps.flags & MMS_DEFORMER_CAP_GPU_DX12) != 0u);

        MmsDeformerDescV1 d1{plugins::Header<MmsDeformerDescV1>(), S("org.example.addx"), MMS_DEFORMER_STAGE_POST_SKIN, 10, 0u, 0u, &p, &DeformAddX, nullptr};
        MmsDeformerDescV1 d2{plugins::Header<MmsDeformerDescV1>(), S("org.example.scalex"), MMS_DEFORMER_STAGE_POST_SKIN, 20, 0u, 0u, &p, &DeformScaleX, nullptr};
        MmsHandle dh1 = 0, dh2 = 0;
        CHECK(p.deformers.registerDeformer(p.deformers.context, &d2, &dh2) == MMS_OK);
        CHECK(p.deformers.registerDeformer(p.deformers.context, &d1, &dh1) == MMS_OK);

        // GPU DX12 deformer registration (zero-readback path) & argument validation
        struct GpuDeformState { uint32_t calls = 0; uint32_t lastFlags = 0; } gpuState{};
        auto gpuCb = [](void* ctx, const MmsDx12DeformerFrameV1* frame) noexcept -> MmsResult {
            auto& s = *static_cast<GpuDeformState*>(ctx);
            ++s.calls;
            s.lastFlags = frame ? frame->flags : 0u;
            return MMS_OK;
        };
        MmsDeformerDescV1 dGpu{plugins::Header<MmsDeformerDescV1>(), S("org.example.gpu"), MMS_DEFORMER_STAGE_POST_SKIN, 15, MMS_DEFORMER_FLAG_GPU_DX12, 0u, &gpuState, nullptr, gpuCb};
        MmsHandle dhGpu = 0;
        CHECK(p.deformers.registerDeformer(p.deformers.context, &dGpu, &dhGpu) == MMS_OK);
        CHECK(manager.HasGpuDx12Deformers(MMS_DEFORMER_STAGE_POST_SKIN));
        CHECK(!manager.HasGpuDx12Deformers(MMS_DEFORMER_STAGE_PRE_SKIN));
        MmsDx12DeformerFrameV1 badFrame{}; badFrame.h = plugins::Header<MmsDx12DeformerFrameV1>();
        CHECK(p.deformers.evaluateStageGpuDx12(p.deformers.context, MMS_DEFORMER_STAGE_POST_SKIN, &badFrame) == MMS_E_ARGUMENT);
        MmsDx12DeformerFrameV1 fakeFrame{};
        fakeFrame.h = plugins::Header<MmsDx12DeformerFrameV1>();
        fakeFrame.device = reinterpret_cast<ID3D12Device*>(uintptr_t(0x1000));
        fakeFrame.commands = reinterpret_cast<ID3D12GraphicsCommandList*>(uintptr_t(0x2000));
        fakeFrame.vertexBuffer = reinterpret_cast<ID3D12Resource*>(uintptr_t(0x3000));
        fakeFrame.vertexCount = 64u;
        fakeFrame.vertexStride = 48u;
        fakeFrame.flags = MMS_DX12_DEFORMER_DISCONTINUITY;
        CHECK(p.deformers.evaluateStageGpuDx12(p.deformers.context, MMS_DEFORMER_STAGE_POST_SKIN, &fakeFrame) == MMS_OK);
        CHECK(gpuState.calls == 1u && gpuState.lastFlags == MMS_DX12_DEFORMER_DISCONTINUITY);
        CHECK(p.deformers.unregisterDeformer(p.deformers.context, dhGpu) == MMS_OK);
        CHECK(!manager.HasGpuDx12Deformers(MMS_DEFORMER_STAGE_POST_SKIN));

        // Input x = 1.0 -> order 10 adds 2.0 (= 3.0) -> order 20 scales * 3.0 (= 9.0)
        const float inPos[6] = {1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f};
        float outPos[6] = {-1.0f, -1.0f, -1.0f, -1.0f, -1.0f, -1.0f};
        MmsDeformerEvalInputV1 evalIn{plugins::Header<MmsDeformerEvalInputV1>(), {{1ull, 2ull}, 1ull}, {0, 30}, 2u, 0u, inPos, nullptr, nullptr};
        MmsDeformerEvalOutputV1 evalOut{plugins::Header<MmsDeformerEvalOutputV1>(), 2u, 0u, outPos, nullptr};
        CHECK(p.deformers.evaluateStage(p.deformers.context, MMS_DEFORMER_STAGE_POST_SKIN, &evalIn, &evalOut) == MMS_OK);
        CHECK(evalOut.changedCount == 2u && std::fabs(outPos[0] - 9.0f) < 1e-5f && std::fabs(outPos[3] - 18.0f) < 1e-5f);

        // NaN output rejected atomically without corrupting outPos!
        p.emitNan = true;
        CHECK(p.deformers.evaluateStage(p.deformers.context, MMS_DEFORMER_STAGE_POST_SKIN, &evalIn, &evalOut) == MMS_E_ARGUMENT);
        CHECK(std::fabs(outPos[0] - 9.0f) < 1e-5f && std::fabs(outPos[3] - 18.0f) < 1e-5f);
        p.emitNan = false;

        CHECK(p.deformers.unregisterDeformer(p.deformers.context, dh1) == MMS_OK);
        CHECK(p.deformers.unregisterDeformer(p.deformers.context, dh2) == MMS_OK);

        // 3. Resolve() precedence: explicit plugin.json wins over loose manifest-less DLL
        {
            plugins::Discovery disc;
            plugins::Manifest loose{};
            loose.id = "auto.native.mmv4mms";
            loose.entry = L"C:/PLUGINS/MMV4MMS.dll";
            loose.implicitManifest = true;
            plugins::Manifest pkg{};
            pkg.id = "mmv4mms";
            pkg.entry = L"C:/PLUGINS/mmv4mms/MMV4MMS.dll";
            pkg.implicitManifest = false;
            disc.packages = {loose, pkg};
            const auto order = plugins::Resolve(disc, {});
            CHECK(order.size() == 1u && order[0] == 1u);

            // Two explicit packages with the same ID still fail duplicate resolution.
            disc.packages = {pkg, pkg};
            CHECK(plugins::Resolve(disc, {}).empty());

            // Two loose DLLs with the same ID still fail duplicate resolution.
            disc.packages = {loose, loose};
            CHECK(plugins::Resolve(disc, {}).empty());
        }

        CHECK(manager.Stop());
        std::error_code ec;
        fs::remove_all(scratch, ec);
        std::printf("format_compute_tests: PASS (%u checks)\n", checks);
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "FAIL: %s\n", e.what());
        return 1;
    }
}
