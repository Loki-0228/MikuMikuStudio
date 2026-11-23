#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <mms/evaluation.h>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <new>
#include <vector>

#pragma comment(linker, "/EXPORT:MMSPluginGetApi")

namespace {
template<class T> constexpr MmsHeader Header() { return {sizeof(T), 1, 0}; }
constexpr wchar_t WindowClass[] = L"MMSNegativeEnvironmentAuthorProbe";
constexpr UINT Inspect = WM_APP + 0x6c;
constexpr MmsString Service{"mms.scene.evaluate", 18};
constexpr int64_t Large = INT64_C(1) << 56;
constexpr MmsTime BeforeCut{-7 * Large - 1, 30 * Large};

struct Lease {
    explicit Lease(const MmsEvaluationApiV1_4& table) : api(table) {}
    ~Lease() { Close(); }
    Lease(const Lease&) = delete;
    Lease& operator=(const Lease&) = delete;
    MmsResult Close() {
        if (!handle) return MMS_OK;
        const auto status = api.release(api.context, handle);
        if (!status) handle = 0;
        return status;
    }
    const MmsEvaluationApiV1_4& api;
    MmsHandle handle = 0;
};

struct Probe {
    explicit Probe(const MmsHostV1* api) : host(api), original(scene) {}
    const MmsHostV1* host;
    MmsEvaluationApiV1_4 scene{};
    MmsEvaluationApiV1_21 read;
    MmsEvaluationApiV1_22 write;
    Lease original;
    MmsEnvironmentMotionInfoV1 originalInfo{};
    HWND window = nullptr;
    HMODULE module = nullptr;
    unsigned opened = 0;
    bool hasWriter = false, edited = false;

    void Log(const char* text) const { host->log(host->context, 1, {text, std::strlen(text)}); }
    MmsResult Fail(const char* text) const { Log(text); return MMS_E_FAILED; }
    MmsResult Capture(Lease& lease) const {
        const MmsEvaluationSceneQueryV1 request{Header<MmsEvaluationSceneQueryV1>(), 0, 0, 0};
        return read.createEnvironmentMotionSource(scene.context, &request, &lease.handle);
    }
};

struct Expected {
    float lightX;
    uint32_t mode;
    float distance, strength;
    int32_t noise;
    uint32_t enabled;
};

bool Equal(float a, float b) { return std::abs(a - b) <= .00001f; }

MmsResult CheckSample(const Probe& p, const Lease& source, MmsTime time, Expected expected) {
    MmsEnvironmentMotionSampleV1 actual{};
    const auto status = p.read.sampleEnvironmentMotion(p.scene.context, source.handle, time, 0, &actual);
    if (status) return status;
    if (Equal(actual.light.direction[0], expected.lightX) && actual.shadow.mode == expected.mode &&
        Equal(actual.shadow.distance, expected.distance) && Equal(actual.gravity.acceleration, expected.strength) &&
        actual.gravity.noise == expected.noise && actual.gravity.noiseEnabled == expected.enabled) return MMS_OK;
    char message[256];
    std::snprintf(message, sizeof(message), "signed environment sample %lld/%llu: light x=%g, shadow=%u/%g, gravity=%g/%d/%u",
        static_cast<long long>(time.numerator), static_cast<unsigned long long>(time.denominator),
        double(actual.light.direction[0]), actual.shadow.mode, double(actual.shadow.distance),
        double(actual.gravity.acceleration), actual.gravity.noise, actual.gravity.noiseEnabled);
    return p.Fail(message);
}

MmsResult CheckSamples(const Probe& p, const Lease& source, bool authored) {
    struct Row {
        MmsTime time;
        Expected author;
        Expected legacy;
    };
    constexpr std::array special{
        Row{{-14, 30}, {-4, 0, .0625f, 3, 2, 0}, {-4, 0, .09375f, 3, 1, 1}},
        Row{{-8, 30}, {12, 1, .875f, 32, 3, 0}, {-2, 1, .375f, 6, 3, 0}},
        Row{BeforeCut, {8.75f, 1, .8125f, 26, 3, 0}, {-1.75f, 1, .4375f, 6.5f, 3, 0}},
        Row{{-7, 30}, {8.75f, 0, .8125f, 26, 42, 1}, {-1.75f, 1, .4375f, 6.5f, 3, 0}},
    };
    for (const auto& row : special) {
        if (const auto status = CheckSample(p, source, row.time, authored ? row.author : row.legacy)) return status;
    }
    if (const auto status = CheckSample(p, source, {-4, 30}, {-1, 2, .625f, 8, 12, 1})) return status;
    if (const auto status = CheckSample(p, source, {-2, 30}, {0, 2, .4375f, 9, 12, 1})) return status;
    if (const auto status = CheckSample(p, source, {0, 1}, {1, 0, .25f, 10, 7, 0})) return status;
    return CheckSample(p, source, {5, 30}, {7.75f, 2, .75f, 21.5f, 42, 1});
}

MmsResult CheckRows(const Probe& p, const Lease& source, bool authored, bool edited, MmsEnvironmentMotionInfoV1& info) {
    if (const auto status = p.read.describeEnvironmentMotion(p.scene.context, source.handle, &info)) return status;
    // Positive authors are present even when the optional signed record is stale.
    if (info.authoredTracks != 7 || !info.captureId || !info.retainedBytes)
        return p.Fail("signed environment source lost its positive authored metadata");
    constexpr std::array coreFrames{-16, -12, -4, 0, 10, 11};
    for (uint32_t track = 0; track < 3; ++track) {
        std::vector<int32_t> frames;
        if (track == MMS_ENVIRONMENT_LIGHT) {
            if (edited) frames = {-22, -21};
            else frames = {-20};
        }
        frames.insert(frames.end(), coreFrames.begin(), coreFrames.end());
        std::array<MmsEnvironmentMotionKeyV1, 8> rows{};
        if (info.keyCounts[track] != frames.size() || p.read.readEnvironmentMotionKeys(p.scene.context, source.handle,
                track, 0, uint32_t(frames.size()), rows.data()) != MMS_OK)
            return p.Fail("signed environment registration count changed unexpectedly");
        for (size_t i = 0; i < frames.size(); ++i) {
            const auto frame = frames[i];
            uint32_t flags = 0;
            if ((frame < 0 && frame >= -20) || frame == 10) flags |= MMS_MOTION_KEY_SELECTED;
            if (frame >= 0 || (authored && frame == -4)) flags |= MMS_ENVIRONMENT_KEY_AUTHORED;
            const auto& row = rows[i];
            if (row.frame != frame || row.flags != flags || row.h.size != sizeof(row) || row.h.major != 1 || row.h.minor)
                return p.Fail("registered signed frame, signed author flag or selection changed");
            if (track == MMS_ENVIRONMENT_LIGHT && frame < -20 && row.value.light.color[0] != .25f)
                return p.Fail("new disjoint light key lost its exact value");
        }
    }
    return CheckSamples(p, source, authored);
}

MmsResult VerifyOriginal(Probe& p) {
    if (p.opened != 1) return MMS_E_NOT_READY;
    if (const auto status = p.Capture(p.original)) return status;
    if (const auto status = CheckRows(p, p.original, true, false, p.originalInfo)) return status;
    p.Log("negative environment PMM decoded native intervals and hidden author steps for light shadow and gravity");
    return MMS_OK;
}

MmsResult ReplaceOutsideAuthor(Probe& p) {
    if (!p.hasWriter) return MMS_E_VERSION;
    MmsEnvironmentValuesV1 value{};
    value.light = {{-5, -1, 10}, {.25f, .25f, .75f}};
    const std::array rows{
        MmsEnvironmentMotionKeyV1{Header<MmsEnvironmentMotionKeyV1>(), -22, 0, value},
        MmsEnvironmentMotionKeyV1{Header<MmsEnvironmentMotionKeyV1>(), -21, 0, value},
    };
    const MmsEnvironmentMotionReplaceV1 request{Header<MmsEnvironmentMotionReplaceV1>(), -22, -19, MMS_ENVIRONMENT_LIGHT,
        0, {rows.data(), rows.size(), sizeof(rows[0]), 1}};
    if (const auto status = p.write.replaceEnvironmentMotionRange(p.scene.context, p.original.handle, &request)) return status;
    p.edited = true;
    Lease current{p.scene};
    MmsEnvironmentMotionInfoV1 info{};
    if (p.Capture(current) != MMS_OK || CheckRows(p, current, true, true, info) != MMS_OK ||
        CheckSamples(p, p.original, true) != MMS_OK || info.sceneRevision == p.originalInfo.sceneRevision)
        return p.Fail("disjoint signed replacement changed previously authored trajectory or frozen source");
    p.Log("negative environment PMM changed signed registrations outside the three authored intervals");
    return MMS_OK;
}

MmsResult VerifyCurrent(Probe& p, unsigned stage) {
    if (p.opened != stage - 1) return MMS_E_NOT_READY;
    const bool authored = stage == 3;
    Lease current{p.scene};
    if (const auto status = p.Capture(current)) return status;
    MmsEnvironmentMotionInfoV1 live{}, retained{};
    if (const auto status = CheckRows(p, current, authored, authored && p.edited, live)) return status;
    if (live.sceneGeneration == p.originalInfo.sceneGeneration ||
        CheckRows(p, p.original, true, false, retained) != MMS_OK || retained.captureId != p.originalInfo.captureId)
        return p.Fail("project replacement changed the retained negative environment source");
    if (authored) p.Log("negative environment PMM ordinary save and reopen restored authored and native intervals");
    else if (stage == 4) p.Log("negative environment PMM ignored stale signed metadata and kept raw rows and positive authors");
    else p.Log("negative environment PMM ordinary resave omitted stale metadata and preserved frozen samples");
    return MMS_OK;
}

LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM stage, LPARAM arg) {
    if (message == WM_NCCREATE)
        SetWindowLongPtrW(window, GWLP_USERDATA,
            reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(arg)->lpCreateParams));
    if (message != Inspect) return DefWindowProcW(window, message, stage, arg);
    auto& p = *reinterpret_cast<Probe*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    try {
        switch (stage) {
        case 1: return VerifyOriginal(p);
        case 2: return ReplaceOutsideAuthor(p);
        case 3: case 4: case 5: return VerifyCurrent(p, unsigned(stage));
        default: return MMS_E_ARGUMENT;
        }
    } catch (...) { return p.Fail("negative environment author probe threw an exception"); }
}

MmsResult MMS_CALL Create(const MmsHostV1* host, const MmsCreateInfoV1*, void** out) {
    *out = new (std::nothrow) Probe(host);
    return *out ? MMS_OK : MMS_E_MEMORY;
}

MmsResult MMS_CALL Start(void* state) {
    auto& p = *static_cast<Probe*>(state);
    const auto query = [&](uint32_t minor, uint32_t bytes, void* out) {
        return p.host->queryService(p.host->context, Service, 1, minor, bytes, out);
    };
    if (query(4, sizeof(p.scene), &p.scene) != MMS_OK || query(21, sizeof(p.read), &p.read) != MMS_OK ||
        !p.scene.release || !p.read.createEnvironmentMotionSource || !p.read.describeEnvironmentMotion ||
        !p.read.readEnvironmentMotionKeys || !p.read.sampleEnvironmentMotion)
        return p.Fail("negative environment probe could not acquire the 1.21 reader");
    const auto writeStatus = query(22, sizeof(p.write), &p.write);
    if (writeStatus != MMS_E_VERSION && (writeStatus != MMS_OK || !p.write.replaceEnvironmentMotionRange))
        return p.Fail("negative environment probe could not acquire the advertised 1.22 writer");
    p.hasWriter = writeStatus == MMS_OK;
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

void MMS_CALL Event(void* state, const MmsEventV1* event) {
    if (event->kind == MMS_EVENT_PROJECT_OPENED) ++static_cast<Probe*>(state)->opened;
}

MmsResult MMS_CALL Stop(void* state) {
    auto& p = *static_cast<Probe*>(state);
    if (p.window) {
        DestroyWindow(p.window);
        UnregisterClassW(WindowClass, p.module);
        p.window = nullptr;
    }
    const auto status = p.original.Close();
    if (!status) p.Log("negative environment author frozen source released on normal stop");
    return status;
}

void MMS_CALL Destroy(void* state) { delete static_cast<Probe*>(state); }
}

extern "C" MmsResult MMS_CALL MMSPluginGetApi(uint32_t major, uint32_t minor, uint32_t bytes, MmsPluginApiV1* out) {
    if (major != 1 || minor) return MMS_E_VERSION;
    if (!out || bytes < sizeof(*out)) return MMS_E_ARGUMENT;
    *out = {Header<MmsPluginApiV1>(), Create, Start, Event, Stop, Destroy};
    return MMS_OK;
}
