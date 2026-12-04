#include <Windows.h>
#include <cstdint>
#include <cstddef>
#include <cstring>
#include <climits>
#include <cstdio>
#include <cwchar>
#include <new>
#include <stdexcept>
#include <vector>

// Build this source twice. Neither image uses a private host entry point.
namespace {
constexpr wchar_t readMessage[] = L"MMS.FacadeParentWrite.Read.v1";
constexpr wchar_t editMessage[] = L"MMS.FacadeParentWrite.Unowned.v1";
constexpr wchar_t readyMessage[] = L"MMS.FacadeParentWrite.Ready.v1";
constexpr wchar_t probeClass[] = L"MMS.FacadeParentWrite.Observer";
constexpr wchar_t prefix[] = L"MMS.FacadeParentWrite.";
constexpr unsigned maximumObjects = 16, maximumKeys = 65536;
enum Action : unsigned { Bind01 = 1, Bind10, NoOp, BadBone, BadParent,
    MixedCamera, MixedPose, MixedPointer, Throw, Unhandled, ActionCount };
constexpr wchar_t commandProperty[] = L"MMS.FacadeParentWrite.CommandBase";
void Set(HWND window, const wchar_t* name, std::uintptr_t value) {
    wchar_t property[128]{};
    if (swprintf_s(property, L"%s%s", prefix, name) < 0) throw std::runtime_error("property name");
    if (value) {
        if (!SetPropW(window, property, reinterpret_cast<HANDLE>(value))) throw std::bad_alloc();
    } else RemovePropW(window, property);
}
void ClearProbeProperties(HWND window) noexcept {
    if (!window) return;
    constexpr const wchar_t* names[] = {L"Status", L"Count", L"Models", L"Parent0", L"Bone0",
        L"Parent1", L"Bone1", L"Keys0", L"Keys1", L"KeysExact", L"ReferencesChanged", L"SceneGeneration",
        L"Generation0", L"Generation1", L"ModelGeneration", L"Id0Lo", L"Id0Hi", L"Id1Lo", L"Id1Hi",
        L"RestoredKeysExact", L"Restorations", L"KeysCaptured", L"ModelIdLo", L"ModelIdHi"};
    for (auto name : names) {
        wchar_t property[128]{};
        if (swprintf_s(property, L"%s%s", prefix, name) >= 0) RemovePropW(window, property);
    }
}
bool MainWindow(HWND window, DWORD thread) noexcept {
    DWORD pid = 0;
    wchar_t type[64]{};
    return GetWindowThreadProcessId(window, &pid) == thread && pid == GetCurrentProcessId() &&
        GetClassNameW(window, type, 64) && std::wcscmp(type, L"Polygon Movie Maker") == 0;
}
struct Flag { bool& value; explicit Flag(bool& v) : value(v) { value = true; } ~Flag() { value = false; } };
}

#if MMS_FACADE_PARENT_WRITE_NATIVE
#include <mms/scene.h>
#include <mms/evaluation.h>

namespace {
template<class T> MmsHeader Header() { return {sizeof(T), 1, 0}; }
template<class T> bool Valid(const T& v) { return v.h.size == sizeof(T) && v.h.major == 1 && !v.h.minor; }
bool Same(MmsId a, MmsId b) { return a.lo == b.lo && a.hi == b.hi; }
bool Empty(MmsId a) { return !a.lo && !a.hi; }
bool Same(MmsObjectRef a, MmsObjectRef b) { return Same(a.id, b.id) && a.generation == b.generation; }
template<class F> MmsResult Boundary(F&& f) noexcept {
    try { return f(); } catch (const std::bad_alloc&) { return MMS_E_MEMORY; } catch (...) { return MMS_E_FAILED; }
}
struct Evidence {
    MmsObjectRef model{};
    MmsId bones[2]{};
    std::vector<MmsObjectRef> objects;
    std::vector<MmsSceneAttachmentV1> relations;
    std::vector<std::vector<MmsAccessoryMotionKeyV1>> keys;
    std::uint64_t sceneGeneration = 0;
};
bool SameObjects(const Evidence& a, const Evidence& b) {
    if (!Same(a.model, b.model) || a.objects.size() != b.objects.size()) return false;
    for (size_t i = 0; i < a.objects.size(); ++i) if (!Same(a.objects[i], b.objects[i])) return false;
    return true;
}
bool SameKeys(const Evidence& a, const Evidence& b) {
    if (!SameObjects(a, b) || a.keys.size() != b.keys.size() || a.sceneGeneration != b.sceneGeneration) return false;
    for (size_t i = 0; i < a.keys.size(); ++i) {
        if (a.keys[i].size() != b.keys[i].size()) return false;
        if (!a.keys[i].empty() && std::memcmp(a.keys[i].data(), b.keys[i].data(),
                a.keys[i].size() * sizeof(MmsAccessoryMotionKeyV1))) return false;
    }
    return true;
}
// The external verifier compares the raw SDK records, including flags and
// reserved bytes. Keep the independent live model/bone census alongside them
// so a reopened parent generation can be checked before rebinding a copy.
MmsResult WriteKeyEvidence(const Evidence& evidence) {
    static_assert(sizeof(MmsObjectRef) == 24 && sizeof(MmsSceneAttachmentV1) == 56);
    static_assert(sizeof(MmsAccessoryMotionKeyV1) == 112 &&
        offsetof(MmsAccessoryMotionKeyV1, pose) == 16 &&
        offsetof(MmsAccessoryMotionPoseV1, parentModel) == 56 &&
        offsetof(MmsAccessoryMotionPoseV1, parentBone) == 80);
    wchar_t path[32768];
    const DWORD length = GetEnvironmentVariableW(L"MMS_TEST_PARENT_KEY_DUMP", path, _countof(path));
    if (!length || length >= _countof(path)) return MMS_E_NOT_READY;
    HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return MMS_E_FAILED;
    const auto write = [&](const void* data, DWORD size) {
        DWORD wrote = 0;
        return WriteFile(file, data, size, &wrote, nullptr) && wrote == size;
    };
    const std::uint32_t count = static_cast<std::uint32_t>(evidence.objects.size());
    bool ok = write("PKEY0001", 8) && write(&count, sizeof(count)) &&
        write(&evidence.model, sizeof(evidence.model)) && write(evidence.bones, sizeof(evidence.bones));
    for (std::uint32_t i = 0; ok && i < count; ++i) {
        const auto keys = static_cast<std::uint32_t>(evidence.keys[i].size());
        ok = write(&evidence.objects[i], sizeof(MmsObjectRef)) &&
            write(&evidence.relations[i], sizeof(MmsSceneAttachmentV1)) && write(&keys, sizeof(keys)) &&
            (!keys || write(evidence.keys[i].data(), keys * sizeof(MmsAccessoryMotionKeyV1)));
    }
    const auto closed = CloseHandle(file);
    return ok && closed ? MMS_OK : MMS_E_FAILED;
}
struct Probe {
    MmsHostV1 host{};
    MmsSceneApiV1 scene{};
    MmsEvaluationApiV1 evaluation{};
    const DWORD thread = GetCurrentThreadId();
    UINT message = 0;
    HMODULE module = nullptr;
    HWND window = nullptr;
    bool registered = false, started = false, starting = false, reading = false, closing = false;
    bool baselineReady = false;
    Evidence baseline;
    // Original membership evidence is immutable until the next explicit new-
    // scene checkpoint. Undo/Redo may refresh only a proved parent reference
    // in a temporary expected key; it never replaces this original evidence.
    bool membershipReady = false, removalObserved = false;
    unsigned restorations = 0;
    Evidence beforeRemoval;
    MmsObjectRef restoredModel{};
};
struct Snapshot {
    MmsSceneApiV1& api; MmsSnapshotV1 value{};
    ~Snapshot() { if (value.handle) api.release(api.context, value.handle); }
};
struct Motion {
    MmsEvaluationApiV1& api; MmsHandle handle = 0;
    ~Motion() { if (handle) api.release(api.context, handle); }
};
MmsResult Capture(Probe& p, Evidence& out, bool removed = false) {
    MmsSceneObjectListV1 list{Header<MmsSceneObjectListV1>()};
    if (auto r = p.scene.describeLiveObjects(p.scene.context, &list)) return r;
    if (!Valid(list) || !list.revision || list.models != (removed ? 0u : 1u) || !list.accessories ||
            list.accessories > maximumObjects) return MMS_E_NOT_READY;
    Evidence next;
    MmsSceneLiveObjectV1 model{};
    if (list.models) {
        if (auto r = p.scene.readLiveObjects(p.scene.context, list.revision, MMS_OBJECT_MODEL, 0, 1, &model)) return r;
        if (!Valid(model) || model.kind != MMS_OBJECT_MODEL || model.boneCount != 2 ||
                Empty(model.object.id) || !model.object.generation) return MMS_E_FAILED;
        next.model = model.object;
    }
    std::vector<MmsSceneLiveObjectV1> live(list.accessories);
    if (auto r = p.scene.readLiveObjects(p.scene.context, list.revision, MMS_OBJECT_ACCESSORY,
            0, list.accessories, live.data())) return r;
    MmsId boneIds[2]{};
    if (list.models) {
        Snapshot lease{p.scene};
        const MmsSceneQueryV1 query{Header<MmsSceneQueryV1>(), MMS_STAGE_BIND,
            MMS_SCENE_CURRENT_TIME, MMS_CHANNEL_BONES};
        if (auto r = p.scene.acquire(p.scene.context, &query, &lease.value)) return r;
        if (!Valid(lease.value) || !lease.value.handle) return MMS_E_FAILED;
        MmsSpan bones{};
        if (auto r = p.scene.readChannel(p.scene.context, lease.value.handle, model.object, MMS_CHANNEL_BONES, &bones)) return r;
        if (bones.count != 2 || bones.stride != sizeof(MmsBoneV1) || bones.recordVersion != 1 || !bones.data)
            return MMS_E_FAILED;
        for (unsigned i = 0; i < 2; ++i) {
            MmsBoneV1 bone{};
            std::memcpy(&bone, static_cast<const unsigned char*>(bones.data) + i * bones.stride, sizeof(bone));
            if (!Valid(bone) || Empty(bone.id)) return MMS_E_FAILED;
            boneIds[i] = bone.id;
            next.bones[i] = bone.id;
        }
        if (Same(boneIds[0], boneIds[1])) return MMS_E_FAILED;
    }
    for (const auto& row : live) {
        if (!Valid(row) || row.kind != MMS_OBJECT_ACCESSORY || row.boneCount ||
                Empty(row.object.id) || !row.object.generation) return MMS_E_FAILED;
        for (auto previous : next.objects) if (Same(previous.id, row.object.id)) return MMS_E_FAILED;
        next.objects.push_back(row.object);
        MmsSceneAttachmentV1 relation{Header<MmsSceneAttachmentV1>()};
        if (auto r = p.scene.readAccessoryAttachment(p.scene.context, row.object, &relation)) return r;
        if (!Valid(relation) || relation.reserved) return MMS_E_FAILED;
        if (Empty(relation.parentObject.id)) {
            if (relation.parentObject.generation || !Empty(relation.parentBone) || relation.parentBoneIndex != UINT32_MAX)
                return MMS_E_FAILED;
        } else if (!list.models || !Same(relation.parentObject, model.object) || relation.parentBoneIndex >= 2 ||
                !Same(relation.parentBone, boneIds[relation.parentBoneIndex])) return MMS_E_FAILED;
        next.relations.push_back(relation);
        if (removed) {
            // Deletion can legitimately detach registered parent keys. Do not
            // rebase the original key evidence from that temporary state.
            next.keys.emplace_back();
            continue;
        }
        Motion source{p.evaluation};
        const MmsEvaluationSourceQueryV1 query{Header<MmsEvaluationSourceQueryV1>(), row.object,
            16u * 1024u * 1024u, 0, 0};
        if (auto r = p.evaluation.createAccessoryMotionSource(p.evaluation.context, &query, &source.handle)) return r;
        MmsAccessoryMotionSourceInfoV1 info{};
        if (auto r = p.evaluation.describeAccessoryMotion(p.evaluation.context, source.handle, &info)) return r;
        if (!Valid(info) || !Same(info.object, row.object) || info.keyCount > maximumKeys || !info.sceneGeneration)
            return MMS_E_FAILED;
        if (next.sceneGeneration && next.sceneGeneration != info.sceneGeneration) return MMS_E_STALE;
        next.sceneGeneration = info.sceneGeneration;
        auto& keys = next.keys.emplace_back(info.keyCount);
        // Respect the public read budget instead of assuming one unbounded read.
        for (unsigned first = 0; first < info.keyCount;) {
            const auto count = (info.keyCount - first > MMS_MOTION_MAX_KEYS_PER_READ)
                ? MMS_MOTION_MAX_KEYS_PER_READ : info.keyCount - first;
            if (auto r = p.evaluation.readAccessoryMotionKeys(p.evaluation.context, source.handle,
                    first, count, keys.data() + first)) return r;
            first += count;
        }
        for (auto& key : keys) if (!Valid(key) || !Valid(key.pose)) return MMS_E_FAILED;
    }
    out = std::move(next);
    return MMS_OK;
}
MmsResult Fail(Probe& p, const char* message) {
    if (p.host.log) p.host.log(p.host.context, 2, {message, std::strlen(message)});
    return MMS_E_CONFLICT;
}
bool SameChildren(const Evidence& a, const Evidence& b) {
    if (a.objects.size() != b.objects.size()) return false;
    for (size_t i = 0; i < a.objects.size(); ++i) if (!Same(a.objects[i], b.objects[i])) return false;
    return true;
}
bool KeysAtRestoredParent(Probe& p, const Evidence& now) {
    const auto& original = p.beforeRemoval;
    if (!SameChildren(original, now) || !Same(original.model.id, now.model.id) ||
            !now.model.generation || original.sceneGeneration != now.sceneGeneration ||
            original.keys.size() != now.keys.size()) return false;
    for (size_t child = 0; child < original.keys.size(); ++child) {
        if (original.keys[child].size() != now.keys[child].size()) return false;
        for (size_t key = 0; key < original.keys[child].size(); ++key) {
            auto expected = original.keys[child][key];
            if (Same(expected.pose.parentModel, original.model)) expected.pose.parentModel = now.model;
            if (std::memcmp(&expected, &now.keys[child][key], sizeof(expected))) {
                const auto* wanted = reinterpret_cast<const unsigned char*>(&expected);
                const auto* actual = reinterpret_cast<const unsigned char*>(&now.keys[child][key]);
                size_t byte = 0;
                while (byte < sizeof(expected) && wanted[byte] == actual[byte]) ++byte;
                char line[400]{};
                std::snprintf(line, sizeof(line),
                    "facade-parent-write-membership key mismatch child=%zu key=%zu byte=%zu expected=%u actual=%u oldGeneration=%llu currentGeneration=%llu",
                    child, key, byte, unsigned(wanted[byte]), unsigned(actual[byte]),
                    static_cast<unsigned long long>(original.model.generation),
                    static_cast<unsigned long long>(now.model.generation));
                Fail(p, line);
                return false;
            }
        }
    }
    return true;
}
MmsResult Membership(Probe& p, WPARAM stage, const Evidence& now) {
    if (stage == 4) {
        if (p.membershipReady || !p.baselineReady || now.objects.size() != 2 || !SameKeys(p.baseline, now))
            return Fail(p, "facade-parent-write-membership original checkpoint changed or not a two-accessory scene");
        p.beforeRemoval = now;
        p.restoredModel = now.model;
        p.restorations = 0; p.removalObserved = false; p.membershipReady = true;
        return MMS_OK;
    }
    if (!p.membershipReady || !SameChildren(p.beforeRemoval, now))
        return Fail(p, "facade-parent-write-membership child identity/generation changed");
    if (stage == 5) {
        if (p.removalObserved || !Empty(now.model.id))
            return Fail(p, "facade-parent-write-membership parent deletion was not newly observed");
        for (const auto& relation : now.relations)
            if (!Empty(relation.parentObject.id) || relation.parentObject.generation ||
                    !Empty(relation.parentBone) || relation.parentBoneIndex != UINT32_MAX)
                return Fail(p, "facade-parent-write-membership removed parent did not detach both retained children");
        p.removalObserved = true;
        return MMS_OK;
    }
    if (!Same(now.model.id, p.beforeRemoval.model.id) ||
            !Same(now.bones[0], p.beforeRemoval.bones[0]) || !Same(now.bones[1], p.beforeRemoval.bones[1]))
        return Fail(p, "facade-parent-write-membership restored parent or stable bones changed identity");
    if (stage == 6) {
        if (!p.removalObserved || !now.model.generation ||
                now.model.generation == p.beforeRemoval.model.generation ||
                now.model.generation == p.restoredModel.generation)
            return Fail(p, "facade-parent-write-membership Undo did not restore the original model with a fresh generation");
    } else if (stage == 7) {
        if (p.removalObserved || !p.restorations || !Same(now.model, p.restoredModel))
            return Fail(p, "facade-parent-write-membership older batch replay changed the validated restored model reference");
    } else return MMS_E_ARGUMENT;
    if (!KeysAtRestoredParent(p, now))
        return Fail(p, "facade-parent-write-membership registered key payload differs after exact expected-parent-reference refresh");
    if (stage == 6) {
        p.restoredModel = now.model;
        p.removalObserved = false;
        ++p.restorations;
    }
    return MMS_OK;
}
MmsResult Read(Probe& p, WPARAM stage) noexcept {
    ClearProbeProperties(p.window);
    return Boundary([&]() -> MmsResult {
        if (GetCurrentThreadId() != p.thread) return MMS_E_THREAD;
        if (!p.started || p.closing) return MMS_E_NOT_READY;
        if (p.reading || p.starting) return MMS_E_BUSY;
        if (stage > 8) return MMS_E_ARGUMENT;
        Flag guard(p.reading);
        Evidence now;
        if (auto r = Capture(p, now, stage == 5)) return r;
        const bool exact = p.baselineReady && SameKeys(now, p.baseline);
        const bool refsChanged = p.baselineReady && !SameObjects(now, p.baseline);
        // 0: observe; 1: checkpoint; 2: exact keys in the same scene;
        // 3: after Open require new references, then checkpoint a new scene.
        if (stage == 2 && (!p.baselineReady || !exact)) return MMS_E_CONFLICT;
        if (stage == 3 && (!p.baselineReady || !refsChanged || now.sceneGeneration == p.baseline.sceneGeneration))
            return MMS_E_CONFLICT;
        if (stage >= 4 && stage <= 7) if (auto r = Membership(p, stage, now)) return r;
        if (stage == 8) if (auto r = WriteKeyEvidence(now)) return r;
        Set(p.window, L"Count", now.objects.size());
        Set(p.window, L"Models", Empty(now.model.id) ? 0 : 1);
        Set(p.window, L"ModelIdLo", now.model.id.lo);
        Set(p.window, L"ModelIdHi", now.model.id.hi);
        Set(p.window, L"ModelGeneration", now.model.generation);
        Set(p.window, L"SceneGeneration", now.sceneGeneration);
        Set(p.window, L"KeysExact", exact ? 1 : 0);
        Set(p.window, L"ReferencesChanged", refsChanged ? 1 : 0);
        Set(p.window, L"KeysCaptured", stage == 5 ? 0 : 1);
        Set(p.window, L"RestoredKeysExact", stage == 6 || stage == 7 ? 1 : 0);
        Set(p.window, L"Restorations", p.restorations);
        for (unsigned i = 0; i < now.objects.size() && i < 2; ++i) {
            const auto& rel = now.relations[i];
            const auto& ref = now.objects[i];
            Set(p.window, i ? L"Parent1" : L"Parent0", Empty(rel.parentObject.id) ? 0 : 1);
            Set(p.window, i ? L"Bone1" : L"Bone0", Empty(rel.parentObject.id) ? 0 : rel.parentBoneIndex + 1);
            Set(p.window, i ? L"Keys1" : L"Keys0", now.keys[i].size());
            Set(p.window, i ? L"Generation1" : L"Generation0", ref.generation);
            Set(p.window, i ? L"Id1Lo" : L"Id0Lo", ref.id.lo);
            Set(p.window, i ? L"Id1Hi" : L"Id0Hi", ref.id.hi);
        }
        if (stage == 1 || stage == 3) {
            p.baseline = std::move(now); p.baselineReady = true;
            p.beforeRemoval = {}; p.restoredModel = {};
            p.membershipReady = false; p.removalObserved = false; p.restorations = 0;
        }
        Set(p.window, L"Status", 1); // Publish success last; failed reads never reuse prior output.
        return MMS_OK;
    });
}
LRESULT CALLBACK Window(HWND window, UINT message, WPARAM wp, LPARAM lp) noexcept {
    auto* p = reinterpret_cast<Probe*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        p = static_cast<Probe*>(reinterpret_cast<const CREATESTRUCTW*>(lp)->lpCreateParams);
        if (!p) return FALSE;
        SetLastError(0);
        if (!SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(p)) && GetLastError()) return FALSE;
        p->window = window;
    }
    if (p && p->message && message == p->message) return Read(*p, wp);
    if (message == WM_NCDESTROY) {
        ClearProbeProperties(window); SetWindowLongPtrW(window, GWLP_USERDATA, 0);
        if (p && p->window == window) p->window = nullptr;
    }
    return DefWindowProcW(window, message, wp, lp);
}
MmsResult MMS_CALL Create(const MmsHostV1* host, const MmsCreateInfoV1* info, void** out) noexcept {
    return Boundary([&]() -> MmsResult {
        if (!host || !info || !out || !host->queryService) return MMS_E_ARGUMENT;
        if (!Valid(*host) || !Valid(*info)) return MMS_E_VERSION;
        auto* p = new Probe; p->host = *host; *out = p; return MMS_OK;
    });
}
MmsResult MMS_CALL Start(void* instance) noexcept {
    return Boundary([&]() -> MmsResult {
        if (!instance) return MMS_E_ARGUMENT;
        auto& p = *static_cast<Probe*>(instance);
        if (GetCurrentThreadId() != p.thread) return MMS_E_THREAD;
        if (p.closing) return MMS_E_NOT_READY;
        if (p.starting || p.reading) return MMS_E_BUSY;
        if (p.started) return MMS_OK;
        Flag guard(p.starting);
        constexpr char scene[] = "mms.scene", evaluation[] = "mms.scene.evaluate";
        if (auto r = p.host.queryService(p.host.context, {scene, sizeof(scene)-1}, 1, 0, sizeof(p.scene), &p.scene)) return r;
        if (auto r = p.host.queryService(p.host.context, {evaluation, sizeof(evaluation)-1}, 1, 0,
                sizeof(p.evaluation), &p.evaluation)) return r;
        if (!Valid(p.scene) || !Valid(p.evaluation)) return MMS_E_VERSION;
        if (!p.scene.describeLiveObjects || !p.scene.readLiveObjects || !p.scene.readAccessoryAttachment ||
                !p.scene.acquire || !p.scene.readChannel || !p.scene.release ||
                !p.evaluation.createAccessoryMotionSource || !p.evaluation.describeAccessoryMotion ||
                !p.evaluation.readAccessoryMotionKeys || !p.evaluation.release) return MMS_E_UNSUPPORTED;
        p.message = RegisterWindowMessageW(readMessage);
        if (!p.message || !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(&Window), &p.module)) return MMS_E_FAILED;
        WNDCLASSEXW type{}; type.cbSize = sizeof(type); type.lpfnWndProc = Window;
        type.hInstance = p.module; type.lpszClassName = probeClass;
        if (!RegisterClassExW(&type)) return MMS_E_CONFLICT;
        p.registered = true;
        p.window = CreateWindowExW(0, probeClass, L"Facade parent write independent observer", 0,
            0, 0, 0, 0, HWND_MESSAGE, nullptr, p.module, &p);
        if (!p.window) return MMS_E_FAILED;
        p.started = true; return MMS_OK;
    });
}
void MMS_CALL Event(void* instance, const MmsEventV1* event) noexcept {
    if (!instance || !event || !Valid(*event)) return;
    auto& p = *static_cast<Probe*>(instance);
    if (GetCurrentThreadId() == p.thread && event->kind == MMS_EVENT_UI_CLOSING) { p.closing = true; ClearProbeProperties(p.window); }
}
MmsResult MMS_CALL Stop(void* instance) noexcept {
    return Boundary([&]() -> MmsResult {
        if (!instance) return MMS_E_ARGUMENT;
        auto& p = *static_cast<Probe*>(instance);
        if (GetCurrentThreadId() != p.thread) return MMS_E_THREAD;
        if (p.reading || p.starting) return MMS_E_BUSY;
        p.started = false; p.closing = true; ClearProbeProperties(p.window);
        if (p.window && !DestroyWindow(p.window)) return MMS_E_BUSY;
        if (p.registered && !UnregisterClassW(probeClass, p.module) && GetLastError() != ERROR_CLASS_DOES_NOT_EXIST)
            return MMS_E_BUSY;
        p.registered = false; p.scene = {}; p.evaluation = {}; p.baseline = {};
        return MMS_OK;
    });
}
void MMS_CALL Destroy(void* instance) noexcept { if (instance && Stop(instance) == MMS_OK) delete static_cast<Probe*>(instance); }
}
extern "C" MmsResult MMS_CALL MMSPluginGetApi(std::uint32_t major, std::uint32_t minor,
        std::uint32_t bytes, MmsPluginApiV1* out) {
    if (!out || bytes < sizeof(*out)) return MMS_E_ARGUMENT;
    if (major != 1 || minor) return MMS_E_VERSION;
    *out = {Header<MmsPluginApiV1>(), Create, Start, Event, Stop, Destroy};
    return MMS_OK;
}

#else
#include <mmsystem.h>
#define MMDPLUGIN_D3DX9_HOOK
#include MMS_MMD_REFERENCE_HEADER
#pragma comment(linker, "/NODEFAULTLIB:MMDPlugin")

namespace {
static_assert(offsetof(mmp::MMDAccessoryData, follow_model) == 0x240);
static_assert(offsetof(mmp::MMDAccessoryData, follow_bone) == 0x244);
// Keep the real reference inline getter recognizable to the normal legacy loader.
__declspec(noinline) mmp::MMDMainData* Root() { return mmp::getMMDMainData(); }
void Log(unsigned action, const char* phase) noexcept {
    wchar_t path[32768]{};
    const auto length = GetEnvironmentVariableW(L"MMS_TEST_PARENT_WRITE_LOG", path, 32768);
    if (!length || length >= 32768) return;
    const auto file = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    char line[160]{};
    const auto count = sprintf_s(line, "action=%u phase=%s thread=%lu\r\n", action, phase, GetCurrentThreadId());
    DWORD written = 0;
    if (count > 0) { WriteFile(file, line, static_cast<DWORD>(count), &written, nullptr); FlushFileBuffers(file); }
    CloseHandle(file);
}
struct Public {
    std::uint32_t (__cdecl* accessoryId)(int) = nullptr;
    int (__cdecl* modelCount)() = nullptr;
    std::uint32_t (__cdecl* modelId)(int) = nullptr;
    int (__cdecl* boneCount)(int) = nullptr;
    BOOL (WINAPI* attachment)(std::uint64_t, std::uint64_t*, int*) = nullptr;
    bool Resolve() {
        const auto m = GetModuleHandleW(L"MMDFacade.dll");
        if (!m) return false;
#define RESOLVE(field, name) field = reinterpret_cast<decltype(field)>(GetProcAddress(m, name))
        RESOLVE(accessoryId, "ExpGetAcsID"); RESOLVE(modelCount, "ExpGetPmdNum");
        RESOLVE(modelId, "ExpGetPmdID"); RESOLVE(boneCount, "ExpGetPmdBoneNum");
        RESOLVE(attachment, "GetAcsAttachedPmd");
#undef RESOLVE
        return accessoryId && modelCount && modelId && boneCount && attachment;
    }
};
struct Writer final : MMDPluginDLL4 {
    const DWORD thread = GetCurrentThreadId();
    UINT read = RegisterWindowMessageW(readMessage), unowned = RegisterWindowMessageW(editMessage);
    UINT ready = RegisterWindowMessageW(readyMessage);
    UINT base = 0;
    HWND window = nullptr;
    HMENU menu = nullptr;
    bool closing = false, busy = false;
    const char* getPluginTitle() const override { return "Facade ordinary parent batch writer"; }
    void start() override {
        const auto module = GetModuleHandleW(L"MMDFacade.dll");
        auto getWindow = reinterpret_cast<HWND(__cdecl*)()>(GetProcAddress(module, "getHWND"));
        auto reserve = reinterpret_cast<bool(__cdecl*)(int,int)>(GetProcAddress(module, "reserveWM_APP_ID"));
        if (!module || !getWindow || !reserve || !read || !unowned || !ready) throw std::runtime_error("public legacy exports missing");
        window = getWindow();
        if (!MainWindow(window, thread)) throw std::runtime_error("not the ordinary main window");
        menu = GetMenu(window);
        if (!menu) throw std::runtime_error("main menu missing");
        for (UINT candidate = WM_APP + 0x1900; candidate + ActionCount < 0xc000; candidate += ActionCount)
            if (reserve(candidate, candidate + ActionCount - 2)) { base = candidate; break; }
        if (!base) throw std::runtime_error("cannot reserve writer commands");
        // These are real menu items, owned by this legacy package's reservation.
        for (unsigned action = 1; action < ActionCount; ++action) {
            wchar_t label[80]{}; swprintf_s(label, L"Parent batch probe %u", action);
            if (!AppendMenuW(menu, MF_STRING, base + action - 1, label)) throw std::runtime_error("append writer menu");
        }
        DrawMenuBar(window); Log(0, "started");
        // Publish readiness only from a queued notification after start() and
        // its host scene scope have returned. A synchronous external reader
        // must not reenter native capture while ordinary legacy startup pumps.
        if (!PostMessageW(window, ready, 0, 0)) throw std::runtime_error("queue writer readiness");
    }
    void stop() override {
        if (closing) return;
        closing = true;
        if (window && MainWindow(window, thread)) {
            ClearProbeProperties(window); RemovePropW(window, commandProperty);
            if (menu && IsMenu(menu) && base)
                for (unsigned action = 1; action < ActionCount; ++action) DeleteMenu(menu, base + action - 1, MF_BYCOMMAND);
        }
        window = nullptr; menu = nullptr; Log(0, "stopped");
    }
    ~Writer() override { stop(); }
    void Read() {
        ClearProbeProperties(window);
        Public api;
        if (!api.Resolve()) return;
        const auto models = api.modelCount();
        if (models < 0 || models > 1) return;
        unsigned count = 0;
        for (unsigned i = 0; i < 2; ++i) {
            const auto child = api.accessoryId(static_cast<int>(i));
            if (!child) break;
            std::uint64_t parent = UINT64_MAX; int bone = -2;
            const auto bound = api.attachment(child, &parent, &bone);
            if (api.accessoryId(static_cast<int>(i)) != child) return;
            unsigned parentOrdinal = 0, boneOrdinal = 0;
            if (!parent) { if (bound != FALSE || bone != -1) return; }
            else {
                if (!bound || parent > UINT32_MAX || bone < 0) return;
                unsigned matches = 0;
                for (int m = 0; m < models; ++m) if (api.modelId(m) == parent) {
                    const auto bones = api.boneCount(m);
                    if (bones <= bone) return;
                    parentOrdinal = m + 1; boneOrdinal = bone + 1; ++matches;
                }
                if (matches != 1) return;
            }
            Set(window, i ? L"Parent1" : L"Parent0", parentOrdinal);
            Set(window, i ? L"Bone1" : L"Bone0", boneOrdinal); ++count;
        }
        Set(window, L"Models", models); Set(window, L"Count", count); Set(window, L"Status", 1);
    }
    std::pair<bool,LRESULT> Edit(unsigned action) {
        if (!action || action >= ActionCount) return {false, 0};
        Log(action, "entered");
        auto* root = Root();
        if (!root) throw std::runtime_error("real reference getter unavailable");
        mmp::MMDAccessoryData* accessories[2]{};
        unsigned count = 0; int model = -1;
        for (unsigned i = 0; i < 255; ++i) {
            if (root->model_data[i]) { if (model != -1) throw std::runtime_error("fixture has multiple models"); model = int(i); }
            if (root->object_list[i] && count < 2)
                accessories[count++] = static_cast<mmp::MMDAccessoryData*>(root->object_list[i]);
        }
        if (count != 2 || model < 0) throw std::runtime_error("fixture requires two real accessories and a model");
        if (action != NoOp) {
            accessories[0]->follow_model = model;
            accessories[0]->follow_bone = action == Bind10 ? 1 : 0;
            accessories[1]->follow_model = model;
            accessories[1]->follow_bone = action == Bind10 ? 0 : 1;
        } else {
            // Volatile reads/writes make the no-op attempt explicit in this image.
            for (auto accessory : accessories) {
                const auto parent = *static_cast<volatile int*>(&accessory->follow_model);
                const auto bone = *static_cast<volatile int*>(&accessory->follow_bone);
                accessory->follow_model = parent; accessory->follow_bone = bone;
            }
        }
        if (action == BadBone) accessories[1]->follow_bone = INT_MAX;
        if (action == BadParent) accessories[1]->follow_model = INT_MAX;
        if (action == MixedCamera) root->camera_pos.x += 17.0f;
        if (action == MixedPose) accessories[1]->pos_x += 11.0f;
        if (action == MixedPointer) {
            for (unsigned i = 0; i < 255; ++i) if (root->object_list[i] == accessories[1]) { root->object_list[i] = nullptr; break; }
        }
        Log(action, "two-mirror-rows-written");
        if (action == Throw) throw std::runtime_error("parent writer abort after both mirror edits");
        if (action == Unhandled) return {false, 0}; // Public callback cancellation: decline ownership of the result.
        return {true, 0x6a00 + action};
    }
    std::pair<bool,LRESULT> WndProc(HWND hwnd, UINT message, WPARAM wp, LPARAM lp) override {
        if (closing || busy || GetCurrentThreadId() != thread || hwnd != window || !MainWindow(hwnd, thread)) return {false, 0};
        if (message == ready && !wp && !lp) {
            if (!SetPropW(window, commandProperty, reinterpret_cast<HANDLE>(std::uintptr_t(base)))) throw std::bad_alloc();
            Log(0, "ready");
            return {true, 0};
        }
        const bool observe = message == read;
        const bool own = message == WM_COMMAND && !HIWORD(wp) && !lp && base &&
            LOWORD(wp) >= base && LOWORD(wp) < base + ActionCount - 1;
        if (!observe && !own && message != unowned) return {false, 0};
        Flag guard(busy);
        if (observe) { Read(); return {true, 0}; }
        return Edit(own ? unsigned(LOWORD(wp) - base + 1) : unsigned(wp));
    }
};
}
extern "C" __declspec(dllexport) int version() { return 4; }
extern "C" __declspec(dllexport) MMDPluginDLL4* create4(IDirect3DDevice9*) { return new Writer; }
extern "C" __declspec(dllexport) void destroy4(MMDPluginDLL4* value) { delete value; }
#endif
