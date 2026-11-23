#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <mms/evaluation.h>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <new>
#include <thread>

#pragma comment(linker, "/EXPORT:MMSPluginGetApi")

namespace {
template<class T> constexpr MmsHeader Header() { return {sizeof(T), 1, 0}; }
constexpr wchar_t WindowClass[] = L"MMSEnvironmentMotionProbe";
constexpr UINT Inspect = WM_APP + 0x6a;
constexpr MmsString Service{"mms.scene.evaluate", 18};
constexpr MmsHandle Canary = 0x15357291;
constexpr int64_t Large = INT64_C(1) << 56;
constexpr MmsTime BeforeNegativeCut{-4 * Large - 1, 30 * Large};
constexpr MmsTime BeforePositiveCut{11 * Large - 1, 30 * Large};
constexpr MmsTime BeforeAuthoredCut{5 * Large - 1, 30 * Large};

struct Lease {
    explicit Lease(const MmsEvaluationApiV1_4& table) : api(table) {}
    ~Lease() { Close(); }
    Lease(const Lease&) = delete;
    Lease& operator=(const Lease&) = delete;
    MmsResult Close() {
        if (!handle) return MMS_OK;
        const auto result = api.release(api.context, handle);
        if (result == MMS_OK) handle = 0;
        return result;
    }
    const MmsEvaluationApiV1_4& api;
    MmsHandle handle = 0;
};

struct Probe {
    explicit Probe(const MmsHostV1* api) : host(api), native(scene), authored(scene) {}
    const MmsHostV1* host;
    MmsEvaluationApiV1_4 scene{};
    MmsEvaluationApiV1_21 environment;
    Lease native, authored;
    MmsEnvironmentMotionInfoV1 nativeInfo{}, authoredInfo{};
    MmsEnvironmentMotionSampleV1 nativeHiddenFrame{}, authoredHiddenFrame{};
    HWND window = nullptr;
    HMODULE module = nullptr;
    unsigned opens = 0;

    void Log(const char* text) const { host->log(host->context, 1, {text, std::strlen(text)}); }
    MmsResult Fail(const char* text) const { Log(text); return MMS_E_FAILED; }
    MmsResult Report(const char* stage, MmsResult result) const {
        if (result != MMS_OK && result != MMS_E_NOT_READY) {
            char text[160];
            std::snprintf(text, sizeof(text), "environment motion %s returned %d", stage, int(result));
            Log(text);
        }
        return result;
    }
    MmsResult Capture(Lease& lease, uint64_t maxBytes = 0) const {
        const MmsEvaluationSceneQueryV1 query{Header<MmsEvaluationSceneQueryV1>(), maxBytes, 0, 0};
        return environment.createEnvironmentMotionSource(scene.context, &query, &lease.handle);
    }
    MmsResult Sample(const Lease& lease, MmsTime time, MmsEnvironmentMotionSampleV1& sample, uint32_t flags = 0) const {
        return environment.sampleEnvironmentMotion(scene.context, lease.handle, time, flags, &sample);
    }
};

bool Close(float actual, float wanted) { return std::abs(actual - wanted) < .00001f; }

struct Values {
    float x, r;
    uint32_t mode;
    float distance, acceleration;
    int32_t noise;
    uint32_t enabled;
};

bool Equal(const MmsEnvironmentMotionSampleV1& row, const Values& value) {
    return row.h.size == sizeof(row) && row.h.major == 1 && !row.h.minor &&
        Close(row.light.direction[0], value.x) && row.light.direction[1] == -1 &&
        Close(row.light.direction[2], -2 * value.x) && Close(row.light.color[0], value.r) &&
        row.light.color[1] == .25f && row.light.color[2] == .75f &&
        row.shadow.mode == value.mode && Close(row.shadow.distance, value.distance) &&
        Close(row.gravity.acceleration, value.acceleration) && Close(row.gravity.direction[0], value.x * .25f) &&
        row.gravity.direction[1] == -1 && row.gravity.direction[2] == 0 &&
        row.gravity.noise == value.noise && row.gravity.noiseEnabled == value.enabled;
}

MmsResult CheckSample(Probe& p, const Lease& source, MmsTime time, Values expected, uint32_t flags = 0) {
    MmsEnvironmentMotionSampleV1 row{};
    const auto result = p.Sample(source, time, row, flags);
    if (result != MMS_OK) return result;
    if (Equal(row, expected)) return MMS_OK;
    char text[280];
    std::snprintf(text, sizeof(text), "unexpected environment sample at %lld/%llu flags=%u: "
        "light x/r=%g/%g, shadow=%u/%g, gravity direction/acceleration/noise/enabled=%g/%g/%d/%u",
        static_cast<long long>(time.numerator), static_cast<unsigned long long>(time.denominator), flags,
        double(row.light.direction[0]), double(row.light.color[0]), row.shadow.mode, double(row.shadow.distance),
        double(row.gravity.direction[0]), double(row.gravity.acceleration), row.gravity.noise, row.gravity.noiseEnabled);
    return p.Fail(text);
}

MmsResult InspectRows(Probe& p, const Lease& source, bool authored, MmsEnvironmentMotionInfoV1& info) {
    if (const auto result = p.environment.describeEnvironmentMotion(p.scene.context, source.handle, &info); result != MMS_OK)
        return result;
    if (info.h.size != sizeof(info) || info.h.major != 1 || info.h.minor || !info.captureId || !info.retainedBytes ||
        info.authoredTracks != (authored ? 7u : 0u)) return p.Fail("invalid environment capture metadata");
    constexpr std::array<int, 5> frames{-12, -4, 0, 10, 11};
    for (unsigned track = 0; track < 3; ++track) {
        std::array<MmsEnvironmentMotionKeyV1, 5> rows{};
        if (info.keyCounts[track] != rows.size() ||
            p.environment.readEnvironmentMotionKeys(p.scene.context, source.handle, track, 0,
                uint32_t(rows.size()), rows.data()) != MMS_OK) return p.Fail("could not read all environment registrations");
        for (size_t i = 0; i < rows.size(); ++i) {
            const auto& row = rows[i];
            if (row.frame != frames[i] || row.h.size != sizeof(row) || row.h.major != 1 || row.h.minor ||
                bool(row.flags & MMS_MOTION_KEY_SELECTED) != (i == 0 || i == 1 || i == 3) ||
                bool(row.flags & MMS_ENVIRONMENT_KEY_AUTHORED) != (authored && i >= 2) ||
                (row.flags & ~(MMS_MOTION_KEY_SELECTED | MMS_ENVIRONMENT_KEY_AUTHORED)))
                return p.Fail("environment registration order, selection, or header changed");
        }
        if (track == MMS_ENVIRONMENT_LIGHT &&
            (rows.front().value.light.direction[0] != -3 || rows[3].value.light.color[0] != .625f))
            return p.Fail("registered light row payload changed");
        if (track == MMS_ENVIRONMENT_SHADOW &&
            (rows[1].value.shadow.mode != 2 || rows[4].value.shadow.distance != .875f))
            return p.Fail("registered shadow row payload changed");
        if (track == MMS_ENVIRONMENT_GRAVITY &&
            (rows[1].value.gravity.noise != 12 || rows[3].value.gravity.acceleration != 14 ||
             rows[4].value.gravity.noiseEnabled != 1)) return p.Fail("registered gravity row payload changed");
    }
    return MMS_OK;
}

MmsResult InspectNative(Probe& p) {
    if (p.opens != 1) return MMS_E_NOT_READY;
    if (auto r = p.Capture(p.native); r != MMS_OK) return r;
    if (auto r = InspectRows(p, p.native, false, p.nativeInfo); r != MMS_OK) return r;
    if (auto r = CheckSample(p, p.native, {-20, 30}, {-3, .125f, 1, .125f, 4, 3, 0}); r != MMS_OK) return r;
    if (auto r = CheckSample(p, p.native, {-8, 30}, {-2, .25f, 1, .375f, 6, 3, 0}); r != MMS_OK) return r;
    if (auto r = CheckSample(p, p.native, BeforeNegativeCut, {-1, .375f, 1, .625f, 8, 3, 0}); r != MMS_OK) return r;
    if (auto r = CheckSample(p, p.native, {-4, 30}, {-1, .375f, 2, .625f, 8, 12, 1}); r != MMS_OK) return r;
    if (auto r = CheckSample(p, p.native, {-2, 30}, {0, .4375f, 2, .4375f, 9, 12, 1}); r != MMS_OK) return r;
    if (auto r = CheckSample(p, p.native, {0, 1}, {1, .5f, 0, .25f, 10, 7, 0}); r != MMS_OK) return r;
    if (auto r = CheckSample(p, p.native, {21, 60}, {4, .75f, 1, .375f, 16, 6, 0}); r != MMS_OK) return r;
    if (auto r = CheckSample(p, p.native, {21, 60}, {4, .75f, 1, .625f, 16, 6, 0},
            MMS_ENVIRONMENT_INTERPOLATE_ADJACENT_SHADOW); r != MMS_OK) return r;
    if (auto r = CheckSample(p, p.native, BeforePositiveCut, {5, .875f, 1, .375f, 18, 9, 0}); r != MMS_OK) return r;
    if (auto r = CheckSample(p, p.native, {11, 30}, {5, .875f, 2, .875f, 18, 10, 1}); r != MMS_OK) return r;
    if (auto r = CheckSample(p, p.native, {20, 30}, {5, .875f, 2, .875f, 18, 10, 1}); r != MMS_OK) return r;
    if (auto r = p.Sample(p.native, {5, 30}, p.nativeHiddenFrame); r != MMS_OK) return r;
    p.Log("environment 1.21 verified signed registered light shadow gravity interpolation and exact cut states");
    return MMS_OK;
}

MmsResult InspectWorker(Probe& p) {
    MmsEnvironmentMotionSampleV1 worker{}, canary{};
    std::memset(&canary, 0x5a, sizeof(canary));
    auto rejected = canary;
    MmsHandle unmodified = Canary;
    const MmsEvaluationSceneQueryV1 query{Header<MmsEvaluationSceneQueryV1>(), 0, 0, 0};
    MmsResult sample = MMS_E_FAILED, capture = MMS_E_FAILED, invalid = MMS_E_FAILED;
    MmsResult retained = MMS_E_FAILED, released = MMS_E_FAILED;
    std::thread thread([&] {
        Lease held{p.scene};
        retained = p.scene.retain(p.scene.context, p.native.handle, &held.handle);
        if (retained == MMS_OK) {
            sample = p.Sample(held, {1, 6}, worker);
            released = held.Close();
        }
        capture = p.environment.createEnvironmentMotionSource(p.scene.context, &query, &unmodified);
        invalid = p.Sample(p.native, {1, 0}, rejected);
    });
    MmsEnvironmentMotionSampleV1 foreground{};
    const auto sampled = p.Sample(p.native, {5, 30}, foreground);
    thread.join();
    if (retained != MMS_OK || released != MMS_OK || sampled != MMS_OK || sample != MMS_OK ||
        std::memcmp(&worker, &p.nativeHiddenFrame, sizeof(worker)) ||
        std::memcmp(&foreground, &worker, sizeof(foreground)) ||
        capture != MMS_E_THREAD || unmodified != Canary || invalid != MMS_E_ARGUMENT ||
        std::memcmp(&rejected, &canary, sizeof(canary)))
        return p.Fail("environment worker isolation or invalid time output guarantee failed");
    const MmsEvaluationSceneQueryV1 small{Header<MmsEvaluationSceneQueryV1>(), 1, 0, 0};
    MmsEnvironmentMotionKeyV1 row{}, before{};
    std::memset(&row, 0x5a, sizeof(row));
    before = row;
    if (p.environment.createEnvironmentMotionSource(p.scene.context, &small, &unmodified) != MMS_E_MEMORY ||
        unmodified != Canary || p.Sample(p.native, {0, 1}, rejected, 2) != MMS_E_ARGUMENT ||
        std::memcmp(&rejected, &canary, sizeof(canary)) ||
        p.environment.readEnvironmentMotionKeys(p.scene.context, p.native.handle, MMS_ENVIRONMENT_LIGHT,
            5, 1, &row) != MMS_E_ARGUMENT || std::memcmp(&row, &before, sizeof(row)))
        return p.Fail("environment budget or invalid input modified caller output");
    p.Log("environment 1.21 verified worker reads UI-only capture and caller output canaries");
    return MMS_OK;
}

MmsResult CompareRetained(Probe& p, const Lease& source, const MmsEnvironmentMotionSampleV1& expected) {
    MmsEnvironmentMotionSampleV1 row{};
    if (auto r = p.Sample(source, {5, 30}, row); r != MMS_OK) return r;
    return std::memcmp(&row, &expected, sizeof(row)) == 0 ? MMS_OK : p.Fail("held environment source changed after PMM reopen");
}

MmsResult InspectReopened(Probe& p, bool authored) {
    if (p.opens != (authored ? 4u : 2u)) return MMS_E_NOT_READY;
    Lease latest{p.scene};
    MmsEnvironmentMotionInfoV1 info{};
    if (auto r = p.Capture(latest); r != MMS_OK) return r;
    if (auto r = InspectRows(p, latest, authored, info); r != MMS_OK) return r;
    const auto& original = authored ? p.authoredInfo : p.nativeInfo;
    if (info.sceneGeneration == original.sceneGeneration || info.captureId == original.captureId)
        return p.Fail("open did not publish a newly frozen environment source");
    if (auto r = CompareRetained(p, p.native, p.nativeHiddenFrame); r != MMS_OK) return r;
    if (authored) {
        if (auto r = CompareRetained(p, p.authored, p.authoredHiddenFrame); r != MMS_OK) return r;
    }
    if (auto r = CompareRetained(p, latest, authored ? p.authoredHiddenFrame : p.nativeHiddenFrame); r != MMS_OK) return r;
    p.Log(authored ? "environment 1.21 resaved and reopened hidden authored lanes while both old sources stayed frozen" :
        "environment 1.21 resaved and reopened signed native light shadow and gravity rows");
    return MMS_OK;
}

MmsResult InspectAuthored(Probe& p) {
    if (p.opens != 3) return MMS_E_NOT_READY;
    if (auto r = p.Capture(p.authored); r != MMS_OK) return r;
    if (auto r = InspectRows(p, p.authored, true, p.authoredInfo); r != MMS_OK) return r;
    if (auto r = p.Sample(p.authored, {5, 30}, p.authoredHiddenFrame); r != MMS_OK) return r;
    const auto& row = p.authoredHiddenFrame;
    if (row.light.direction[0] != 7.75f || row.shadow.mode != 2 || row.shadow.distance != .75f ||
        row.gravity.acceleration != 21.5f || row.gravity.noise != 42 || row.gravity.noiseEnabled != 1)
        return p.Fail("authored hidden environment points were not sampled");
    MmsEnvironmentMotionSampleV1 justBefore{};
    if (auto r = p.Sample(p.authored, BeforeAuthoredCut, justBefore); r != MMS_OK) return r;
    if (justBefore.shadow.mode != 0 || justBefore.gravity.noiseEnabled != 0)
        return p.Fail("authored discrete environment keys advanced across an inexact time");
    if (auto r = CheckSample(p, p.authored, {-2, 30}, {0, .4375f, 2, .4375f, 9, 12, 1}); r != MMS_OK) return r;
    if (auto r = CompareRetained(p, p.native, p.nativeHiddenFrame); r != MMS_OK) return r;
    p.Log("environment 1.21 verified positive free curves and their hidden exact-time steps independent of signed registration");
    return MMS_OK;
}

LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM action, LPARAM data) {
    if (message == WM_NCCREATE)
        SetWindowLongPtrW(window, GWLP_USERDATA,
            reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(data)->lpCreateParams));
    if (message != Inspect) return DefWindowProcW(window, message, action, data);
    auto& p = *reinterpret_cast<Probe*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    try {
        switch (action) {
        case 1: return p.Report("native fixtures", InspectNative(p));
        case 2: return p.Report("worker and errors", InspectWorker(p));
        case 3: return p.Report("native reopen", InspectReopened(p, false));
        case 4: return p.Report("authored fixtures", InspectAuthored(p));
        case 5: return p.Report("authored reopen", InspectReopened(p, true));
        default: return MMS_E_ARGUMENT;
        }
    } catch (...) { return p.Fail("environment probe threw an exception"); }
}

MmsResult MMS_CALL Create(const MmsHostV1* host, const MmsCreateInfoV1*, void** out) {
    *out = new (std::nothrow) Probe(host);
    return *out ? MMS_OK : MMS_E_MEMORY;
}

MmsResult MMS_CALL Start(void* state) {
    auto& p = *static_cast<Probe*>(state);
    static_assert(offsetof(MmsEvaluationApiV1_21, createEnvironmentMotionSource) == sizeof(MmsEvaluationApiV1_20));
    const auto query = [&](uint32_t minor, uint32_t bytes, void* out) {
        return p.host->queryService(p.host->context, Service, 1, minor, bytes, out);
    };
    struct Previous { MmsEvaluationApiV1_20 api{}; uint64_t canary = Canary; } previous;
    if (query(20, sizeof(previous), &previous) != MMS_OK || previous.canary != Canary ||
        query(21, sizeof(previous.api), &previous) != MMS_E_ARGUMENT || previous.canary != Canary ||
        query(4, sizeof(p.scene), &p.scene) != MMS_OK ||
        query(21, sizeof(p.environment), &p.environment) != MMS_OK ||
        !p.environment.createEnvironmentMotionSource || !p.environment.describeEnvironmentMotion ||
        !p.environment.readEnvironmentMotionKeys || !p.environment.sampleEnvironmentMotion)
        return p.Fail("environment probe could not negotiate service versions");
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&WindowProc), &p.module)) return MMS_E_FAILED;
    WNDCLASSW klass{};
    klass.lpfnWndProc = WindowProc;
    klass.hInstance = p.module;
    klass.lpszClassName = WindowClass;
    if (!RegisterClassW(&klass)) return MMS_E_FAILED;
    p.window = CreateWindowExW(0, WindowClass, nullptr, 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, p.module, &p);
    if (!p.window) { UnregisterClassW(WindowClass, p.module); return MMS_E_FAILED; }
    return MMS_OK;
}

MmsResult MMS_CALL Stop(void* state) {
    auto& p = *static_cast<Probe*>(state);
    if (p.window) {
        DestroyWindow(p.window);
        UnregisterClassW(WindowClass, p.module);
        p.window = nullptr;
    }
    const auto native = p.native.Close(), authored = p.authored.Close();
    if (native == MMS_OK && authored == MMS_OK) p.Log("environment sources released on normal stop");
    return native != MMS_OK ? native : authored;
}

void MMS_CALL Event(void* state, const MmsEventV1* event) {
    if (event->kind == MMS_EVENT_PROJECT_OPENED) ++static_cast<Probe*>(state)->opens;
}

void MMS_CALL Destroy(void* state) { delete static_cast<Probe*>(state); }
}

extern "C" MmsResult MMS_CALL MMSPluginGetApi(uint32_t major, uint32_t minor, uint32_t bytes, MmsPluginApiV1* out) {
    if (major != 1 || minor) return MMS_E_VERSION;
    if (!out || bytes < sizeof(*out)) return MMS_E_ARGUMENT;
    *out = {Header<MmsPluginApiV1>(), Create, Start, Event, Stop, Destroy};
    return MMS_OK;
}
