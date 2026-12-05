#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <mms/edit.h>
#include <mms/scene.h>
#include <mms/storage.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <memory>
#include <new>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#pragma comment(linker, "/EXPORT:MMSPluginGetApi")
namespace {
template<class T> MmsHeader Header() { return {sizeof(T), 1, 0}; }
template<class T> MmsSpan Span(const T* p, size_t n = 1) { return {p, n, sizeof(T), 1}; }
MmsString Text(const std::string& s) { return {s.data(), s.size()}; }
constexpr wchar_t WindowClass[] = L"MMSOrdinaryMotionTransactionProbe";
constexpr UINT Command = WM_APP + 0x17c;
constexpr int Frame = 12;
constexpr size_t LargeStateBytes = 8 * 1024 * 1024;
enum Action { Empty = 1, InvalidRow, PrepareFailure, Apply, Applied, StaleSource, Budget, Worker,
              StaleRevision = 11, ParticipantBudget };

struct Plugin {
    MmsHostV1 host{};
    MmsEditApiV1 edit{};
    MmsSceneApiV1 scene{};
    MmsEvaluationApiV1 eval{};
    std::string id;
    HWND window{};
    HINSTANCE module{};
    MmsHandle provider{}, heldBone{};
    int value{}, loading{}, pending{}, status{}, serial{}, cancels{}, commits{};
    std::array<std::vector<MmsBoneMotionKeyV1>, 2> baselineBones;
    std::array<std::vector<MmsMorphMotionKeyV1>, 2> baselineMorphs;
    void Log(const std::string& s) const { host.log(host.context, 1, Text("transaction-test " + s)); }
};

void Check(MmsResult observed, MmsResult expected, const char* what) {
    if (observed != expected)
        throw std::runtime_error(std::string(what) + " actual=" + std::to_string(observed) +
                                 " expected=" + std::to_string(expected));
}
void Require(bool ok, const char* what) { if (!ok) throw std::runtime_error(what); }

struct Scene {
    Plugin& p;
    MmsSnapshotV1 snapshot{};
    std::array<MmsObjectRef, 2> models{};
    explicit Scene(Plugin& owner) : p(owner) {}
    ~Scene() { if (snapshot.handle) p.scene.release(p.scene.context, snapshot.handle); }
    void Capture() {
        MmsSceneQueryV1 query{Header<MmsSceneQueryV1>()};
        query.flags = MMS_SCENE_CURRENT_TIME;
        Check(p.scene.acquire(p.scene.context, &query, &snapshot), MMS_OK, "scene acquire");
        MmsSpan objects{};
        Check(p.scene.objects(p.scene.context, snapshot.handle, &objects), MMS_OK, "objects");
        Require(objects.stride == sizeof(MmsObjectV1), "object stride");
        std::array<bool, 2> found{};
        const auto entries = static_cast<const MmsObjectV1*>(objects.data);
        for (size_t i = 0; i != objects.count; ++i) {
            const auto& o = entries[i];
            if (o.kind != MMS_OBJECT_MODEL) continue;
            std::string path(o.sourcePath.data, size_t(o.sourcePath.bytes));
            auto pos = path.find_last_of("/\\");
            if (pos != std::string::npos) path.erase(0, pos + 1);
            const int row = path == "slot-A.pmx" ? 0 : path == "slot-B.pmx" ? 1 : -1;
            Require(row >= 0 && !found[row], "unexpected or duplicate model");
            found[row] = true;
            models[row] = o.object;
        }
        Require(found[0] && found[1], "expected both PMX slots");
    }
};

struct Motion {
    Plugin& p;
    MmsHandle bone{}, morph{};
    MmsBoneMotionTrackV1 boneTrack{};
    MmsMorphMotionTrackV1 morphTrack{};
    std::vector<MmsBoneMotionKeyV1> boneKeys;
    std::vector<MmsMorphMotionKeyV1> morphKeys;
    explicit Motion(Plugin& owner) : p(owner) {}
    ~Motion() {
        if (bone) p.eval.release(p.eval.context, bone);
        if (morph) p.eval.release(p.eval.context, morph);
    }
    void Capture(MmsObjectRef model) {
        const MmsEvaluationSourceQueryV1 q{Header<MmsEvaluationSourceQueryV1>(), model};
        auto& e = p.eval;
        Check(e.createBoneMotionSource(e.context, &q, &bone), MMS_OK, "bone source");
        Check(e.createMorphMotionSource(e.context, &q, &morph), MMS_OK, "morph source");
        Check(e.boneMotionTrackAt(e.context, bone, 0, &boneTrack), MMS_OK, "root track");
        Check(e.morphMotionTrackAt(e.context, morph, 0, &morphTrack), MMS_OK, "morph track");
        if (morphTrack.flags & MMS_MOTION_MORPH_BASE)
            Check(e.morphMotionTrackAt(e.context, morph, 1, &morphTrack), MMS_OK, "editable morph track");
        boneKeys.resize(boneTrack.keyCount);
        morphKeys.resize(morphTrack.keyCount);
        Check(e.readBoneMotionKeys(e.context, bone, boneTrack.firstKey, boneTrack.keyCount, boneKeys.data()),
              MMS_OK, "bone keys");
        Check(e.readMorphMotionKeys(e.context, morph, morphTrack.firstKey, morphTrack.keyCount, morphKeys.data()),
              MMS_OK, "morph keys");
        Require(!boneKeys.empty() && boneKeys.front().frame == 0 &&
                !morphKeys.empty() && morphKeys.front().frame == 0, "frame-zero anchors");
    }
    void Verify(int slot, bool applied) const {
        const size_t count = applied ? 2 : 1;
        Require(boneKeys.size() == count && morphKeys.size() == count, "bone or morph key count");
        if (applied) {
            Require(boneKeys[1].frame == Frame && boneKeys[1].position[0] == (slot ? 7.0 : 2.0),
                    "stored bone frame or displacement");
            Require(morphKeys[1].frame == Frame && morphKeys[1].weight == (slot ? .7f : .2f),
                    "stored morph frame or weight");
        }
        if (!applied && p.baselineBones[slot].empty()) {
            p.baselineBones[slot] = boneKeys;
            p.baselineMorphs[slot] = morphKeys;
        }
        if (!p.baselineBones[slot].empty()) {
            Require(std::memcmp(&boneKeys.front(), p.baselineBones[slot].data(), sizeof(MmsBoneMotionKeyV1)) == 0,
                    "pre-existing bone key changed");
            Require(std::memcmp(&morphKeys.front(), p.baselineMorphs[slot].data(), sizeof(MmsMorphMotionKeyV1)) == 0,
                    "pre-existing morph key changed");
        }
        p.Log("slot=" + std::to_string(slot) + " boneKeys=" + std::to_string(boneKeys.size()) +
              " morphKeys=" + std::to_string(morphKeys.size()) + " lastFrame=" + std::to_string(boneKeys.back().frame) +
              " lastX=" + std::to_string(boneKeys.back().position[0]) + " lastWeight=" + std::to_string(morphKeys.back().weight) +
              " state=" + std::to_string(p.value));
    }
};

struct Candidate {
    Plugin& p; int before, after; bool fail;
    std::vector<char> paddedBefore, paddedAfter;
};
void Join(Plugin& p, MmsHandle tx, bool fail, bool largeState = false) {
    auto value = std::make_unique<Candidate>(Candidate{p, p.value, 37, fail});
    if (largeState) {
        value->paddedBefore.resize(LargeStateBytes);
        value->paddedAfter.resize(LargeStateBytes);
        std::memcpy(value->paddedBefore.data(), &value->before, sizeof(int));
        std::memcpy(value->paddedAfter.data(), &value->after, sizeof(int));
    }
    MmsTransactionParticipantV1 part{Header<MmsTransactionParticipantV1>(), value.get(), Text(p.id)};
    part.prepare = [](void* c) -> MmsResult { return static_cast<Candidate*>(c)->fail ? MMS_E_FAILED : MMS_OK; };
    part.commit = [](void* c) {
        std::unique_ptr<Candidate> v(static_cast<Candidate*>(c));
        v->p.value = v->after; ++v->p.commits;
    };
    part.cancel = [](void* c) {
        std::unique_ptr<Candidate> v(static_cast<Candidate*>(c)); ++v->p.cancels;
    };
    part.getUndoState = [](void* c, MmsBytes* before, MmsBytes* after, uint32_t* schema, MmsHandle* lease) {
        auto& v = *static_cast<Candidate*>(c);
        if (v.paddedBefore.empty()) {
            *before = {&v.before, sizeof(int)}; *after = {&v.after, sizeof(int)}; *schema = 1;
        } else {
            *before = {v.paddedBefore.data(), v.paddedBefore.size()};
            *after = {v.paddedAfter.data(), v.paddedAfter.size()}; *schema = 2;
        }
        *lease = 1; return MMS_OK;
    };
    part.releaseUndoState = [](void*, MmsHandle) {};
    Check(p.edit.join(p.edit.context, tx, &part), MMS_OK, "join serialized participant");
    value.release();
}

void Run(Plugin& p, int action) {
    Scene scene(p);
    scene.Capture();
    Motion motion[]{Motion(p), Motion(p)};
    for (int i = 0; i != 2; ++i) motion[i].Capture(scene.models[i]);
    if (action == Empty || action == Applied) {
        for (int i = 0; i != 2; ++i) motion[i].Verify(i, action == Applied);
        Require(p.value == (action == Applied ? 37 : 0), "serialized participant value");
        p.Log("observed frame 12, " + std::string(action == Applied ?
              "A=(2,0.2) B=(7,0.7) plugin=37" : "A=absent B=absent plugin=0"));
        return;
    }
    auto& edit = p.edit;
    if (action == Worker || action == StaleRevision) {
        MmsHandle sentinel = 0x1234;
        MmsResult result{};
        if (action == Worker) {
            std::thread other([&]{ result = edit.begin(edit.context, {"Edit probe", 10}, scene.snapshot.sceneRevision, &sentinel); });
            other.join();
        } else {
            result = edit.begin(edit.context, {"Edit probe", 10}, scene.snapshot.sceneRevision + 1, &sentinel);
        }
        p.Log("beginResult=" + std::to_string(result) + " sceneRevision=" + std::to_string(scene.snapshot.sceneRevision));
        Check(result, action == Worker ? MMS_E_THREAD : MMS_E_STALE, "rejected begin");
        Require(sentinel == 0x1234, "rejected begin modified handle");
        return;
    }
    MmsHandle tx{};
    Check(edit.begin(edit.context, {"Edit probe", 10}, scene.snapshot.sceneRevision, &tx), MMS_OK, "ordinary queued begin");
    struct Cancel {
        MmsEditApiV1& edit; MmsHandle tx;
        ~Cancel() { if (tx) edit.cancel(edit.context, tx); }
    } guard{edit, tx};
    MmsBoneMotionKeyV1 bones[2]{};
    MmsMorphMotionKeyV1 morphs[2]{};
    MmsBoneMotionTrackEditV1 boneTracks[2]{};
    MmsMorphMotionTrackEditV1 morphTracks[2]{};
    MmsBoneMotionBatchModelV1 boneRows[2]{};
    MmsMorphMotionBatchModelV1 morphRows[2]{};
    for (int i = 0; i != 2; ++i) {
        auto& m = motion[i];
        bones[i] = m.boneKeys.front();
        bones[i].frame = Frame;
        bones[i].position[0] = i ? 7.0 : 2.0;
        morphs[i] = m.morphKeys.front();
        morphs[i].frame = Frame;
        morphs[i].weight = i ? .7f : .2f;
        boneTracks[i] = {m.boneTrack.bone, Span(&bones[i])};
        morphTracks[i] = {m.morphTrack.morph, Span(&morphs[i])};
        boneRows[i] = {m.bone, {Header<MmsBoneMotionReplaceV1>(), Frame, Frame, Span(&boneTracks[i])}};
        morphRows[i] = {m.morph, {Header<MmsMorphMotionReplaceV1>(), Frame, Frame, Span(&morphTracks[i])}};
    }
    if (action == InvalidRow) morphs[1].frame = Frame + 1;
    if (action == StaleSource) {
        Require(p.heldBone != 0, "missing pre-edit capture");
        boneRows[1].source = p.heldBone;
    }
    const MmsMotionBatchV1 batch{Header<MmsMotionBatchV1>(), Span(boneRows, 2), Span(morphRows, 2)};
    const int cancels = p.cancels, commits = p.commits;
    if (action == Budget) Join(p, tx, false);
    const auto result = edit.stageMotionBatch(edit.context, tx, &batch);
    p.Log("stageResult=" + std::to_string(result) + " sceneRevision=" + std::to_string(scene.snapshot.sceneRevision));
    if (action == InvalidRow || action == StaleSource) {
        Check(result, action == InvalidRow ? MMS_E_ARGUMENT : MMS_E_STALE, "whole batch rejected");
        return;
    }
    if (action == Budget) {
        Check(result, MMS_E_MEMORY, "mixed batch rejected by native planning budget");
        edit.cancel(edit.context, tx);
        guard.tx = 0;
        Require(p.cancels == cancels + 1 && p.commits == commits, "staging rejection cancellation");
        p.Log("cancelled after budget rejection cancels=" + std::to_string(p.cancels) +
              " commits=" + std::to_string(p.commits));
        return;
    }
    Check(result, MMS_OK, "mixed staging");
    Join(p, tx, action == PrepareFailure, action == ParticipantBudget);
    const auto prepared = edit.prepare(edit.context, tx);
    p.Log("prepareResult=" + std::to_string(prepared) + " cancels=" + std::to_string(p.cancels) +
          " commits=" + std::to_string(p.commits));
    if (action == PrepareFailure || action == ParticipantBudget) {
        Check(prepared, action == PrepareFailure ? MMS_E_FAILED : MMS_E_MEMORY, "failed preparation");
        Require(p.cancels == cancels + 1 && p.commits == commits, "candidate rollback");
        return;
    }
    Check(prepared, MMS_OK, "prepare");
    Check(edit.commit(edit.context, tx), MMS_OK, "commit");
    guard.tx = 0;
    Require(p.commits == commits + 1, "commit callback");
    p.heldBone = motion[1].bone;
    motion[1].bone = 0;
}

LRESULT CALLBACK Window(HWND w, UINT msg, WPARAM op, LPARAM param) {
    if (msg == WM_NCCREATE) SetWindowLongPtrW(w, GWLP_USERDATA,
        reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(param)->lpCreateParams));
    if (msg != Command) return DefWindowProcW(w, msg, op, param);
    auto& p = *reinterpret_cast<Plugin*>(GetWindowLongPtrW(w, GWLP_USERDATA));
    if (op == 0) return p.serial;
    if (op == 9) return p.status;
    if (op == 10) {
        MmsHandle handle = 0x2345;
        const auto result = p.edit.begin(p.edit.context, {"unauthorized", 12}, 1, &handle);
        return handle == 0x2345 ? result : MMS_E_FAILED;
    }
    if (p.pending || op > ParticipantBudget) return MMS_E_BUSY;
    p.pending = int(op);
    const auto run = [](void* ctx) {
        auto& p = *static_cast<Plugin*>(ctx);
        try { Run(p, p.pending); p.status = MMS_OK; }
        catch (const std::exception& e) { p.Log(e.what()); p.status = MMS_E_FAILED; }
        p.Log("action=" + std::to_string(p.pending) + " result=" + std::to_string(p.status));
        p.pending = 0; ++p.serial;
    };
    const auto cancel = [](void* ctx) {
        auto& p = *static_cast<Plugin*>(ctx); p.status = MMS_E_CANCELLED; p.pending = 0; ++p.serial;
    };
    MmsHandle ticket{};
    const auto r = p.host.enqueueUi(p.host.context, run, cancel, &p, &ticket);
    if (r) p.pending = 0;
    return r;
}

MmsResult MMS_CALL Create(const MmsHostV1* host, const MmsCreateInfoV1* info, void** out) {
    auto p = std::make_unique<Plugin>();
    p->host = *host; p->id.assign(info->pluginId.data, size_t(info->pluginId.bytes)); *out = p.release();
    return MMS_OK;
}
MmsResult MMS_CALL Start(void* ctx) {
    auto& p = *static_cast<Plugin*>(ctx);
    const auto query = [&](const char* id, auto& api) {
        return p.host.queryService(p.host.context, Text(id), 1, 0, sizeof(api), &api);
    };
    for (auto r : {query("mms.edit", p.edit), query("mms.scene", p.scene), query("mms.scene.evaluate", p.eval)})
        if (r) return r;
    MmsSerializerV1 serializer{Header<MmsSerializerV1>(), &p};
    serializer.prepareLoad = [](void* ctx, MmsBytes bytes, uint32_t schema, MmsHandle* out) {
        auto& p = *static_cast<Plugin*>(ctx);
        p.loading = 0;
        if (schema) {
            if (!(schema == 1 && bytes.bytes == sizeof(int)) &&
                !(schema == 2 && bytes.bytes == LargeStateBytes)) return MMS_E_VERSION;
            std::memcpy(&p.loading, bytes.data, sizeof(int));
        }
        *out = 1; return MMS_OK;
    };
    serializer.commitLoad = [](void* ctx, MmsHandle) { auto& p = *static_cast<Plugin*>(ctx); p.value = p.loading; };
    serializer.cancelLoad = [](void*, MmsHandle) {};
    serializer.save = [](void* ctx, MmsBytes* bytes, uint32_t* schema, MmsHandle* lease) {
        auto& p = *static_cast<Plugin*>(ctx); *bytes = {&p.value, sizeof(int)}; *schema = 1; *lease = 1; return MMS_OK;
    };
    serializer.releaseBytes = [](void*, MmsHandle) {};
    auto r = p.host.registerProvider(p.host.context, {"mms.serializer", 14}, Text(p.id), &serializer, sizeof(serializer), &p.provider);
    if (r) return r;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&Window), &p.module)) return MMS_E_FAILED;
    WNDCLASSW wc{}; wc.lpfnWndProc = Window; wc.hInstance = p.module; wc.lpszClassName = WindowClass;
    if (!RegisterClassW(&wc)) return MMS_E_FAILED;
    p.window = CreateWindowExW(0, WindowClass, nullptr, 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, p.module, &p);
    return p.window ? MMS_OK : MMS_E_FAILED;
}
MmsResult MMS_CALL Stop(void* ctx) {
    auto& p = *static_cast<Plugin*>(ctx);
    if (p.heldBone) p.eval.release(p.eval.context, p.heldBone);
    if (p.window) DestroyWindow(p.window);
    UnregisterClassW(WindowClass, p.module);
    return MMS_OK;
}
void MMS_CALL Event(void*, const MmsEventV1*) {}
void MMS_CALL Destroy(void* state) { delete static_cast<Plugin*>(state); }
}
extern "C" MmsResult MMS_CALL MMSPluginGetApi(uint32_t major, uint32_t minor, uint32_t bytes, MmsPluginApiV1* out) {
    if (major != 1 || minor != 0) return MMS_E_VERSION;
    if (!out || bytes < sizeof(*out)) return MMS_E_ARGUMENT;
    *out = {Header<MmsPluginApiV1>(), Create, Start, Event, Stop, Destroy};
    return MMS_OK;
}
