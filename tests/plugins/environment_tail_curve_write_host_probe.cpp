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
constexpr wchar_t WindowClass[] = L"MMSEnvironmentTailCurveWriteProbe";
constexpr UINT Inspect = WM_APP + 0x6f;
constexpr MmsString Service{"mms.scene.evaluate", 18};
constexpr uint64_t Canary = UINT64_C(0x32eec156b5733e41);
constexpr int64_t Large = INT64_C(1) << 56;
constexpr std::array<MmsTime, 12> Times{{
    {-14, 30}, {-8, 30}, {-7 * Large - 1, 30 * Large}, {-7, 30}, {-4, 30},
    {-3, 30}, {-2 * Large - 1, 30 * Large}, {-2, 30}, {-1, 30}, {-1, 30 * Large}, {0, 1}, {5, 30},
}};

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

using Keys = std::array<std::vector<MmsEnvironmentMotionKeyV1>, 3>;
struct Probe {
    explicit Probe(const MmsHostV1* api) : host(api), original(scene), authored(scene) {}
    const MmsHostV1* host;
    MmsEvaluationApiV1_4 scene{};
    MmsEvaluationApiV1_25 curves;
    Lease original, authored;
    Keys originalKeys;
    MmsEnvironmentMotionInfoV1 originalInfo{}, authoredInfo{};
    std::array<MmsEnvironmentMotionSampleV1, Times.size()> originalSamples{};
    HWND window = nullptr;
    HMODULE module = nullptr;
    unsigned opened = 0, saved = 0, writes = 0;

    const MmsEvaluationApiV1_21& Read() const { return curves.base.base.base.base; }
    const MmsEvaluationApiV1_22& Range() const { return curves.base.base.base; }
    void Log(const char* text) const { host->log(host->context, 1, {text, std::strlen(text)}); }
    MmsResult Fail(const char* text, MmsResult status = MMS_E_FAILED) const {
        char line[250];
        std::snprintf(line, sizeof(line), "%s (status %d)", text, int(status));
        Log(line);
        return MMS_E_FAILED;
    }
    MmsResult Capture(Lease& lease) const {
        const MmsEvaluationSceneQueryV1 request{Header<MmsEvaluationSceneQueryV1>(), 0, 0, 0};
        return Read().createEnvironmentMotionSource(scene.context, &request, &lease.handle);
    }
    MmsResult Describe(const Lease& lease, uint32_t track, MmsEnvironmentTailInfoV1& info) const {
        return curves.describeEnvironmentTail(scene.context, lease.handle, track, &info);
    }
    MmsResult Apply(const Lease& lease, const MmsEnvironmentTailEditV1& request) const {
        return curves.replaceEnvironmentTailCurves(scene.context, lease.handle, &request);
    }
    MmsResult Sample(const Lease& lease, MmsTime time, MmsEnvironmentMotionSampleV1& out) const {
        return Read().sampleEnvironmentMotion(scene.context, lease.handle, time, 0, &out);
    }
    MmsResult ReadKeys(const Lease& lease, Keys& keys, MmsEnvironmentMotionInfoV1& info) const {
        if (const auto status = Read().describeEnvironmentMotion(scene.context, lease.handle, &info)) return status;
        for (uint32_t track = 0; track < keys.size(); ++track) {
            if (info.keyCounts[track] > 16) return Fail("tail fixture has extra registrations");
            auto& rows = keys[track];
            rows.resize(info.keyCounts[track]);
            if (const auto status = Read().readEnvironmentMotionKeys(scene.context, lease.handle, track, 0,
                    uint32_t(rows.size()), rows.data())) return status;
        }
        return MMS_OK;
    }
};

MmsEnvironmentCurvePointV1 Point(int frame, double value, uint32_t interpolation) {
    return {Header<MmsEnvironmentCurvePointV1>(), frame, interpolation, value, 0, 0, 1. / 3, 1. / 3};
}

struct Input {
    explicit Input(uint32_t track) : track(track) {
        constexpr std::array<std::array<double, 6>, 3> first{{
            {-1, -1, 2, .375, .25, .75}, {2, .625}, {8, -.25, -1, 0, 12, 1},
        }};
        constexpr std::array<std::array<double, 6>, 3> last{{
            {20, -1, -2, .875, .25, .75}, {2, .875}, {48, .25, -1, 0, 60, 1},
        }};
        for (uint32_t i = 0; i < Width(); ++i) {
            const bool discrete = (track == MMS_ENVIRONMENT_SHADOW && i == 0) ||
                (track == MMS_ENVIRONMENT_GRAVITY && i >= 4);
            const bool stepped = discrete || (track == MMS_ENVIRONMENT_LIGHT && i == 3);
            const auto interpolation = stepped ? MMS_ENVIRONMENT_CURVE_STEP : MMS_ENVIRONMENT_CURVE_LINEAR;
            auto& lane = points[i];
            lane.push_back(Point(-4, first[track][i], interpolation));
            if (track == MMS_ENVIRONMENT_LIGHT && i == 0) lane.push_back(Point(-2, 12, interpolation));
            if (track == MMS_ENVIRONMENT_LIGHT && i == 3) lane.push_back(Point(-2, .625, interpolation));
            if (track == MMS_ENVIRONMENT_SHADOW && i == 0) lane.push_back(Point(-2, 1, interpolation));
            if (track == MMS_ENVIRONMENT_GRAVITY && i == 0) lane.push_back(Point(-2, 34, interpolation));
            if (track == MMS_ENVIRONMENT_GRAVITY && i == 4) lane.push_back(Point(-2, 31, interpolation));
            if (track == MMS_ENVIRONMENT_GRAVITY && i == 5) lane.push_back(Point(-2, 0, interpolation));
            lane.push_back(Point(0, last[track][i], interpolation));
            lanes[i] = {Header<MmsEnvironmentCurveLaneV1>(), i, 0, Span(lane.data(), lane.size())};
        }
    }
    Input(const Input&) = delete;
    Input& operator=(const Input&) = delete;
    uint32_t Width() const { return track == MMS_ENVIRONMENT_SHADOW ? 2 : 6; }
    MmsEnvironmentTailEditV1 Request(uint32_t mode = MMS_ENVIRONMENT_CURVE_AUTHORED) const {
        const auto span = mode == MMS_ENVIRONMENT_CURVE_AUTHORED ? Span(lanes.data(), Width()) :
            Span<MmsEnvironmentCurveLaneV1>(nullptr, 0);
        return {Header<MmsEnvironmentTailEditV1>(), track, mode, span};
    }
    uint32_t track;
    std::array<std::vector<MmsEnvironmentCurvePointV1>, 6> points;
    std::array<MmsEnvironmentCurveLaneV1, 6> lanes{};
};

bool Near(float a, float b) { return std::abs(a - b) <= .00002f; }

MmsEnvironmentMotionSampleV1 ExpectedSample(const Probe& p, unsigned state, size_t index) {
    auto expected = p.originalSamples[index];
    if (index < 5 || index >= 10) return expected;
    const auto selected = index - 5;
    constexpr std::array<float, 5> light{5.5f, 12, 12, 16, 20};
    constexpr std::array<float, 5> shadow{.6875f, .75f, .75f, .8125f, .875f};
    constexpr std::array<float, 5> gravity{21, 34, 34, 41, 48};
    if (state >= 1) {
        expected.light.direction[0] = light[selected];
        expected.light.color[0] = selected < 2 ? .375f : .625f;
    }
    if (state >= 2) {
        expected.shadow.distance = state >= 4 ? .625f : shadow[selected];
        expected.shadow.mode = state >= 4 || selected < 2 ? 2u : 1u;
    }
    if (state >= 3 && state < 5) {
        expected.gravity.acceleration = gravity[selected];
        expected.gravity.noise = selected < 2 ? 12 : 31;
        expected.gravity.noiseEnabled = selected < 2 ? 1u : 0u;
    }
    return expected;
}

MmsResult CheckSamples(const Probe& p, const Lease& source, unsigned state) {
    for (size_t i = 0; i < Times.size(); ++i) {
        MmsEnvironmentMotionSampleV1 sample{};
        if (const auto status = p.Sample(source, Times[i], sample)) return status;
        const auto expected = ExpectedSample(p, state, i);
        if (Near(sample.light.direction[0], expected.light.direction[0]) && Near(sample.light.color[0], expected.light.color[0]) &&
            sample.shadow.mode == expected.shadow.mode &&
            Near(sample.shadow.distance, expected.shadow.distance) && Near(sample.gravity.acceleration, expected.gravity.acceleration) &&
            sample.gravity.noise == expected.gravity.noise && sample.gravity.noiseEnabled == expected.gravity.noiseEnabled) continue;
        char message[230];
        std::snprintf(message, sizeof(message), "environment tail state %u sample %lld/%llu: light=%g/%g shadow=%u/%g gravity=%g/%d/%u",
            state, static_cast<long long>(Times[i].numerator), static_cast<unsigned long long>(Times[i].denominator),
            double(sample.light.direction[0]), double(sample.light.color[0]), sample.shadow.mode, double(sample.shadow.distance),
            double(sample.gravity.acceleration), sample.gravity.noise, sample.gravity.noiseEnabled);
        return p.Fail(message);
    }
    return MMS_OK;
}

bool TailMatches(const MmsEnvironmentTailInfoV1& info, uint32_t track, uint32_t mode, int32_t first) {
    return info.h.size == sizeof(info) && info.h.major == 1 && !info.h.minor && !info.reserved &&
        info.track == track && info.mode == mode && info.firstFrame == first;
}

MmsResult CheckState(const Probe& p, const Lease& source, unsigned state, MmsEnvironmentMotionInfoV1& info) {
    Keys keys;
    if (const auto status = p.ReadKeys(source, keys, info)) return status;
    constexpr std::array sizes{sizeof(MmsEnvironmentLightV1), sizeof(MmsEnvironmentShadowV1), sizeof(MmsEnvironmentGravityV1)};
    for (uint32_t track = 0; track < keys.size(); ++track) {
        MmsEnvironmentTailInfoV1 tail{};
        if (const auto status = p.Describe(source, track, tail)) return status;
        uint32_t mode = state > track ? MMS_ENVIRONMENT_CURVE_AUTHORED : MMS_ENVIRONMENT_CURVE_LEGACY;
        if (state >= 4 && track == MMS_ENVIRONMENT_SHADOW) mode = MMS_ENVIRONMENT_CURVE_NATIVE;
        if (state >= 5 && track == MMS_ENVIRONMENT_GRAVITY) mode = MMS_ENVIRONMENT_CURVE_LEGACY;
        if (!TailMatches(tail, track, mode, -4)) return p.Fail("tail describe did not return the expected mode and last registration", int32_t(track));
        if (keys[track].size() != p.originalKeys[track].size()) return p.Fail("writing a tail changed registered key count");
        for (size_t i = 0; i < keys[track].size(); ++i) {
            const auto& a = keys[track][i];
            const auto& b = p.originalKeys[track][i];
            if (a.frame != b.frame || a.flags != b.flags || std::memcmp(&a.value, &b.value, sizes[track]))
                return p.Fail("writing a tail changed registered values, selection or other curve flags");
        }
    }
    return CheckSamples(p, source, state);
}

MmsResult CheckFrozen(const Probe& p) {
    MmsEnvironmentMotionInfoV1 info{};
    if (CheckState(p, p.original, 0, info) != MMS_OK || info.captureId != p.originalInfo.captureId ||
        info.sceneRevision != p.originalInfo.sceneRevision) return p.Fail("original frozen tail data changed");
    if (p.authored.handle && (CheckState(p, p.authored, 3, info) != MMS_OK || info.captureId != p.authoredInfo.captureId ||
        info.sceneRevision != p.authoredInfo.sceneRevision)) return p.Fail("authored frozen tail data changed");
    return MMS_OK;
}

MmsResult Prepare(Probe& p) {
    if (p.opened != 1) return MMS_E_NOT_READY;
    if (const auto status = p.Capture(p.original)) return status;
    if (const auto status = p.ReadKeys(p.original, p.originalKeys, p.originalInfo)) return status;
    for (size_t i = 0; i < Times.size(); ++i) {
        if (const auto status = p.Sample(p.original, Times[i], p.originalSamples[i])) return status;
    }
    if (p.originalSamples[1].light.direction[0] != 12 || p.originalSamples[2].shadow.mode != 1 ||
        p.originalSamples[3].shadow.mode != 0 || p.originalSamples[10].light.direction[0] != 1 ||
        p.originalSamples[11].light.direction[0] != 7.75f)
        return p.Fail("fixture did not expose the expected legacy tail and independent signed/positive authors");
    return CheckFrozen(p);
}

MmsResult Reject(Probe& p) {
    Input input{MMS_ENVIRONMENT_GRAVITY};
    auto request = input.Request();
    auto& cut = input.points[5][1];
    cut.frame = -5;
    if (const auto status = p.Apply(p.original, request); status != MMS_E_ARGUMENT)
        return p.Fail("out-of-order final lane did not reject the whole tail", status);
    cut.frame = -2;
    input.points[5].back().frame = -1;
    if (const auto status = p.Apply(p.original, request); status != MMS_E_ARGUMENT)
        return p.Fail("final lane that did not reach zero was accepted", status);
    input.points[5].back().frame = 0;
    request.mode = MMS_ENVIRONMENT_CURVE_NATIVE;
    if (const auto status = p.Apply(p.original, request); status != MMS_E_ARGUMENT)
        return p.Fail("Native accepted authored lanes", status);
    request.mode = MMS_ENVIRONMENT_CURVE_AUTHORED;
    MmsEnvironmentTailInfoV1 snapshot{}, bad{}, before{};
    std::memset(&bad, 0x45, sizeof(bad));
    before = bad;
    MmsResult described = MMS_E_FAILED, workerWrite = MMS_OK;
    std::thread worker([&] {
        described = p.Describe(p.original, MMS_ENVIRONMENT_GRAVITY, snapshot);
        workerWrite = p.Apply(p.original, request);
    });
    worker.join();
    if (described != MMS_OK || !TailMatches(snapshot, MMS_ENVIRONMENT_GRAVITY, MMS_ENVIRONMENT_CURVE_LEGACY, -4) ||
        workerWrite != MMS_E_THREAD || p.Describe(p.original, 3, bad) != MMS_E_ARGUMENT || std::memcmp(&bad, &before, sizeof(bad)))
        return p.Fail("tail read/worker boundary or invalid output canary failed");
    Lease fresh{p.scene};
    MmsEnvironmentMotionInfoV1 info{};
    if (p.Capture(fresh) != MMS_OK || CheckState(p, fresh, 0, info) != MMS_OK ||
        info.sceneRevision != p.originalInfo.sceneRevision) return p.Fail("invalid tail request changed scene data or revision");
    p.Log("environment tail 1.25 rejected atomic late lanes and worker write while allowing frozen worker description");
    return MMS_OK;
}

MmsResult Write(Probe& p, unsigned state) {
    if (state != p.writes + 1) return p.Fail("tail edit steps must execute in order");
    const uint32_t track = state <= 3 ? state - 1 : state == 4 ? MMS_ENVIRONMENT_SHADOW : MMS_ENVIRONMENT_GRAVITY;
    const auto mode = state <= 3 ? MMS_ENVIRONMENT_CURVE_AUTHORED : state == 4 ?
        MMS_ENVIRONMENT_CURVE_NATIVE : MMS_ENVIRONMENT_CURVE_LEGACY;
    const Input input{track};
    const auto request = input.Request(mode);
    const auto& source = state <= 3 ? p.original : p.authored;
    if (const auto status = p.Apply(source, request)) return status;
    Lease fresh{p.scene}, replay{p.scene};
    MmsEnvironmentMotionInfoV1 current{}, noOp{};
    if (p.Capture(fresh) != MMS_OK || CheckState(p, fresh, state, current) != MMS_OK || CheckFrozen(p) != MMS_OK)
        return p.Fail("tail write did not produce the requested mode, sampled interval or frozen isolation");
    if (const auto stale = p.Apply(source, request); stale != MMS_E_STALE)
        return p.Fail("same track accepted its previous tail source", stale);
    if (p.Apply(fresh, request) != MMS_OK || p.Capture(replay) != MMS_OK || CheckState(p, replay, state, noOp) != MMS_OK ||
        noOp.sceneRevision != current.sceneRevision) return p.Fail("equivalent tail write created a revision");
    ++p.writes;
    if (state == 3) {
        if (p.Capture(p.authored) != MMS_OK || CheckState(p, p.authored, 3, p.authoredInfo) != MMS_OK)
            return p.Fail("could not freeze all authored tails");
        p.Log("environment tail 1.25 authored light shadow and gravity with exact hidden and zero boundaries");
    } else if (state == 5) {
        p.Log("environment tail 1.25 switched shadow to Native and gravity to Legacy without changing registrations");
    }
    return MMS_OK;
}

MmsResult Verify(Probe& p, unsigned state, bool reopened) {
    if (reopened && (p.opened != (state == 3 ? 2u : 3u) || p.saved < 2)) return MMS_E_NOT_READY;
    Lease fresh{p.scene};
    if (const auto status = p.Capture(fresh)) return status;
    MmsEnvironmentMotionInfoV1 info{};
    if (CheckState(p, fresh, state, info) != MMS_OK || CheckFrozen(p) != MMS_OK)
        return p.Fail("ordinary Undo, Redo or Open did not restore expected tail modes and samples");
    if (reopened) {
        const Input light{MMS_ENVIRONMENT_LIGHT};
        if (info.sceneGeneration == p.authoredInfo.sceneGeneration || p.Apply(p.authored, light.Request()) != MMS_E_STALE)
            return p.Fail("previous project generation allowed an identical tail write");
        p.Log(state == 3 ? "environment tail 1.25 ordinary PMM reopen restored all authored tails and rejected the prior source generation" :
            "environment tail 1.25 ordinary PMM reopen restored mixed authored, native and legacy tail modes");
    } else if (!state) {
        p.Log("environment tail 1.25 ordinary Undo restored original trajectories and five history states");
    } else if (state == 5) {
        p.Log("environment tail 1.25 ordinary Redo restored mixed tails and earlier curves");
    }
    return MMS_OK;
}

MmsResult InsertLaterKey(Probe& p) {
    MmsEnvironmentMotionKeyV1 key{Header<MmsEnvironmentMotionKeyV1>(), -1, 0, {}};
    key.value.light = {{30, -1, -2}, {.5f, .25f, .75f}};
    const MmsEnvironmentMotionReplaceV1 request{Header<MmsEnvironmentMotionReplaceV1>(), -1, -1,
        MMS_ENVIRONMENT_LIGHT, 0, Span(&key, 1)};
    if (const auto status = p.Range().replaceEnvironmentMotionRange(p.scene.context, p.authored.handle, &request)) return status;
    Lease fresh{p.scene};
    MmsEnvironmentTailInfoV1 light{}, shadow{};
    MmsEnvironmentMotionSampleV1 sample{};
    if (p.Capture(fresh) != MMS_OK || p.Describe(fresh, MMS_ENVIRONMENT_LIGHT, light) != MMS_OK ||
        !TailMatches(light, MMS_ENVIRONMENT_LIGHT, MMS_ENVIRONMENT_CURVE_LEGACY, -1) ||
        p.Describe(fresh, MMS_ENVIRONMENT_SHADOW, shadow) != MMS_OK ||
        !TailMatches(shadow, MMS_ENVIRONMENT_SHADOW, MMS_ENVIRONMENT_CURVE_AUTHORED, -4) ||
        p.Sample(fresh, {-2, 30}, sample) != MMS_OK || !Near(sample.light.direction[0], 19.666667f) ||
        sample.shadow.mode != 1 || !Near(sample.shadow.distance, .75f) || CheckFrozen(p) != MMS_OK)
        return p.Fail("later negative key did not suspend only its track's older authored tail");
    p.Log("environment tail 1.25 later negative key suspended its track's tail without changing other authors");
    return MMS_OK;
}

MmsResult VerifyCorrupt(Probe& p) {
    if (p.opened != 4) return MMS_E_NOT_READY;
    Lease fresh{p.scene};
    if (const auto status = p.Capture(fresh)) return status;
    MmsEnvironmentMotionInfoV1 info{};
    if (CheckState(p, fresh, 0, info) != MMS_OK || CheckFrozen(p) != MMS_OK)
        return p.Fail("invalid optional tail record affected other registered keys or attached curves");
    p.Log("environment tail 1.25 rejected corrupt optional binding while retaining all original keys and earlier curves");
    return MMS_OK;
}

MmsResult VerifyNoKey(Probe& p) {
    if (p.opened != 5) return MMS_E_NOT_READY;
    Lease before{p.scene};
    if (const auto status = p.Capture(before)) return status;
    const MmsEnvironmentMotionReplaceV1 erase{Header<MmsEnvironmentMotionReplaceV1>(), -20, -4,
        MMS_ENVIRONMENT_LIGHT, 0, Span<MmsEnvironmentMotionKeyV1>(nullptr, 0)};
    if (const auto status = p.Range().replaceEnvironmentMotionRange(p.scene.context, before.handle, &erase)) return status;
    Lease after{p.scene};
    MmsEnvironmentTailInfoV1 info{};
    const Input light{MMS_ENVIRONMENT_LIGHT};
    if (p.Capture(after) != MMS_OK || p.Describe(after, MMS_ENVIRONMENT_LIGHT, info) != MMS_OK ||
        !TailMatches(info, MMS_ENVIRONMENT_LIGHT, MMS_ENVIRONMENT_CURVE_LEGACY, 0) ||
        p.Apply(after, light.Request(MMS_ENVIRONMENT_CURVE_NATIVE)) != MMS_E_NOT_FOUND ||
        p.Apply(after, light.Request()) != MMS_E_NOT_FOUND || CheckFrozen(p) != MMS_OK)
        return p.Fail("empty signed track described or accepted an invalid tail");
    p.Log("environment tail 1.25 empty signed light had no anchor and rejected Native and Authored requests");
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
        case 3: case 4: case 5: case 6: case 7: return Write(p, unsigned(stage - 2));
        case 8: return InsertLaterKey(p);
        case 10: case 11: case 12: case 13: case 14: case 15: return Verify(p, unsigned(stage - 10), false);
        case 16: return Verify(p, 3, true);
        case 17: return Verify(p, 5, true);
        case 18: return VerifyCorrupt(p);
        case 20: case 21: case 22: case 23: return p.saved < stage - 19 ? MMS_E_NOT_READY : MMS_OK;
        case 30: return VerifyNoKey(p);
        default: return MMS_E_ARGUMENT;
        }
    } catch (...) { return p.Fail("1.25 environment tail probe threw an exception"); }
}

MmsResult MMS_CALL Create(const MmsHostV1* host, const MmsCreateInfoV1*, void** out) {
    *out = new (std::nothrow) Probe(host);
    return *out ? MMS_OK : MMS_E_MEMORY;
}

MmsResult MMS_CALL Start(void* state) {
    static_assert(sizeof(MmsEvaluationApiV1_25) == 608);
    static_assert(offsetof(MmsEvaluationApiV1_25, describeEnvironmentTail) == sizeof(MmsEvaluationApiV1_24));
    static_assert(sizeof(MmsEnvironmentTailInfoV1) == 24 && sizeof(MmsEnvironmentTailEditV1) == 40);
    auto& p = *static_cast<Probe*>(state);
    const auto query = [&](uint32_t minor, uint32_t bytes, void* out) {
        return p.host->queryService(p.host->context, Service, 1, minor, bytes, out);
    };
    struct Previous { MmsEvaluationApiV1_24 api; uint64_t guard = Canary; } previous;
    if (query(24, sizeof(previous.api), &previous) != MMS_OK || previous.guard != Canary)
        return p.Fail("environment 1.24 negotiation did not preserve the prefix canary");
    std::array<unsigned char, sizeof(previous)> before{};
    std::memcpy(before.data(), &previous, sizeof(previous));
    if (query(25, sizeof(previous.api), &previous) != MMS_E_ARGUMENT ||
        std::memcmp(before.data(), &previous, sizeof(previous)) || query(4, sizeof(p.scene), &p.scene) != MMS_OK ||
        query(25, sizeof(p.curves), &p.curves) != MMS_OK || !p.curves.describeEnvironmentTail ||
        !p.curves.replaceEnvironmentTailCurves || !p.scene.release || !p.Range().replaceEnvironmentMotionRange ||
        !p.Read().createEnvironmentMotionSource || !p.Read().describeEnvironmentMotion || !p.Read().readEnvironmentMotionKeys ||
        !p.Read().sampleEnvironmentMotion) return p.Fail("environment 1.25 sized negotiation failed");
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
    const auto original = p.original.Close(), authored = p.authored.Close();
    if (!original && !authored) p.Log("environment tail 1.25 frozen sources released on normal stop");
    return original ? original : authored;
}

void MMS_CALL Destroy(void* state) { delete static_cast<Probe*>(state); }
}

extern "C" MmsResult MMS_CALL MMSPluginGetApi(uint32_t major, uint32_t minor, uint32_t bytes, MmsPluginApiV1* out) {
    if (major != 1 || minor) return MMS_E_VERSION;
    if (!out || bytes < sizeof(*out)) return MMS_E_ARGUMENT;
    *out = {Header<MmsPluginApiV1>(), Create, Start, Event, Stop, Destroy};
    return MMS_OK;
}
