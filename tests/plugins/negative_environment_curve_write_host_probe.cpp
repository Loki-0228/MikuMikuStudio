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
#include <vector>

#pragma comment(linker, "/EXPORT:MMSPluginGetApi")

namespace {
template<class T> constexpr MmsHeader Header() { return {sizeof(T), 1, 0}; }
template<class T> MmsSpan Span(const T* data, size_t count) { return {data, count, sizeof(T), 1}; }
constexpr wchar_t WindowClass[] = L"MMSNegativeEnvironmentCurveWriteProbe";
constexpr UINT Inspect = WM_APP + 0x6d;
constexpr MmsString Service{"mms.scene.evaluate", 18};
constexpr uint64_t Canary = UINT64_C(0x19f3c7fdaabd98a1);
constexpr int64_t Large = INT64_C(1) << 56;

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
    explicit Probe(const MmsHostV1* api) : host(api), original(scene), savedSource(scene) {}
    const MmsHostV1* host;
    MmsEvaluationApiV1_4 scene{};
    MmsEvaluationApiV1_23 curves;
    Lease original, savedSource;
    MmsEnvironmentMotionInfoV1 originalInfo{}, savedInfo{};
    HWND window = nullptr;
    HMODULE module = nullptr;
    unsigned opened = 0, saved = 0, committed = 0;

    const MmsEvaluationApiV1_21& Read() const { return curves.base.base; }
    void Log(const char* text) const { host->log(host->context, 1, {text, std::strlen(text)}); }
    MmsResult Fail(const char* text, MmsResult status = MMS_E_FAILED) const {
        char line[288];
        std::snprintf(line, sizeof(line), "%s (status %d)", text, int(status));
        Log(line);
        return MMS_E_FAILED;
    }
    MmsResult Capture(Lease& lease) const {
        const MmsEvaluationSceneQueryV1 request{Header<MmsEvaluationSceneQueryV1>(), 0, 0, 0};
        return Read().createEnvironmentMotionSource(scene.context, &request, &lease.handle);
    }
    MmsResult Apply(const Lease& lease, const MmsEnvironmentCurveReplaceV1& request) const {
        return curves.replaceNegativeEnvironmentCurves(scene.context, lease.handle, &request);
    }
};

MmsEnvironmentCurvePointV1 Point(int frame, double value, uint32_t interpolation) {
    return {Header<MmsEnvironmentCurvePointV1>(), frame, interpolation, value, 0, 0, 1. / 3, 1. / 3};
}

struct Batch {
    explicit Batch(uint32_t track) : track(track) {
        constexpr std::array<std::array<double, 6>, 3> left{{
            {-3, -1, 6, .125, .25, .75}, {1, .125}, {4, -.75, -1, 0, 3, 0},
        }};
        constexpr std::array<std::array<double, 6>, 3> right{{
            {2, -1, 2, .4375, .25, .75}, {1, .5}, {10, -.25, -1, 0, 14, 1},
        }};
        const uint32_t count = track == MMS_ENVIRONMENT_SHADOW ? 2 : 6;
        for (uint32_t i = 0; i < count; ++i) {
            const bool discrete = (track == MMS_ENVIRONMENT_SHADOW && i == 0) ||
                                  (track == MMS_ENVIRONMENT_GRAVITY && i >= 4);
            const auto interpolation = discrete ? MMS_ENVIRONMENT_CURVE_STEP : MMS_ENVIRONMENT_CURVE_LINEAR;
            auto& lane = points[i];
            lane.push_back(Point(-12, left[track][i], interpolation));
            if (track == MMS_ENVIRONMENT_LIGHT && i == 0) {
                lane.front().outSlope = 3;
                lane.push_back(Point(-8, 12, MMS_ENVIRONMENT_CURVE_BEZIER));
            }
            if (track == MMS_ENVIRONMENT_SHADOW && i == 0) lane.push_back(Point(-7, 0, interpolation));
            if (track == MMS_ENVIRONMENT_SHADOW && i == 1) lane.push_back(Point(-8, .875, interpolation));
            if (track == MMS_ENVIRONMENT_GRAVITY && i == 0) lane.push_back(Point(-8, 32, interpolation));
            if (track == MMS_ENVIRONMENT_GRAVITY && i == 4) lane.push_back(Point(-7, 42, interpolation));
            if (track == MMS_ENVIRONMENT_GRAVITY && i == 5) lane.push_back(Point(-7, 1, interpolation));
            lane.push_back(Point(-4, right[track][i], interpolation));
            lanes[i] = {Header<MmsEnvironmentCurveLaneV1>(), i, 0, Span(lane.data(), lane.size())};
        }
        edits[0] = {Header<MmsEnvironmentCurveEditV1>(), -12, MMS_ENVIRONMENT_CURVE_NATIVE,
                    Span<MmsEnvironmentCurveLaneV1>(nullptr, 0)};
        edits[1] = {Header<MmsEnvironmentCurveEditV1>(), -4, MMS_ENVIRONMENT_CURVE_AUTHORED, Span(lanes.data(), count)};
    }
    Batch(const Batch&) = delete;
    Batch& operator=(const Batch&) = delete;
    MmsEnvironmentCurveReplaceV1 Request() const {
        return {Header<MmsEnvironmentCurveReplaceV1>(), track, 0, Span(edits.data(), edits.size())};
    }
    void Legacy() {
        for (auto& edit : edits) {
            edit.mode = MMS_ENVIRONMENT_CURVE_LEGACY;
            edit.lanes = Span<MmsEnvironmentCurveLaneV1>(nullptr, 0);
        }
    }

    uint32_t track;
    std::array<std::vector<MmsEnvironmentCurvePointV1>, 6> points;
    std::array<MmsEnvironmentCurveLaneV1, 6> lanes{};
    std::array<MmsEnvironmentCurveEditV1, 2> edits{};
};

bool Near(float a, float b) { return std::abs(a - b) <= .00001f; }

MmsResult CheckSamples(const Probe& p, const Lease& lease, unsigned state) {
    constexpr std::array<MmsTime, 8> times{{
        {-14, 30}, {-10, 30}, {-8, 30}, {-7 * Large - 1, 30 * Large}, {-7, 30}, {-4, 30}, {-2, 30}, {5, 30},
    }};
    constexpr std::array<float, 8> baseX{-4, -2.5f, -2, -1.75f, -1.75f, -1, 0, 7.75f};
    constexpr std::array<float, 8> editedX{-4, 6, 12, 9.5f, 9.5f, 2, 1.5f, 7.75f};
    constexpr std::array<MmsEnvironmentShadowV1, 8> baseShadow{{
        {.09375f, 0}, {.25f, 1}, {.375f, 1}, {.4375f, 1}, {.4375f, 1}, {.625f, 2}, {.4375f, 2}, {.75f, 2},
    }};
    constexpr std::array<MmsEnvironmentShadowV1, 8> editedShadow{{
        {.0625f, 0}, {.5f, 1}, {.875f, 1}, {.78125f, 1}, {.78125f, 0}, {.5f, 1}, {.375f, 1}, {.75f, 2},
    }};
    constexpr std::array<MmsEnvironmentShadowV1, 8> restoredLegacy{{
        {.09375f, 0}, {.21875f, 1}, {.3125f, 1}, {.359375f, 1}, {.359375f, 1}, {.5f, 1}, {.375f, 1}, {.75f, 2},
    }};
    struct Gravity { float acceleration; int32_t noise; uint32_t enabled; };
    constexpr std::array<Gravity, 8> baseGravity{{
        {3, 1, 1}, {5, 3, 0}, {6, 3, 0}, {6.5f, 3, 0}, {6.5f, 3, 0}, {8, 12, 1}, {9, 12, 1}, {21.5f, 42, 1},
    }};
    constexpr std::array<Gravity, 8> editedGravity{{
        {3, 2, 0}, {18, 3, 0}, {32, 3, 0}, {26.5f, 3, 0}, {26.5f, 42, 1}, {10, 14, 1}, {10, 14, 1}, {21.5f, 42, 1},
    }};
    const auto& light = state >= 1 ? editedX : baseX;
    const auto& shadow = state == 4 ? restoredLegacy : state >= 2 ? editedShadow : baseShadow;
    const auto& gravity = state >= 3 ? editedGravity : baseGravity;
    for (size_t i = 0; i < times.size(); ++i) {
        MmsEnvironmentMotionSampleV1 actual{};
        const auto status = p.Read().sampleEnvironmentMotion(p.scene.context, lease.handle, times[i], 0, &actual);
        if (status) return status;
        if (Near(actual.light.direction[0], light[i]) && Near(actual.shadow.distance, shadow[i].distance) &&
            actual.shadow.mode == shadow[i].mode && Near(actual.gravity.acceleration, gravity[i].acceleration) &&
            actual.gravity.noise == gravity[i].noise && actual.gravity.noiseEnabled == gravity[i].enabled) continue;
        char message[250];
        std::snprintf(message, sizeof(message), "environment curve state %u sample %lld/%llu: light=%g shadow=%u/%g gravity=%g/%d/%u",
            state, static_cast<long long>(times[i].numerator), static_cast<unsigned long long>(times[i].denominator),
            double(actual.light.direction[0]), actual.shadow.mode, double(actual.shadow.distance),
            double(actual.gravity.acceleration), actual.gravity.noise, actual.gravity.noiseEnabled);
        return p.Fail(message);
    }
    return MMS_OK;
}

MmsResult CheckState(const Probe& p, const Lease& lease, unsigned state, MmsEnvironmentMotionInfoV1& info) {
    if (const auto status = p.Read().describeEnvironmentMotion(p.scene.context, lease.handle, &info)) return status;
    if (info.authoredTracks != 7 || !info.captureId || !info.retainedBytes)
        return p.Fail("1.23 changed the independent positive authoring");
    constexpr std::array frames{-20, -16, -12, -4, 0, 10, 11};
    for (uint32_t track = 0; track < 3; ++track) {
        const bool light = track == MMS_ENVIRONMENT_LIGHT;
        const size_t start = light ? 0 : 1;
        const auto count = uint32_t(frames.size() - start);
        const bool updated = state > track;
        const bool authored = updated && !(track == MMS_ENVIRONMENT_SHADOW && state == 4);
        std::array<MmsEnvironmentMotionKeyV1, frames.size()> rows{};
        if (info.keyCounts[track] != count || p.Read().readEnvironmentMotionKeys(p.scene.context, lease.handle,
                track, 0, count, rows.data()) != MMS_OK) return p.Fail("1.23 changed the set of registered keys");
        for (size_t i = 0; i < count; ++i) {
            const auto frame = frames[start + i];
            const auto& row = rows[i];
            uint32_t flags = 0;
            if (frame < 0 || frame == 10) flags |= MMS_MOTION_KEY_SELECTED;
            if (frame >= 0 || (frame == -4 && authored)) flags |= MMS_ENVIRONMENT_KEY_AUTHORED;
            if (row.frame != frame || row.flags != flags || row.h.size != sizeof(row) || row.h.major != 1 || row.h.minor)
                return p.Fail("1.23 altered selection, destination, or unrelated author flag");
            if (frame != -4) continue;
            if (light && (row.value.light.direction[0] != (updated ? 2.f : -1.f) ||
                          row.value.light.color[0] != (updated ? .4375f : .375f)))
                return p.Fail("raw light endpoint did not follow the authored write");
            if (track == MMS_ENVIRONMENT_SHADOW && (row.value.shadow.mode != (updated ? 1u : 2u) ||
                    row.value.shadow.distance != (updated ? .5f : .625f)))
                return p.Fail("raw shadow endpoint did not follow the authored write");
            if (track == MMS_ENVIRONMENT_GRAVITY && (row.value.gravity.acceleration != (updated ? 10.f : 8.f) ||
                    row.value.gravity.noise != (updated ? 14 : 12)))
                return p.Fail("raw gravity endpoint did not follow the authored write");
        }
    }
    return CheckSamples(p, lease, state);
}

MmsResult CheckOriginal(const Probe& p) {
    MmsEnvironmentMotionInfoV1 retained{};
    if (const auto status = CheckState(p, p.original, 0, retained)) return status;
    return retained.captureId == p.originalInfo.captureId && retained.sceneRevision == p.originalInfo.sceneRevision &&
           retained.sceneGeneration == p.originalInfo.sceneGeneration ? MMS_OK : p.Fail("original frozen source changed");
}

MmsResult Prepare(Probe& p) {
    if (p.opened != 1) return MMS_E_NOT_READY;
    if (const auto status = p.Capture(p.original)) return status;
    return CheckState(p, p.original, 0, p.originalInfo);
}

MmsResult Reject(Probe& p) {
    Batch batch{MMS_ENVIRONMENT_SHADOW};
    const auto request = batch.Request();
    auto& mode = batch.points[0][1];
    mode.value = 3;
    if (const auto status = p.Apply(p.original, request); status != MMS_E_ARGUMENT)
        return p.Fail("invalid discrete point after valid native row", status);
    mode.value = 0;
    auto& start = batch.points[1].front();
    start.frame = -11;
    if (const auto status = p.Apply(p.original, request); status != MMS_E_ARGUMENT)
        return p.Fail("late authored lane starts after its predecessor", status);
    start.frame = -12;
    auto& strength = batch.points[1].back();
    strength.frame = -3;
    if (const auto status = p.Apply(p.original, request); status != MMS_E_ARGUMENT)
        return p.Fail("late authored lane ends outside its destination", status);
    strength.frame = -4;
    MmsResult workerResult = MMS_OK;
    std::thread worker([&] { workerResult = p.Apply(p.original, request); });
    worker.join();
    if (workerResult != MMS_E_THREAD) return p.Fail("worker attempted signed curve edit", workerResult);
    Lease fresh{p.scene};
    MmsEnvironmentMotionInfoV1 current{};
    if (p.Capture(fresh) != MMS_OK || CheckState(p, fresh, 0, current) != MMS_OK ||
        current.sceneRevision != p.originalInfo.sceneRevision || CheckOriginal(p) != MMS_OK)
        return p.Fail("invalid final row published its earlier valid Native edit");
    p.Log("environment curve 1.23 rejected malformed late rows and worker without publishing mode or endpoint changes");
    return MMS_OK;
}

MmsResult Commit(Probe& p, uint32_t track) {
    if (p.committed != track) return p.Fail("1.23 test stages must commit in track order");
    Batch batch{track};
    const auto request = batch.Request();
    if (const auto status = p.Apply(p.original, request)) return status;
    Lease fresh{p.scene}, after{p.scene};
    MmsEnvironmentMotionInfoV1 changed{}, noop{};
    if (p.Capture(fresh) != MMS_OK || CheckState(p, fresh, track + 1, changed) != MMS_OK ||
        changed.sceneRevision == p.originalInfo.sceneRevision || CheckOriginal(p) != MMS_OK)
        return p.Fail("1.23 write failed to apply the requested native and authored intervals");
    if (const auto stale = p.Apply(p.original, request); stale != MMS_E_STALE)
        return p.Fail("same-track author change accepted old source", stale);
    if (p.Apply(fresh, request) != MMS_OK || p.Capture(after) != MMS_OK || CheckState(p, after, track + 1, noop) != MMS_OK ||
        noop.sceneRevision != changed.sceneRevision)
        return p.Fail("identical signed environment curve replay was not a no-op");
    ++p.committed;
    if (p.committed == 3) {
        if (p.Capture(p.savedSource) != MMS_OK || CheckState(p, p.savedSource, 3, p.savedInfo) != MMS_OK)
            return p.Fail("could not retain authored state for reopen regression");
        p.Log("environment curve 1.23 authored all three tracks, edited raw endpoints and kept unrelated frozen sources eligible");
    }
    return MMS_OK;
}

MmsResult RestoreLegacy(Probe& p) {
    Batch shadow{MMS_ENVIRONMENT_SHADOW};
    shadow.Legacy();
    if (const auto status = p.Apply(p.savedSource, shadow.Request())) return status;
    Lease fresh{p.scene};
    MmsEnvironmentMotionInfoV1 current{}, retained{};
    if (p.Capture(fresh) != MMS_OK || CheckState(p, fresh, 4, current) != MMS_OK ||
        CheckState(p, p.savedSource, 3, retained) != MMS_OK || retained.captureId != p.savedInfo.captureId)
        return p.Fail("Legacy transition lost raw endpoint data or changed the retained source");
    p.Log("environment curve 1.23 switched Native and Authored intervals to Legacy while retaining their raw values");
    return MMS_OK;
}

MmsResult Verify(Probe& p, unsigned state, bool reopened) {
    if (reopened && (p.opened != 2 || !p.saved)) return MMS_E_NOT_READY;
    Lease fresh{p.scene};
    MmsEnvironmentMotionInfoV1 current{}, retained{};
    if (const auto status = p.Capture(fresh)) return status;
    if (CheckState(p, fresh, state, current) != MMS_OK || CheckOriginal(p) != MMS_OK ||
        CheckState(p, p.savedSource, 3, retained) != MMS_OK || retained.captureId != p.savedInfo.captureId)
        return p.Fail("ordinary Undo, Redo or Open did not restore authored state and frozen captures");
    if (reopened) {
        Batch shadow{MMS_ENVIRONMENT_SHADOW};
        if (current.sceneGeneration == retained.sceneGeneration || p.Apply(p.savedSource, shadow.Request()) != MMS_E_STALE)
            return p.Fail("old generation accepted an identical edit after PMM reopen");
        p.Log("environment curve 1.23 ordinary Save and Open kept registered values, hidden authoring and stale-source isolation");
    } else if (!state) {
        p.Log("environment curve 1.23 ordinary Undo restored all three initial tracks without losing frozen writes");
    } else if (state == 4) {
        p.Log("environment curve 1.23 ordinary Redo restored the two Legacy shadow modes and the other authored tracks");
    }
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
        case 1: return Prepare(p);
        case 2: return Reject(p);
        case 3: case 4: case 5: return Commit(p, uint32_t(stage - 3));
        case 6: return RestoreLegacy(p);
        case 10: case 11: case 12: case 13: case 14: return Verify(p, unsigned(stage - 10), false);
        case 15: return Verify(p, 3, true);
        default: return MMS_E_ARGUMENT;
        }
    } catch (...) { return p.Fail("1.23 negative environment curve probe threw an exception"); }
}

MmsResult MMS_CALL Create(const MmsHostV1* host, const MmsCreateInfoV1*, void** out) {
    *out = new (std::nothrow) Probe(host);
    return *out ? MMS_OK : MMS_E_MEMORY;
}

MmsResult MMS_CALL Start(void* state) {
    static_assert(offsetof(MmsEvaluationApiV1_23, replaceNegativeEnvironmentCurves) == sizeof(MmsEvaluationApiV1_22));
    static_assert(sizeof(MmsEnvironmentCurvePointV1) == 56 && sizeof(MmsEnvironmentCurveLaneV1) == 40 &&
                  sizeof(MmsEnvironmentCurveEditV1) == 40 && sizeof(MmsEnvironmentCurveReplaceV1) == 40);
    auto& p = *static_cast<Probe*>(state);
    const auto query = [&](uint32_t minor, uint32_t bytes, void* out) {
        return p.host->queryService(p.host->context, Service, 1, minor, bytes, out);
    };
    struct Previous { MmsEvaluationApiV1_22 api; uint64_t guard = Canary; } previous;
    if (query(22, sizeof(previous.api), &previous) != MMS_OK || previous.guard != Canary)
        return p.Fail("environment 1.22 sized prefix negotiation failed");
    std::array<unsigned char, sizeof(previous)> before{};
    std::memcpy(before.data(), &previous, sizeof(previous));
    if (query(23, sizeof(previous.api), &previous) != MMS_E_ARGUMENT ||
        std::memcmp(before.data(), &previous, sizeof(previous)) || query(4, sizeof(p.scene), &p.scene) != MMS_OK ||
        query(23, sizeof(p.curves), &p.curves) != MMS_OK || !p.curves.replaceNegativeEnvironmentCurves || !p.scene.release ||
        !p.Read().createEnvironmentMotionSource || !p.Read().describeEnvironmentMotion || !p.Read().readEnvironmentMotionKeys ||
        !p.Read().sampleEnvironmentMotion) return p.Fail("environment 1.23 sized negotiation or old-table canary failed");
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
    auto& p = *static_cast<Probe*>(state);
    if (event->kind == MMS_EVENT_PROJECT_OPENED) ++p.opened;
    if (event->kind == MMS_EVENT_PROJECT_SAVED) ++p.saved;
}

MmsResult MMS_CALL Stop(void* state) {
    auto& p = *static_cast<Probe*>(state);
    if (p.window) {
        DestroyWindow(p.window);
        UnregisterClassW(WindowClass, p.module);
        p.window = nullptr;
    }
    const auto original = p.original.Close(), saved = p.savedSource.Close();
    if (!original && !saved) p.Log("environment curve 1.23 original and authored sources released on normal stop");
    return original ? original : saved;
}

void MMS_CALL Destroy(void* state) { delete static_cast<Probe*>(state); }
}

extern "C" MmsResult MMS_CALL MMSPluginGetApi(uint32_t major, uint32_t minor, uint32_t bytes, MmsPluginApiV1* out) {
    if (major != 1 || minor) return MMS_E_VERSION;
    if (!out || bytes < sizeof(*out)) return MMS_E_ARGUMENT;
    *out = {Header<MmsPluginApiV1>(), Create, Start, Event, Stop, Destroy};
    return MMS_OK;
}
