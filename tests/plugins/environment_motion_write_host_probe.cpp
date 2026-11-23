#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <mms/evaluation.h>
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <limits>
#include <new>
#include <thread>
#include <vector>

#pragma comment(linker, "/EXPORT:MMSPluginGetApi")

namespace {
template<class T> constexpr MmsHeader Header() { return {sizeof(T), 1, 0}; }
constexpr wchar_t WindowClass[] = L"MMSEnvironmentMotionWriteProbe";
constexpr UINT Inspect = WM_APP + 0x6b;
constexpr MmsString Service{"mms.scene.evaluate", 18};
constexpr uint64_t Canary = 0x1b0899a908547061;
constexpr std::array<int32_t, 3> NewFrames{-6, 0, 8};
constexpr std::array<MmsTime, 3> SampleTimes{{{-4, 30}, {0, 1}, {5, 30}}};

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

using Rows = std::vector<MmsEnvironmentMotionKeyV1>;
using Tracks = std::array<Rows, 3>;
struct Snapshot {
    MmsEnvironmentMotionInfoV1 info{};
    Tracks tracks;
};

struct Probe {
    explicit Probe(const MmsHostV1* api) : host(api), native(scene), authored(scene), tip(scene) {}
    const MmsHostV1* host;
    MmsEvaluationApiV1_4 scene{};
    MmsEvaluationApiV1_22 environment;
    Lease native, authored, tip;
    std::array<Snapshot, 5> history;
    Snapshot authoredOriginal;
    std::array<MmsEnvironmentMotionSampleV1, SampleTimes.size()> frozen{};
    MmsEnvironmentMotionSampleV1 hidden{};
    HWND window = nullptr;
    HMODULE module = nullptr;
    unsigned opened = 0, saved = 0, committed = 0;

    void Log(const char* text) const { host->log(host->context, 1, {text, std::strlen(text)}); }
    MmsResult Fail(const char* text, MmsResult status = MMS_E_FAILED) const {
        char line[256];
        std::snprintf(line, sizeof(line), "%s (status %d)", text, int(status));
        Log(line);
        return MMS_E_FAILED;
    }
    MmsResult Capture(Lease& lease) const {
        const MmsEvaluationSceneQueryV1 query{Header<MmsEvaluationSceneQueryV1>(), 0, 0, 0};
        return environment.base.createEnvironmentMotionSource(scene.context, &query, &lease.handle);
    }
    MmsResult Read(const Lease& lease, Snapshot& snapshot) const {
        if (const auto status = environment.base.describeEnvironmentMotion(scene.context, lease.handle, &snapshot.info))
            return status;
        for (uint32_t track = 0; track < snapshot.tracks.size(); ++track) {
            auto& rows = snapshot.tracks[track];
            const auto count = snapshot.info.keyCounts[track];
            if (count > 32) return Fail("environment test found an unexpected number of registrations");
            rows.resize(count);
            if (const auto status = environment.base.readEnvironmentMotionKeys(scene.context, lease.handle, track,
                    0, count, rows.data())) return status;
        }
        return MMS_OK;
    }
    MmsResult Sample(const Lease& lease, MmsTime time, MmsEnvironmentMotionSampleV1& sample) const {
        return environment.base.sampleEnvironmentMotion(scene.context, lease.handle, time, 0, &sample);
    }
    MmsResult Replace(const Lease& lease, const MmsEnvironmentMotionReplaceV1& edit) const {
        return environment.replaceEnvironmentMotionRange(scene.context, lease.handle, &edit);
    }
};

MmsEnvironmentMotionReplaceV1 Edit(uint32_t track, int32_t first, int32_t last, const Rows& rows) {
    return {Header<MmsEnvironmentMotionReplaceV1>(), first, last, track, 0,
            {rows.empty() ? nullptr : rows.data(), rows.size(), sizeof(MmsEnvironmentMotionKeyV1), 1}};
}

Rows EditedRows(uint32_t track) {
    Rows rows;
    for (size_t i = 0; i < NewFrames.size(); ++i) {
        MmsEnvironmentMotionKeyV1 row{Header<MmsEnvironmentMotionKeyV1>(), NewFrames[i], MMS_MOTION_KEY_SELECTED, {}};
        const float n = float(i + 1);
        switch (track) {
        case MMS_ENVIRONMENT_LIGHT: row.value.light = {{n, -2, -3 * n}, {.125f * n, .375f, .625f}}; break;
        case MMS_ENVIRONMENT_SHADOW: row.value.shadow = {i == 1 ? .0625f : .125f * n, uint32_t(i)}; break;
        default: row.value.gravity = {{.125f * n, -1, -.25f}, 12 + n, int32_t(25 + i), uint32_t(i % 2)}; break;
        }
        rows.push_back(row);
    }
    return rows;
}

bool Equal(const MmsEnvironmentLightV1& lhs, const MmsEnvironmentLightV1& rhs) {
    return std::equal(lhs.direction, lhs.direction + 3, rhs.direction) &&
           std::equal(lhs.color, lhs.color + 3, rhs.color);
}

bool Equal(const MmsEnvironmentShadowV1& lhs, const MmsEnvironmentShadowV1& rhs) {
    return lhs.distance == rhs.distance && lhs.mode == rhs.mode;
}

bool Equal(const MmsEnvironmentGravityV1& lhs, const MmsEnvironmentGravityV1& rhs) {
    return std::equal(lhs.direction, lhs.direction + 3, rhs.direction) && lhs.acceleration == rhs.acceleration &&
           lhs.noise == rhs.noise && lhs.noiseEnabled == rhs.noiseEnabled;
}

bool Equal(const MmsEnvironmentMotionSampleV1& lhs, const MmsEnvironmentMotionSampleV1& rhs) {
    return Equal(lhs.light, rhs.light) && Equal(lhs.shadow, rhs.shadow) && Equal(lhs.gravity, rhs.gravity);
}

bool Equal(uint32_t track, const MmsEnvironmentMotionKeyV1& lhs, const MmsEnvironmentMotionKeyV1& rhs) {
    if (lhs.frame != rhs.frame || lhs.flags != rhs.flags || lhs.h.size != sizeof(lhs) ||
        lhs.h.major != 1 || lhs.h.minor) return false;
    switch (track) {
    case MMS_ENVIRONMENT_LIGHT: return Equal(lhs.value.light, rhs.value.light);
    case MMS_ENVIRONMENT_SHADOW: return Equal(lhs.value.shadow, rhs.value.shadow);
    default: return Equal(lhs.value.gravity, rhs.value.gravity);
    }
}

bool Matches(const Snapshot& actual, const Snapshot& expected) {
    if (actual.info.authoredTracks != expected.info.authoredTracks) return false;
    for (uint32_t track = 0; track < actual.tracks.size(); ++track) {
        const auto equal = [track](const auto& a, const auto& b) { return Equal(track, a, b); };
        if (!std::equal(actual.tracks[track].begin(), actual.tracks[track].end(),
                        expected.tracks[track].begin(), expected.tracks[track].end(), equal)) return false;
    }
    return true;
}

MmsResult VerifyFrozen(const Probe& p) {
    Snapshot retained;
    if (p.Read(p.native, retained) != MMS_OK || !Matches(retained, p.history[0]) ||
        retained.info.captureId != p.history[0].info.captureId ||
        retained.info.sceneGeneration != p.history[0].info.sceneGeneration ||
        retained.info.sceneRevision != p.history[0].info.sceneRevision)
        return p.Fail("retained environment source lost its original key data");
    for (size_t i = 0; i < SampleTimes.size(); ++i) {
        MmsEnvironmentMotionSampleV1 sample{};
        if (p.Sample(p.native, SampleTimes[i], sample) != MMS_OK || !Equal(sample, p.frozen[i]))
            return p.Fail("retained environment samples changed after an edit or reopen");
    }
    return MMS_OK;
}

MmsResult VerifySamples(const Probe& p, const Lease& source, unsigned historyIndex) {
    const uint32_t tracksEdited = (std::min)(historyIndex, 3u);
    for (uint32_t track = 0; track < tracksEdited; ++track) {
        const auto rows = EditedRows(track);
        for (const auto& row : rows) {
            if (historyIndex == 4 && track == MMS_ENVIRONMENT_SHADOW && row.frame == -6) continue;
            MmsEnvironmentMotionSampleV1 value{};
            if (p.Sample(source, {row.frame, 30}, value) != MMS_OK) return p.Fail("edited exact frame could not be sampled");
            const bool equal = track == MMS_ENVIRONMENT_LIGHT ? Equal(value.light, row.value.light) :
                track == MMS_ENVIRONMENT_SHADOW ? Equal(value.shadow, row.value.shadow) :
                Equal(value.gravity, row.value.gravity);
            if (!equal) return p.Fail("frozen sampler did not read the edited exact frame", row.frame);
        }
    }
    return MMS_OK;
}

MmsResult Prepare(Probe& p) {
    if (p.opened != 1) return MMS_E_NOT_READY;
    if (const auto status = p.Capture(p.native)) return status;
    auto& original = p.history[0];
    if (p.Read(p.native, original) != MMS_OK || original.info.authoredTracks)
        return p.Fail("native fixture must have three un-authored environment tracks");
    constexpr std::array<int32_t, 5> expected{-12, -4, 0, 10, 11};
    for (const auto& rows : original.tracks) {
        if (!std::equal(rows.begin(), rows.end(), expected.begin(), expected.end(),
                        [](const auto& row, int32_t frame) { return row.frame == frame; }))
            return p.Fail("native fixture signed registrations do not match");
        if (!rows.front().flags || rows[2].flags)
            return p.Fail("native fixture must have a selected out-of-range key and unselected zero key");
    }
    for (size_t i = 0; i < SampleTimes.size(); ++i) {
        if (const auto status = p.Sample(p.native, SampleTimes[i], p.frozen[i])) return status;
    }
    return MMS_OK;
}

MmsResult RejectMalformed(Probe& p) {
    const auto checkRejection = [&](const MmsEnvironmentMotionReplaceV1& edit, const char* name) {
        const auto status = p.Replace(p.native, edit);
        return status == MMS_E_ARGUMENT ? MMS_OK : p.Fail(name, status);
    };
    auto input = EditedRows(MMS_ENVIRONMENT_LIGHT);
    auto request = Edit(MMS_ENVIRONMENT_LIGHT, -6, 10, input);
    if (auto status = checkRejection(Edit(MMS_ENVIRONMENT_LIGHT, -6, 10, {}), "empty range omitted zero")) return status;
    request.track = 3;
    if (auto status = checkRejection(request, "out of range environment track id")) return status;
    request.track = MMS_ENVIRONMENT_LIGHT;
    request.reserved = 1;
    if (auto status = checkRejection(request, "nonzero request reserved field")) return status;
    request.reserved = 0;
    request.keys.recordVersion = 2;
    if (auto status = checkRejection(request, "unknown environment row format")) return status;
    request.keys.recordVersion = 1;
    request.lastFrame = 7;
    if (auto status = checkRejection(request, "out of range final environment row")) return status;
    request.lastFrame = 10;
    input[1].frame = -6;
    if (auto status = checkRejection(request, "non-increasing environment frames")) return status;
    input[1].frame = 1;
    if (auto status = checkRejection(request, "populated range omitted zero")) return status;
    input[1].frame = 0;
    input.back().flags |= MMS_ENVIRONMENT_KEY_AUTHORED;
    if (auto status = checkRejection(request, "input author flag is read-only")) return status;
    input.back().flags = 0;
    const auto direction = input.back().value.light.direction[0];
    input.back().value.light.direction[0] = std::numeric_limits<float>::infinity();
    if (auto status = checkRejection(request, "invalid final row after valid signed rows")) return status;
    input.back().value.light.direction[0] = direction;
    auto shadow = EditedRows(MMS_ENVIRONMENT_SHADOW);
    shadow.back().value.shadow.mode = 3;
    if (auto status = checkRejection(Edit(MMS_ENVIRONMENT_SHADOW, -6, 10, shadow), "unknown self-shadow mode")) return status;
    auto gravity = EditedRows(MMS_ENVIRONMENT_GRAVITY);
    gravity.back().value.gravity.noiseEnabled = 2;
    if (auto status = checkRejection(Edit(MMS_ENVIRONMENT_GRAVITY, -6, 10, gravity), "nonboolean gravity noise flag")) return status;
    gravity = EditedRows(MMS_ENVIRONMENT_GRAVITY);
    gravity[1].value.gravity.noise = INT32_MIN;
    gravity[2].frame = 1;
    gravity[2].value.gravity.noise = 0;
    if (auto status = checkRejection(Edit(MMS_ENVIRONMENT_GRAVITY, -6, 1, gravity),
        "adjacent gravity noise delta overflows during fractional playback")) return status;
    input[1].value.light.direction[0] = -(std::numeric_limits<float>::max)();
    input[2].value.light.direction[0] = (std::numeric_limits<float>::max)();
    input[2].frame = 1;
    if (auto status = checkRejection(Edit(MMS_ENVIRONMENT_LIGHT, -6, 1, input),
        "adjacent light direction delta overflows during fractional playback")) return status;

    MmsResult result = MMS_OK;
    std::thread worker([&] { result = p.Replace(p.native, request); });
    worker.join();
    if (result != MMS_E_THREAD) return p.Fail("worker environmental edit", result);

    Lease source{p.scene};
    Snapshot current;
    if (p.Capture(source) != MMS_OK || p.Read(source, current) != MMS_OK || !Matches(current, p.history[0]) ||
        p.history[0].info.sceneRevision != current.info.sceneRevision)
        return p.Fail("invalid input or worker call changed signed registrations or revision");
    p.Log("environment 1.22 rejected malformed final rows and worker edits without publishing history");
    return MMS_OK;
}

MmsResult Commit(Probe& p, uint32_t track) {
    if (p.committed != track) return p.Fail("environment edit stages must run in sequence");
    auto rows = EditedRows(track);
    const auto request = Edit(track, -6, 10, rows);
    if (const auto status = p.Replace(p.native, request)) return status;

    auto expected = p.history[track];
    for (auto& row : rows) row.flags = 0;
    auto& changed = expected.tracks[track];
    changed.erase(changed.begin() + 1, changed.end() - 1);
    changed.insert(changed.begin() + 1, rows.begin(), rows.end());

    Lease fresh{p.scene}, afterNoop{p.scene};
    auto& actual = p.history[track + 1];
    if (p.Capture(fresh) != MMS_OK || p.Read(fresh, actual) != MMS_OK || !Matches(actual, expected) ||
        actual.info.sceneRevision == p.history[track].info.sceneRevision)
        return p.Fail("cross-zero edit changed outside rows, flags, or another environment track", int32_t(track));
    if (VerifySamples(p, fresh, track + 1) != MMS_OK || VerifyFrozen(p) != MMS_OK) return MMS_E_FAILED;
    if (const auto stale = p.Replace(p.native, request); stale != MMS_E_STALE)
        return p.Fail("changed track accepted its stale captured source", stale);
    Snapshot unchanged;
    if (p.Replace(fresh, request) != MMS_OK || p.Capture(afterNoop) != MMS_OK || p.Read(afterNoop, unchanged) != MMS_OK ||
        !Matches(unchanged, actual) || unchanged.info.sceneRevision != actual.info.sceneRevision)
        return p.Fail("identical environment range replay changed data or revision");
    ++p.committed;
    if (p.committed == 3)
        p.Log("environment 1.22 replaced all three signed ranges with scoped source staleness and replay no-ops");
    return MMS_OK;
}

MmsResult DeleteNegative(Probe& p) {
    if (p.committed != 3) return p.Fail("signed deletion must follow the three replacements");
    Lease source{p.scene};
    if (const auto status = p.Capture(source)) return status;
    if (const auto status = p.Replace(source, Edit(MMS_ENVIRONMENT_SHADOW, -6, -6, {}))) return status;
    auto expected = p.history[3];
    expected.tracks[MMS_ENVIRONMENT_SHADOW].erase(expected.tracks[MMS_ENVIRONMENT_SHADOW].begin() + 1);
    auto& actual = p.history[4];
    if (p.Capture(p.tip) != MMS_OK || p.Read(p.tip, actual) != MMS_OK || !Matches(actual, expected) ||
        actual.info.sceneRevision == expected.info.sceneRevision || VerifySamples(p, p.tip, 4) != MMS_OK)
        return p.Fail("empty signed replacement did not delete only its requested shadow registration");
    ++p.committed;
    p.Log("environment 1.22 deleted one signed registration using an empty replacement");
    return MMS_OK;
}

MmsResult VerifyHistory(Probe& p, unsigned historyIndex, bool reopened) {
    if (reopened && (p.opened != 2 || !p.saved)) return MMS_E_NOT_READY;
    Lease fresh{p.scene};
    if (const auto status = p.Capture(fresh)) return status;
    Snapshot current;
    if (p.Read(fresh, current) != MMS_OK || !Matches(current, p.history[historyIndex]) ||
        VerifySamples(p, fresh, historyIndex) != MMS_OK || VerifyFrozen(p) != MMS_OK)
        return p.Fail("ordinary undo, redo or reopen did not reproduce the requested registered and sampled state", int32_t(historyIndex));
    const auto deleteShadow = Edit(MMS_ENVIRONMENT_SHADOW, -6, -6, {});
    if (reopened) {
        if (current.info.sceneGeneration == p.history[4].info.sceneGeneration || p.Replace(p.tip, deleteShadow) != MMS_E_STALE)
            return p.Fail("identical registrations from a previous generation were accepted for writes");
        p.Log("environment 1.22 ordinary save and reopen restored edits and rejected the old write generation");
    } else if (historyIndex == 0) {
        const auto& light = p.history[0].tracks[MMS_ENVIRONMENT_LIGHT];
        const Rows original{light.begin() + 1, light.end() - 1};
        if (p.Replace(p.native, Edit(MMS_ENVIRONMENT_LIGHT, -6, 10, original)) != MMS_OK)
            return p.Fail("exact undo did not restore original source eligibility");
        p.Log("environment 1.22 all four ordinary undo operations restored initial data and original source eligibility");
    } else if (historyIndex == 3) {
        if (p.Replace(p.tip, deleteShadow) != MMS_E_STALE)
            return p.Fail("undo restored a shadow key but allowed an edit from the prior deleted state");
        p.Log("environment 1.22 rejected writes from a retained source after undo changed its track");
    } else if (historyIndex == 4) {
        p.Log("environment 1.22 all four ordinary redo operations restored the edited registered state");
    }
    return MMS_OK;
}

MmsResult VerifyAuthored(Probe& p) {
    if (p.opened != 3) return MMS_E_NOT_READY;
    Lease after{p.scene};
    if (const auto status = p.Capture(p.authored)) return status;
    const auto& original = p.authoredOriginal;
    Snapshot current;
    MmsEnvironmentMotionSampleV1 final{};
    if (p.Read(p.authored, p.authoredOriginal) != MMS_OK || original.info.authoredTracks != 7 ||
        original.tracks[MMS_ENVIRONMENT_LIGHT].size() != 5 || original.tracks[MMS_ENVIRONMENT_LIGHT][3].frame != 10 ||
        p.Sample(p.authored, {5, 30}, p.hidden) != MMS_OK || p.hidden.light.direction[0] != 7.75f ||
        p.hidden.shadow.mode != 2 || p.hidden.gravity.noise != 42)
        return p.Fail("authored fixture did not expose the hidden environment values");
    for (uint32_t track = 0; track < 3; ++track) {
        const auto rows = EditedRows(track);
        const auto status = p.Replace(p.authored, Edit(track, -6, 10, rows));
        if (status != MMS_E_UNSUPPORTED) return p.Fail("native replacement would alter a protected environment author", status);
    }
    if (p.Capture(after) != MMS_OK || p.Read(after, current) != MMS_OK || !Matches(current, original) ||
        current.info.sceneRevision != original.info.sceneRevision || p.Sample(after, {5, 30}, final) != MMS_OK ||
        !Equal(p.hidden, final) || VerifyFrozen(p) != MMS_OK)
        return p.Fail("unsupported replacement changed authored registrations or hidden values");
    p.Log("environment 1.22 rejected native replacement of all three authored tracks and preserved hidden samples");
    return MMS_OK;
}

MmsResult VerifySelectiveAuthorEdit(Probe& p, bool apply, bool edited) {
    auto expected = p.authoredOriginal;
    auto& row = expected.tracks[MMS_ENVIRONMENT_LIGHT][3];
    auto hidden = p.hidden;
    if (edited) {
        row.value.light.color[1] = .5f;
        hidden.light.color[1] = .375f;
    }
    if (apply) {
        auto input = row;
        input.flags &= MMS_MOTION_KEY_SELECTED;
        const Rows rows{input};
        if (const auto status = p.Replace(p.authored, Edit(MMS_ENVIRONMENT_LIGHT, 10, 10, rows))) return status;
    }
    Lease fresh{p.scene};
    Snapshot current;
    MmsEnvironmentMotionSampleV1 actualHidden{}, selected{};
    if (p.Capture(fresh) != MMS_OK || p.Read(fresh, current) != MMS_OK || !Matches(current, expected) ||
        p.Sample(fresh, {5, 30}, actualHidden) != MMS_OK || !Equal(actualHidden, hidden) ||
        p.Sample(fresh, {10, 30}, selected) != MMS_OK || !Equal(selected.light, row.value.light))
        return p.Fail("selective native edit lost the authored light direction or failed to apply its unprotected color lane");
    if (!apply) {
        p.Log(edited ? "environment 1.22 ordinary redo restored the native light color within the authored track" :
            "environment 1.22 ordinary undo restored the native light color within the authored track");
    }
    return MMS_OK;
}

MmsResult EditOutsideAuthor(Probe& p, bool reopened) {
    if (reopened && (p.opened != 4 || p.saved < 2)) return MMS_E_NOT_READY;
    const Rows rows{EditedRows(MMS_ENVIRONMENT_LIGHT).front()};
    const auto request = Edit(MMS_ENVIRONMENT_LIGHT, -6, -6, rows);
    if (!reopened) {
        Lease fresh{p.scene};
        if (const auto status = p.Capture(fresh)) return status;
        if (const auto status = p.Replace(fresh, request)) return status;
    }
    auto expected = p.authoredOriginal;
    auto row = rows.front();
    row.flags = 0;
    auto& changed = expected.tracks[MMS_ENVIRONMENT_LIGHT];
    changed[3].value.light.color[1] = .5f;
    changed.insert(changed.begin() + 1, row);
    auto expectedHidden = p.hidden;
    expectedHidden.light.color[1] = .375f;
    Lease after{p.scene};
    Snapshot current, retained;
    MmsEnvironmentMotionSampleV1 negative{}, hidden{}, positive{}, retainedHidden{};
    if (p.Capture(after) != MMS_OK || p.Read(after, current) != MMS_OK || !Matches(current, expected) ||
        p.Read(p.authored, retained) != MMS_OK || !Matches(retained, p.authoredOriginal) ||
        p.Sample(after, {-6, 30}, negative) != MMS_OK || !Equal(negative.light, row.value.light) ||
        p.Sample(after, {5, 30}, hidden) != MMS_OK || !Equal(hidden, expectedHidden) ||
        p.Sample(after, {10, 30}, positive) != MMS_OK || positive.light.color[1] != .5f ||
        p.Sample(p.authored, {5, 30}, retainedHidden) != MMS_OK || !Equal(retainedHidden, p.hidden))
        return p.Fail("native edit outside positive author did not preserve both hidden and registered data");
    if (reopened) {
        if (current.info.sceneGeneration == retained.info.sceneGeneration || p.Replace(p.authored, request) != MMS_E_STALE)
            return p.Fail("reopened authored project accepted writes from its prior generation");
        p.Log("environment 1.22 ordinary reopen preserved both native edits and the positive authored curve together");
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
        case 2: return RejectMalformed(p);
        case 3: case 4: case 5: return Commit(p, uint32_t(stage - 3));
        case 6: return DeleteNegative(p);
        case 10: case 11: case 12: case 13: case 14: return VerifyHistory(p, unsigned(stage - 10), false);
        case 15: return VerifyHistory(p, 4, true);
        case 16: return VerifyAuthored(p);
        case 17: case 18: return EditOutsideAuthor(p, stage == 18);
        case 19: case 20: case 21: return VerifySelectiveAuthorEdit(p, stage == 19, stage != 20);
        default: return MMS_E_ARGUMENT;
        }
    } catch (...) { return p.Fail("environment motion write probe threw an exception"); }
}

MmsResult MMS_CALL Create(const MmsHostV1* host, const MmsCreateInfoV1*, void** out) {
    *out = new (std::nothrow) Probe(host);
    return *out ? MMS_OK : MMS_E_MEMORY;
}

MmsResult MMS_CALL Start(void* state) {
    static_assert(offsetof(MmsEvaluationApiV1_22, replaceEnvironmentMotionRange) == sizeof(MmsEvaluationApiV1_21));
    auto& p = *static_cast<Probe*>(state);
    const auto query = [&](uint32_t minor, uint32_t bytes, void* out) {
        return p.host->queryService(p.host->context, Service, 1, minor, bytes, out);
    };
    struct Previous { MmsEvaluationApiV1_21 api; uint64_t guard = Canary; } previous;
    if (query(21, sizeof(previous.api), &previous) != MMS_OK || previous.guard != Canary)
        return p.Fail("environment 1.21 prefix negotiation");
    std::array<unsigned char, sizeof(Previous)> original{};
    std::memcpy(original.data(), &previous, sizeof(previous));
    if (query(22, sizeof(previous.api), &previous) != MMS_E_ARGUMENT ||
        std::memcmp(original.data(), &previous, sizeof(previous)) || query(4, sizeof(p.scene), &p.scene) != MMS_OK ||
        query(22, sizeof(p.environment), &p.environment) != MMS_OK || !p.scene.release ||
        !p.environment.base.createEnvironmentMotionSource || !p.environment.base.describeEnvironmentMotion ||
        !p.environment.base.readEnvironmentMotionKeys || !p.environment.base.sampleEnvironmentMotion ||
        !p.environment.replaceEnvironmentMotionRange)
        return p.Fail("environment 1.22 sized negotiation or old table canary");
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
    const auto native = p.native.Close(), authored = p.authored.Close(), tip = p.tip.Close();
    if (!native && !authored && !tip) p.Log("environment 1.22 retained sources released on normal stop");
    if (native) return native;
    if (authored) return authored;
    return tip;
}

void MMS_CALL Destroy(void* state) { delete static_cast<Probe*>(state); }
}

extern "C" MmsResult MMS_CALL MMSPluginGetApi(uint32_t major, uint32_t minor, uint32_t bytes, MmsPluginApiV1* out) {
    if (major != 1 || minor) return MMS_E_VERSION;
    if (!out || bytes < sizeof(*out)) return MMS_E_ARGUMENT;
    *out = {Header<MmsPluginApiV1>(), Create, Start, Event, Stop, Destroy};
    return MMS_OK;
}
