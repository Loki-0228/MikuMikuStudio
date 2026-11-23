#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <mms/evaluation.h>
#include <algorithm>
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
constexpr wchar_t WindowClass[] = L"MMSPositiveEnvironmentCurveWriteProbe";
constexpr UINT Inspect = WM_APP + 0x6e;
constexpr MmsString Service{"mms.scene.evaluate", 18};
constexpr uint64_t Canary = UINT64_C(0x213728c0b7cbd4fa);
constexpr int64_t Large = INT64_C(1) << 56;
constexpr std::array<int32_t, 5> Mirrors{0, 2, 4, 6, 10};
constexpr std::array<MmsTime, 12> Times{{
    {-14, 30}, {-8, 30}, {-7 * Large - 1, 30 * Large}, {-7, 30}, {-2, 30},
    {0, 1}, {1, 30}, {3, 30}, {4 * Large - 1, 30 * Large}, {4, 30}, {6, 30}, {10, 30},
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
    MmsEvaluationApiV1_24 curves;
    Lease original, authored;
    MmsEnvironmentMotionInfoV1 originalInfo{}, authoredInfo{};
    Keys originalKeys;
    std::array<MmsEnvironmentMotionSampleV1, Times.size()> originalSamples{};
    HWND window = nullptr;
    HMODULE module = nullptr;
    unsigned opened = 0, saved = 0, writes = 0;

    const MmsEvaluationApiV1_21& Read() const { return curves.base.base.base; }
    void Log(const char* text) const { host->log(host->context, 1, {text, std::strlen(text)}); }
    MmsResult Fail(const char* text, MmsResult status = MMS_E_FAILED) const {
        char line[248];
        std::snprintf(line, sizeof(line), "%s (status %d)", text, int(status));
        Log(line);
        return MMS_E_FAILED;
    }
    MmsResult Capture(Lease& lease) const {
        const MmsEvaluationSceneQueryV1 request{Header<MmsEvaluationSceneQueryV1>(), 0, 0, 0};
        return Read().createEnvironmentMotionSource(scene.context, &request, &lease.handle);
    }
    MmsResult Apply(const Lease& lease, const MmsPositiveEnvironmentCurvesV1& request) const {
        return curves.replacePositiveEnvironmentCurves(scene.context, lease.handle, &request);
    }
    MmsResult Sample(const Lease& lease, MmsTime time, MmsEnvironmentMotionSampleV1& out) const {
        return Read().sampleEnvironmentMotion(scene.context, lease.handle, time, 0, &out);
    }
    MmsResult KeysAt(const Lease& lease, Keys& keys, MmsEnvironmentMotionInfoV1& info) const {
        if (const auto status = Read().describeEnvironmentMotion(scene.context, lease.handle, &info)) return status;
        for (uint32_t track = 0; track < keys.size(); ++track) {
            if (info.keyCounts[track] > 16) return Fail("positive curve fixture has extra registrations");
            auto& rows = keys[track];
            rows.resize(info.keyCounts[track]);
            if (const auto status = Read().readEnvironmentMotionKeys(scene.context, lease.handle, track, 0,
                    uint32_t(rows.size()), rows.data())) return status;
        }
        return MMS_OK;
    }
};

MmsEnvironmentCurvePointV1 Point(int frame, double value, uint32_t interpolation = MMS_ENVIRONMENT_CURVE_LINEAR) {
    return {Header<MmsEnvironmentCurvePointV1>(), frame, interpolation, value, 0, 0, 1. / 3, 1. / 3};
}

struct Input {
    explicit Input(uint32_t track) : track(track) {
        constexpr auto Step = MMS_ENVIRONMENT_CURVE_STEP;
        constexpr auto Bezier = MMS_ENVIRONMENT_CURVE_BEZIER;
        if (track == MMS_ENVIRONMENT_LIGHT) {
            points[0] = {Point(0, 4), Point(4, 16, Bezier), Point(10, 8)};
            points[0].front().outSlope = 3;
            points[1] = {Point(0, -1)};
            points[2] = {Point(0, -2)};
            points[3] = {Point(0, .5), Point(2, .75), Point(10, .25)};
            points[4] = {Point(0, .25)};
            points[5] = {Point(0, .75), Point(6, .75)};
        } else if (track == MMS_ENVIRONMENT_SHADOW) {
            points[0] = {Point(0, 0, Step), Point(4, 2, Step), Point(10, 1, Step)};
            points[1] = {Point(0, .5), Point(2, .75), Point(6, .25), Point(10, .125)};
        } else {
            points[0] = {Point(0, 16), Point(2, 24, Bezier), Point(10, 8)};
            points[0].front().outSlope = 12;
            points[1] = {Point(0, .5)};
            points[2] = {Point(0, -1)};
            points[3] = {Point(0, 0)};
            points[4] = {Point(0, 10, Step), Point(4, 31, Step), Point(10, 14, Step)};
            points[5] = {Point(0, 0, Step), Point(6, 1, Step)};
        }
        for (uint32_t i = 0; i < Width(); ++i)
            lanes[i] = {Header<MmsEnvironmentCurveLaneV1>(), i, 0, Span(points[i].data(), points[i].size())};
    }
    Input(const Input&) = delete;
    Input& operator=(const Input&) = delete;
    uint32_t Width() const { return track == MMS_ENVIRONMENT_SHADOW ? 2 : 6; }
    MmsPositiveEnvironmentCurvesV1 Request() const {
        return {Header<MmsPositiveEnvironmentCurvesV1>(), track, 0, Span(lanes.data(), Width())};
    }
    uint32_t track;
    std::array<std::vector<MmsEnvironmentCurvePointV1>, 6> points;
    std::array<MmsEnvironmentCurveLaneV1, 6> lanes{};
};

MmsPositiveEnvironmentCurvesV1 Remove(uint32_t track) {
    return {Header<MmsPositiveEnvironmentCurvesV1>(), track, MMS_ENVIRONMENT_CURVE_REMOVE,
            Span<MmsEnvironmentCurveLaneV1>(nullptr, 0)};
}

bool Near(float a, float b) { return std::abs(a - b) <= .00002f; }
bool Equal(const MmsEnvironmentLightV1& lhs, const MmsEnvironmentLightV1& rhs) {
    const auto close = [](float a, float b) { return Near(a, b); };
    return std::equal(lhs.direction, lhs.direction + 3, rhs.direction, close) &&
           std::equal(lhs.color, lhs.color + 3, rhs.color, close);
}
bool Equal(const MmsEnvironmentShadowV1& lhs, const MmsEnvironmentShadowV1& rhs) {
    return lhs.mode == rhs.mode && Near(lhs.distance, rhs.distance);
}
bool Equal(const MmsEnvironmentGravityV1& lhs, const MmsEnvironmentGravityV1& rhs) {
    return Near(lhs.acceleration, rhs.acceleration) && lhs.noise == rhs.noise && lhs.noiseEnabled == rhs.noiseEnabled &&
           std::equal(lhs.direction, lhs.direction + 3, rhs.direction, [](float a, float b) { return Near(a, b); });
}

MmsEnvironmentLightV1 Light(float x, float r) { return {{x, -1, -2}, {r, .25f, .75f}}; }
MmsEnvironmentGravityV1 Gravity(float strength, int32_t noise, uint32_t enabled) {
    return {{.5f, -1, 0}, strength, noise, enabled};
}

MmsEnvironmentMotionSampleV1 ExpectedSample(const Probe& p, unsigned state, size_t index) {
    auto expected = p.originalSamples[index];
    if (index < 4) return expected; // Signed native and authored intervals do not use the new zero.
    if (index == 4) {
        if (state >= 1) expected.light.direction[0] = 1.5f;
        if (state >= 2) expected.shadow.distance = .5625f;
        if (state >= 3) {
            expected.gravity.acceleration = 12;
            expected.gravity.direction[0] = .125f;
        }
        return expected;
    }
    const auto at = index - 5;
    constexpr std::array<float, 7> curveX{4, 7.5625f, 14.6875f, 16, 16, 13.333333f, 8};
    constexpr std::array<float, 7> mirrorX{4, 7.75f, 13.75f, 16, 16, 13.333333f, 8};
    constexpr std::array<float, 7> red{.5f, .625f, .6875f, .625f, .625f, .5f, .25f};
    constexpr std::array<MmsEnvironmentShadowV1, 7> curveShadow{{
        {.5f, 0}, {.625f, 0}, {.625f, 0}, {.5f, 0}, {.5f, 2}, {.25f, 2}, {.125f, 1},
    }};
    constexpr std::array<MmsEnvironmentShadowV1, 7> mirrorShadow{{
        {.5f, 0}, {.5f, 0}, {.75f, 0}, {.75f, 0}, {.5f, 2}, {.25f, 2}, {.125f, 1},
    }};
    constexpr std::array<float, 7> curveStrength{16, 23, 22, 20, 20, 16, 8};
    constexpr std::array<float, 7> mirrorStrength{16, 20, 22, 20, 20, 16, 8};
    constexpr std::array<int32_t, 7> curveNoise{10, 10, 10, 10, 31, 31, 14};
    constexpr std::array<int32_t, 7> mirrorNoise{10, 10, 20, 30, 31, 31, 14};
    if (state >= 1) expected.light = Light((state >= 4 ? mirrorX : curveX)[at], red[at]);
    if (state >= 2) expected.shadow = (state >= 5 ? mirrorShadow : curveShadow)[at];
    if (state >= 3) expected.gravity = Gravity((state >= 6 ? mirrorStrength : curveStrength)[at],
        (state >= 6 ? mirrorNoise : curveNoise)[at], at >= 5 ? 1u : 0u);
    return expected;
}

MmsResult CheckSamples(const Probe& p, const Lease& source, unsigned state) {
    for (size_t i = 0; i < Times.size(); ++i) {
        MmsEnvironmentMotionSampleV1 actual{};
        if (const auto status = p.Sample(source, Times[i], actual)) return status;
        const auto expected = ExpectedSample(p, state, i);
        if (Equal(actual.light, expected.light) && Equal(actual.shadow, expected.shadow) &&
            Equal(actual.gravity, expected.gravity)) continue;
        char message[220];
        std::snprintf(message, sizeof(message), "positive environment state %u sample %lld/%llu: light=%g/%g shadow=%u/%g gravity=%g/%d/%u",
            state, static_cast<long long>(Times[i].numerator), static_cast<unsigned long long>(Times[i].denominator),
            double(actual.light.direction[0]), double(actual.light.color[0]), actual.shadow.mode, double(actual.shadow.distance),
            double(actual.gravity.acceleration), actual.gravity.noise, actual.gravity.noiseEnabled);
        return p.Fail(message);
    }
    return MMS_OK;
}

bool SameKey(uint32_t track, const MmsEnvironmentMotionKeyV1& row, const MmsEnvironmentMotionKeyV1& expected) {
    constexpr std::array sizes{sizeof(MmsEnvironmentLightV1), sizeof(MmsEnvironmentShadowV1), sizeof(MmsEnvironmentGravityV1)};
    return row.frame == expected.frame && row.flags == expected.flags && row.h.size == sizeof(row) && row.h.major == 1 &&
           !row.h.minor && !std::memcmp(&row.value, &expected.value, sizes[track]);
}

bool IsMirror(uint32_t track, const MmsEnvironmentMotionKeyV1& row, size_t i, bool authored) {
    constexpr std::array<float, 5> xs{4, 11.5f, 16, 13.333333f, 8}, red{.5f, .75f, .625f, .5f, .25f};
    constexpr std::array<MmsEnvironmentShadowV1, 5> shadows{{{.5f, 0}, {.75f, 0}, {.5f, 2}, {.25f, 2}, {.125f, 1}}};
    constexpr std::array<float, 5> strength{16, 24, 20, 16, 8};
    constexpr std::array<int32_t, 5> noise{10, 10, 31, 31, 14};
    uint32_t flags = authored ? MMS_ENVIRONMENT_KEY_AUTHORED : 0;
    if (Mirrors[i] == 10) flags |= MMS_MOTION_KEY_SELECTED;
    if (row.frame != Mirrors[i] || row.flags != flags || row.h.size != sizeof(row) || row.h.major != 1 || row.h.minor)
        return false;
    if (track == MMS_ENVIRONMENT_LIGHT) return Equal(row.value.light, Light(xs[i], red[i]));
    if (track == MMS_ENVIRONMENT_SHADOW) return Equal(row.value.shadow, shadows[i]);
    return Equal(row.value.gravity, Gravity(strength[i], noise[i], i >= 3 ? 1u : 0u));
}

MmsResult CheckState(const Probe& p, const Lease& source, unsigned state, MmsEnvironmentMotionInfoV1& info) {
    Keys rows;
    if (const auto status = p.KeysAt(source, rows, info)) return status;
    if (info.authoredTracks != 7 || !info.captureId || !info.retainedBytes)
        return p.Fail("positive edit discarded the signed author flags");
    for (uint32_t track = 0; track < rows.size(); ++track) {
        const size_t signedCount = track == MMS_ENVIRONMENT_LIGHT ? 4 : 3;
        const bool changed = state > track;
        if (rows[track].size() != (changed ? signedCount + Mirrors.size() : p.originalKeys[track].size()))
            return p.Fail("positive author did not mirror its union of frames", int32_t(track));
        const auto unchanged = changed ? signedCount : rows[track].size();
        for (size_t i = 0; i < unchanged; ++i) {
            if (!SameKey(track, rows[track][i], p.originalKeys[track][i]))
                return p.Fail("positive author modified an unrelated or strictly signed registration", int32_t(track));
        }
        if (changed) {
            const bool authored = state < (4 + track);
            for (size_t i = 0; i < Mirrors.size(); ++i) {
                if (!IsMirror(track, rows[track][signedCount + i], i, authored))
                    return p.Fail("mirrored registration, flag or selection mismatch", Mirrors[i]);
            }
        }
    }
    return CheckSamples(p, source, state);
}

MmsResult CheckFrozen(const Probe& p) {
    MmsEnvironmentMotionInfoV1 original{}, authored{};
    if (CheckState(p, p.original, 0, original) != MMS_OK || original.captureId != p.originalInfo.captureId ||
        original.sceneRevision != p.originalInfo.sceneRevision)
        return p.Fail("original frozen data changed after positive edit or reload");
    if (p.authored.handle && (CheckState(p, p.authored, 3, authored) != MMS_OK || authored.captureId != p.authoredInfo.captureId ||
        authored.sceneRevision != p.authoredInfo.sceneRevision)) return p.Fail("authored frozen data changed after removal or reload");
    return MMS_OK;
}

MmsResult Prepare(Probe& p) {
    if (p.opened != 1) return MMS_E_NOT_READY;
    if (const auto status = p.Capture(p.original)) return status;
    if (const auto status = p.KeysAt(p.original, p.originalKeys, p.originalInfo)) return status;
    for (size_t i = 0; i < Times.size(); ++i) {
        if (const auto status = p.Sample(p.original, Times[i], p.originalSamples[i])) return status;
    }
    if (p.originalKeys[0].size() != 7 || p.originalKeys[1].size() != 6 || p.originalKeys[2].size() != 6 ||
        p.originalSamples[0].shadow.distance != .0625f || p.originalSamples[1].light.direction[0] != 12 ||
        p.originalSamples[2].shadow.mode != 1 || p.originalSamples[3].shadow.mode != 0 || p.originalSamples[3].gravity.noise != 42)
        return p.Fail("positive edit fixture did not expose the expected signed author metadata and samples");
    return CheckFrozen(p);
}

MmsResult Reject(Probe& p) {
    Input gravity{MMS_ENVIRONMENT_GRAVITY};
    auto request = gravity.Request();
    auto& last = gravity.points[5].back();
    last.value = 2;
    if (const auto status = p.Apply(p.original, request); status != MMS_E_ARGUMENT)
        return p.Fail("invalid late discrete lane", status);
    last.value = 1;
    auto& first = gravity.points[5].front();
    first.frame = 1;
    if (const auto status = p.Apply(p.original, request); status != MMS_E_ARGUMENT)
        return p.Fail("a nonnegative lane omitted its zero point", status);
    first.frame = 0;
    request.flags = MMS_ENVIRONMENT_CURVE_REMOVE;
    if (const auto status = p.Apply(p.original, request); status != MMS_E_ARGUMENT)
        return p.Fail("remove flag accepted supplied lanes", status);
    request.flags = 0;
    MmsResult worker = MMS_OK;
    std::thread thread([&] { worker = p.Apply(p.original, request); });
    thread.join();
    if (worker != MMS_E_THREAD) return p.Fail("worker attempted positive environment edit", worker);
    Lease fresh{p.scene};
    MmsEnvironmentMotionInfoV1 current{};
    if (p.Capture(fresh) != MMS_OK || CheckState(p, fresh, 0, current) != MMS_OK ||
        current.sceneRevision != p.originalInfo.sceneRevision)
        return p.Fail("invalid late lane or worker edit changed registrations or authoring");
    p.Log("positive environment 1.24 rejected invalid late lanes and worker calls without publishing history");
    return MMS_OK;
}

MmsResult Write(Probe& p, unsigned state) {
    if (state != p.writes + 1) return p.Fail("positive environment write states must execute in order");
    const bool remove = state > 3;
    const auto track = uint32_t(remove ? state - 4 : state - 1);
    Input input{track};
    const auto request = remove ? Remove(track) : input.Request();
    const auto& source = remove ? p.authored : p.original;
    if (const auto status = p.Apply(source, request)) return status;
    Lease fresh{p.scene}, replay{p.scene};
    MmsEnvironmentMotionInfoV1 current{}, after{};
    if (p.Capture(fresh) != MMS_OK || CheckState(p, fresh, state, current) != MMS_OK || CheckFrozen(p) != MMS_OK)
        return p.Fail("positive authoring or removal did not produce its expected registered and sampled state");
    if (const auto stale = p.Apply(source, request); stale != MMS_E_STALE)
        return p.Fail("target track accepted a pre-edit source", stale);
    if (p.Apply(fresh, request) != MMS_OK || p.Capture(replay) != MMS_OK || CheckState(p, replay, state, after) != MMS_OK ||
        after.sceneRevision != current.sceneRevision) return p.Fail("equivalent positive write/removal was not a no-op");
    ++p.writes;
    if (state == 3) {
        if (p.Capture(p.authored) != MMS_OK || CheckState(p, p.authored, 3, p.authoredInfo) != MMS_OK)
            return p.Fail("could not retain all three positive author tracks");
        p.Log("positive environment 1.24 authored all three tracks, mirrored sparse lanes and updated signed tails through zero");
    } else if (state == 6) {
        p.Log("positive environment 1.24 removed all three overrides while retaining mirrored registrations and signed authoring");
    }
    return MMS_OK;
}

MmsResult Verify(Probe& p, unsigned state, bool reopened) {
    if (reopened && (p.opened != (state == 3 ? 2u : 3u) || p.saved < 2)) return MMS_E_NOT_READY;
    Lease fresh{p.scene};
    if (const auto status = p.Capture(fresh)) return status;
    MmsEnvironmentMotionInfoV1 current{};
    if (CheckState(p, fresh, state, current) != MMS_OK || CheckFrozen(p) != MMS_OK)
        return p.Fail("ordinary Undo, Redo or Open did not restore the requested positive environment data");
    if (reopened) {
        Input gravity{MMS_ENVIRONMENT_GRAVITY};
        if (current.sceneGeneration == p.authoredInfo.sceneGeneration || p.Apply(p.authored, gravity.Request()) != MMS_E_STALE)
            return p.Fail("source from a previous scene generation allowed the same write");
        p.Log(state == 3 ? "positive environment 1.24 ordinary save and reopen kept all curves and invalidated prior-generation writes" :
            "positive environment 1.24 ordinary reopen kept the native mirrors after all positive authors were removed");
    } else if (!state) {
        p.Log("positive environment 1.24 ordinary Undo restored original signed and positive curves through six edits");
    } else if (state == 6) {
        p.Log("positive environment 1.24 ordinary Redo restored all six writes and the final mirrored state");
    }
    return MMS_OK;
}

MmsResult CheckEmptyLight(const Probe& p, const Lease& source, float zeroX, bool authored) {
    Keys keys;
    MmsEnvironmentMotionInfoV1 info{};
    if (const auto status = p.KeysAt(source, keys, info)) return status;
    const auto& light = keys[MMS_ENVIRONMENT_LIGHT];
    if (light.empty() || light.front().frame != 0 || bool(info.authoredTracks & 1u) != authored)
        return p.Fail("empty signed light did not keep frame zero and its expected author status");
    for (const auto time : std::array<MmsTime, 4>{{{-400, 30}, {-8, 30}, {-1, 30}, {0, 1}}}) {
        MmsEnvironmentMotionSampleV1 sample{};
        if (const auto status = p.Sample(source, time, sample)) return status;
        if (!Equal(sample.light, Light(zeroX, .5f)))
            return p.Fail("empty signed light did not hold effective frame zero");
    }
    return CheckFrozen(p);
}

MmsResult VerifyEmptySignedTrack(Probe& p, unsigned stage) {
    const bool reopened = stage == 33;
    if (p.opened != (reopened ? 5u : 4u) || (reopened && p.saved < 3)) return MMS_E_NOT_READY;
    Lease fresh{p.scene};
    if (const auto status = p.Capture(fresh)) return status;
    if (reopened) {
        if (const auto status = CheckEmptyLight(p, fresh, 4, false)) return status;
        p.Log("positive environment 1.24 empty negative light held zero through authoring, removal and PMM reopen");
        return MMS_OK;
    }

    MmsResult status = MMS_OK;
    if (stage == 30) {
        const MmsEnvironmentMotionReplaceV1 erase{Header<MmsEnvironmentMotionReplaceV1>(), -20, -4,
            MMS_ENVIRONMENT_LIGHT, 0, Span<MmsEnvironmentMotionKeyV1>(nullptr, 0)};
        status = p.curves.base.base.replaceEnvironmentMotionRange(p.scene.context, fresh.handle, &erase);
    } else {
        const Input input{MMS_ENVIRONMENT_LIGHT};
        status = p.Apply(fresh, stage == 31 ? input.Request() : Remove(MMS_ENVIRONMENT_LIGHT));
    }
    if (status) return status;
    Lease result{p.scene};
    if (p.Capture(result) != MMS_OK || CheckEmptyLight(p, result, stage == 30 ? 1.f : 4.f, stage != 32) != MMS_OK)
        return p.Fail("positive edit with empty signed light produced a wrong fallback");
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
        case 3: case 4: case 5: case 6: case 7: case 8: return Write(p, unsigned(stage - 2));
        case 10: case 11: case 12: case 13: case 14: case 15: case 16: return Verify(p, unsigned(stage - 10), false);
        case 17: return Verify(p, 3, true);
        case 18: return Verify(p, 6, true);
        case 20: case 21: return p.saved < stage - 19 ? MMS_E_NOT_READY : MMS_OK;
        case 30: case 31: case 32: case 33: return VerifyEmptySignedTrack(p, unsigned(stage));
        default: return MMS_E_ARGUMENT;
        }
    } catch (...) { return p.Fail("1.24 positive environment probe threw an exception"); }
}

MmsResult MMS_CALL Create(const MmsHostV1* host, const MmsCreateInfoV1*, void** out) {
    *out = new (std::nothrow) Probe(host);
    return *out ? MMS_OK : MMS_E_MEMORY;
}

MmsResult MMS_CALL Start(void* state) {
    static_assert(offsetof(MmsEvaluationApiV1_24, replacePositiveEnvironmentCurves) == sizeof(MmsEvaluationApiV1_23));
    static_assert(sizeof(MmsPositiveEnvironmentCurvesV1) == 40);
    auto& p = *static_cast<Probe*>(state);
    const auto query = [&](uint32_t minor, uint32_t bytes, void* out) {
        return p.host->queryService(p.host->context, Service, 1, minor, bytes, out);
    };
    struct Previous { MmsEvaluationApiV1_23 api; uint64_t guard = Canary; } previous;
    if (query(23, sizeof(previous.api), &previous) != MMS_OK || previous.guard != Canary)
        return p.Fail("environment 1.23 sized prefix negotiation failed");
    std::array<unsigned char, sizeof(previous)> before{};
    std::memcpy(before.data(), &previous, sizeof(previous));
    if (query(24, sizeof(previous.api), &previous) != MMS_E_ARGUMENT ||
        std::memcmp(before.data(), &previous, sizeof(previous)) || query(4, sizeof(p.scene), &p.scene) != MMS_OK ||
        query(24, sizeof(p.curves), &p.curves) != MMS_OK || !p.curves.replacePositiveEnvironmentCurves || !p.scene.release ||
        !p.curves.base.base.replaceEnvironmentMotionRange ||
        !p.Read().createEnvironmentMotionSource || !p.Read().describeEnvironmentMotion || !p.Read().readEnvironmentMotionKeys ||
        !p.Read().sampleEnvironmentMotion) return p.Fail("environment 1.24 sized negotiation or old-table canary failed");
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
    if (!original && !authored) p.Log("positive environment 1.24 frozen sources released on normal stop");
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
