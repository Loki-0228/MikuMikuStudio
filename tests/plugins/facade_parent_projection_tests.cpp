// Codec/lifecycle tests with fake public services. These do not establish real
// Manager command provenance or substitute for an ordinary legacy-host run.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <mmsystem.h>
#define MMDPLUGIN_D3DX9_HOOK
#ifndef MMS_MMD_REFERENCE_HEADER
#define MMS_MMD_REFERENCE_HEADER "../../../refs/mmd_plugin.h"
#endif
#include MMS_MMD_REFERENCE_HEADER
#pragma comment(linker, "/NODEFAULTLIB:MMDPlugin")
#include "../../src/legacy_adapter/native_scene.hpp"
#include "../../sdk/mms/include/mms/ui.h"
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <new>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

static_assert(sizeof(mmp::MMDAccessoryData) == 1216, "audited legacy image");
static_assert(offsetof(mmp::MMDAccessoryData, follow_model) == 0x240, "audited parent offset");
static_assert(offsetof(mmp::MMDAccessoryData, follow_bone) == 0x244, "audited bone offset");

namespace { thread_local int failAllocationAfter = -1; }
void* operator new(std::size_t bytes) {
    if (failAllocationAfter == 0) throw std::bad_alloc();
    if (failAllocationAfter > 0) --failAllocationAfter;
    if (auto* value = std::malloc(bytes ? bytes : 1)) return value;
    throw std::bad_alloc();
}
void* operator new[](std::size_t bytes) { return ::operator new(bytes); }
void operator delete(void* value) noexcept { std::free(value); }
void operator delete[](void* value) noexcept { std::free(value); }
void operator delete(void* value, std::size_t) noexcept { std::free(value); }
void operator delete[](void* value, std::size_t) noexcept { std::free(value); }

namespace {
using namespace mikumikustudio::facade_native;
unsigned checks = 0;
#define CHECK(value) do { ++checks; if (!(value)) throw std::runtime_error( \
    std::string(__FILE__) + ":" + std::to_string(__LINE__) + " " #value); } while (false)
template<class T> constexpr MmsHeader Header() { return {sizeof(T), 1, 0}; }
bool Same(MmsId a, MmsId b) { return a.lo == b.lo && a.hi == b.hi; }
bool Same(MmsObjectRef a, MmsObjectRef b) { return Same(a.id, b.id) && a.generation == b.generation; }
bool Empty(MmsId id) { return !id.lo && !id.hi; }
bool Name(MmsString text, const char* value) {
    return text.bytes == std::strlen(value) && text.data && !std::memcmp(text.data, value, std::size_t(text.bytes));
}
using Image = std::array<unsigned char, sizeof(mmp::MMDAccessoryData)>;
void Pair(Image& image, int model, int bone) {
    std::memcpy(image.data() + offsetof(mmp::MMDAccessoryData, follow_model), &model, sizeof(model));
    std::memcpy(image.data() + offsetof(mmp::MMDAccessoryData, follow_bone), &bone, sizeof(bone));
}
bool SameRelations(const std::array<MmsSceneAttachmentV1, 2>& a, const std::array<MmsSceneAttachmentV1, 2>& b) {
    return !std::memcmp(a.data(), b.data(), sizeof(a));
}

struct Fake {
    MmsHostV1 host{};
    MmsSceneApiV1 scene{};
    MmsSceneEditApiV1 edit{};
    MmsUiApiV1 ui{};
    MmsCommandDescV1 command{};
    std::array<MmsSceneLiveObjectV1, 2> models{{
        {Header<MmsSceneLiveObjectV1>(), {{0x10001, 0xa001}, 11}, MMS_OBJECT_MODEL, 2},
        {Header<MmsSceneLiveObjectV1>(), {{0x10002, 0xa002}, 12}, MMS_OBJECT_MODEL, 2}}};
    std::array<MmsSceneLiveObjectV1, 2> accessories{{
        {Header<MmsSceneLiveObjectV1>(), {{0x20001, 0xb001}, 21}, MMS_OBJECT_ACCESSORY, 0},
        {Header<MmsSceneLiveObjectV1>(), {{0x20002, 0xb002}, 22}, MMS_OBJECT_ACCESSORY, 0}}};
    std::array<std::array<MmsBoneV1, 2>, 2> bones{};
    std::array<MmsSceneAttachmentV1, 2> relations{{
        {Header<MmsSceneAttachmentV1>(), {}, {}, UINT32_MAX, 0},
        {Header<MmsSceneAttachmentV1>(), {}, {}, UINT32_MAX, 0}}};
    std::vector<MmsAccessoryAttachmentEditV1> lastBatch;
    std::vector<std::string> queries;
    MmsHandle source = 0x987654321;
    std::uint32_t flags = MMS_SCENE_EDIT_SOURCE_READABLE;
    MmsResult sourceResult = MMS_OK, invokeAfter = MMS_OK;
    unsigned registrations = 0, unregistrations = 0, acquires = 0, releases = 0, leases = 0;
    unsigned invokes = 0, batches = 0, singletonCalls = 0, history = 0;
    bool invoking = false, registered = false, redo = true, throwAfter = false;
    std::function<void()> duringSource, duringSetter, afterInvoke;
    Fake() {
        host.h = Header<MmsHostV1>(); host.context = this; host.queryService = Query;
        scene.h = Header<MmsSceneApiV1>(); scene.context = this;
        scene.acquire = Acquire; scene.release = Release; scene.readChannel = Channel;
        scene.describeLiveObjects = Describe; scene.readLiveObjects = Enumerate;
        scene.readAccessoryAttachment = Attachment; scene.readEditorFlags = Flags;
        edit.h = Header<MmsSceneEditApiV1>(); edit.context = this;
        edit.setAccessoryAttachment = Singleton; edit.setAccessoryAttachments = Batch; edit.readEditSource = Source;
        ui.h = Header<MmsUiApiV1>(); ui.context = this;
        ui.registerCommand = Register; ui.unregisterItem = Unregister; ui.invoke = Invoke;
        for (std::size_t m = 0; m < 2; ++m) for (std::size_t b = 0; b < 2; ++b) {
            bones[m][b].h = Header<MmsBoneV1>();
            bones[m][b].id = {0x30001 + m * 16 + b, 0xc001 + m};
        }
    }
    static MmsResult MMS_CALL Query(void* value, MmsString id, std::uint32_t major, std::uint32_t minor,
                                    std::uint32_t bytes, void* out) {
        auto& f = *static_cast<Fake*>(value);
        if (major != 1 || minor) return MMS_E_VERSION;
        if (!out) return MMS_E_ARGUMENT;
        f.queries.emplace_back(id.data, std::size_t(id.bytes));
        if (Name(id, "mms.scene") && bytes == sizeof(f.scene)) { std::memcpy(out, &f.scene, bytes); return MMS_OK; }
        if (Name(id, "mms.scene.edit") && bytes == sizeof(f.edit)) { std::memcpy(out, &f.edit, bytes); return MMS_OK; }
        if (Name(id, "mms.ui") && bytes == sizeof(f.ui)) { std::memcpy(out, &f.ui, bytes); return MMS_OK; }
        return MMS_E_ARGUMENT;
    }
    static MmsResult MMS_CALL Flags(void*, MmsSceneEditorFlagsV1* out) {
        *out = {Header<MmsSceneEditorFlagsV1>(), editorFlagMask, 0}; return MMS_OK;
    }
    static MmsResult MMS_CALL Describe(void*, MmsSceneObjectListV1* out) {
        *out = {Header<MmsSceneObjectListV1>(), 31, 2, 2}; return MMS_OK;
    }
    static MmsResult MMS_CALL Enumerate(void* value, std::uint64_t revision, std::uint32_t kind,
                                       std::uint32_t first, std::uint32_t count, MmsSceneLiveObjectV1* out) {
        auto& f = *static_cast<Fake*>(value);
        if (revision != 31 || (kind != MMS_OBJECT_MODEL && kind != MMS_OBJECT_ACCESSORY)) return MMS_E_STALE;
        if (first > 2 || count > 2 - first || (count && !out)) return MMS_E_ARGUMENT;
        const auto& rows = kind == MMS_OBJECT_MODEL ? f.models : f.accessories;
        if (count) std::memcpy(out, rows.data() + first, count * sizeof(*out));
        return MMS_OK;
    }
    static MmsResult MMS_CALL Acquire(void* value, const MmsSceneQueryV1* query, MmsSnapshotV1* out) {
        auto& f = *static_cast<Fake*>(value); ++f.acquires;
        if (!query || query->stage != MMS_STAGE_BIND || query->channels != MMS_CHANNEL_BONES) return MMS_E_ARGUMENT;
        *out = {}; out->h = Header<MmsSnapshotV1>(); out->handle = 555;
        ++f.leases; return MMS_OK;
    }
    static void MMS_CALL Release(void* value, MmsHandle handle) {
        auto& f = *static_cast<Fake*>(value); if (handle == 555 && f.leases) { --f.leases; ++f.releases; }
    }
    static MmsResult MMS_CALL Channel(void* value, MmsHandle handle, MmsObjectRef object,
                                     std::uint32_t channel, MmsSpan* out) {
        auto& f = *static_cast<Fake*>(value);
        if (handle != 555 || !f.leases || channel != MMS_CHANNEL_BONES) return MMS_E_ARGUMENT;
        for (std::size_t i = 0; i < 2; ++i) if (Same(object, f.models[i].object)) {
            *out = {f.bones[i].data(), 2, sizeof(MmsBoneV1), 1}; return MMS_OK;
        }
        return MMS_E_STALE;
    }
    static MmsResult MMS_CALL Attachment(void* value, MmsObjectRef object, MmsSceneAttachmentV1* out) {
        auto& f = *static_cast<Fake*>(value);
        for (std::size_t i = 0; i < 2; ++i) if (Same(object, f.accessories[i].object)) {
            *out = f.relations[i]; return MMS_OK;
        }
        return MMS_E_STALE;
    }
    static MmsResult MMS_CALL Source(void* value, MmsSceneEditSourceV1* out) {
        auto& f = *static_cast<Fake*>(value); if (f.duringSource) f.duringSource();
        if (f.sourceResult) return f.sourceResult;
        if (!f.source) return MMS_E_NOT_READY;
        *out = {Header<MmsSceneEditSourceV1>(), f.source, MMS_SCENE_EDIT_SOURCE_HOST_COMMAND, f.flags}; return MMS_OK;
    }
    static MmsResult MMS_CALL Register(void* value, const MmsCommandDescV1* command, MmsHandle* out) {
        auto& f = *static_cast<Fake*>(value);
        if (f.registered || !command || command->info.flags != MMS_COMMAND_INVOKE_ONLY ||
            !Name(command->info.ownerPlugin, "codec.facade") || !command->getState || !command->invoke)
            return MMS_E_ARGUMENT;
        f.command = *command; f.registered = true; ++f.registrations; *out = 77; return MMS_OK;
    }
    static MmsResult MMS_CALL Unregister(void* value, MmsHandle handle) {
        auto& f = *static_cast<Fake*>(value);
        if (!f.registered || handle != 77) return MMS_E_NOT_FOUND;
        f.command = {}; f.registered = false; ++f.unregistrations; return MMS_OK;
    }
    static MmsResult MMS_CALL Invoke(void* value, MmsString id, MmsObjectRef target, MmsSpan args) {
        auto& f = *static_cast<Fake*>(value); ++f.invokes;
        if (!f.registered || id.bytes != f.command.info.id.bytes ||
            std::memcmp(id.data, f.command.info.id.data, std::size_t(id.bytes))) return MMS_E_NOT_FOUND;
        MmsCommandStateV1 state{};
        if (auto r = f.command.getState(f.command.context, target, &state)) return r;
        if (!state.enabled) return MMS_E_NOT_READY;
        f.invoking = true;
        struct Reset { bool& value; ~Reset() { value = false; } } reset{f.invoking};
        const auto result = f.command.invoke(f.command.context, target, args, 0);
        if (f.afterInvoke) f.afterInvoke();
        if (f.throwAfter) throw std::runtime_error("fake UI completion failed after setter");
        return result == MMS_OK ? f.invokeAfter : result;
    }
    static MmsResult MMS_CALL Singleton(void* value, const MmsAccessoryAttachmentEditV1*) {
        ++static_cast<Fake*>(value)->singletonCalls; return MMS_E_FAILED;
    }
    static MmsResult MMS_CALL Batch(void* value, const MmsAccessoryAttachmentBatchEditV1* batch) {
        auto& f = *static_cast<Fake*>(value); ++f.batches;
        if (!f.invoking || !batch || batch->h.size != sizeof(*batch) || batch->source != f.source || batch->reserved ||
            !(f.flags & MMS_SCENE_EDIT_SOURCE_WRITABLE) || (batch->count && !batch->edits)) return MMS_E_BUSY;
        f.lastBatch.assign(batch->edits, batch->edits + batch->count);
        auto next = f.relations;
        for (const auto& row : f.lastBatch) {
            std::size_t child = 2;
            for (std::size_t i = 0; i < 2; ++i) if (Same(row.child, f.accessories[i].object)) child = i;
            if (child == 2) return MMS_E_STALE;
            MmsSceneAttachmentV1 relation{Header<MmsSceneAttachmentV1>(), {}, {}, UINT32_MAX, 0};
            if (!Empty(row.parentObject.id)) {
                bool matched = false;
                for (std::size_t m = 0; m < 2; ++m) for (std::size_t b = 0; b < 2; ++b)
                    if (Same(row.parentObject, f.models[m].object) && Same(row.parentBone, f.bones[m][b].id)) {
                        relation.parentObject = row.parentObject; relation.parentBone = row.parentBone;
                        relation.parentBoneIndex = std::uint32_t(b); matched = true;
                    }
                if (!matched) return MMS_E_NOT_FOUND;
            } else if (row.parentObject.generation || !Empty(row.parentBone)) return MMS_E_ARGUMENT;
            next[child] = relation;
        }
        if (f.duringSetter) f.duringSetter();
        if (!SameRelations(next, f.relations)) { ++f.history; f.redo = false; }
        f.relations = next;
        return MMS_OK;
    }
};

struct Session {
    Fake fake;
    MmsPluginApiV1 api{};
    void* instance = nullptr;
    std::array<Image, 2> images{};
    // Input deliberately arrives unsorted and contains holes. Public native
    // enumeration is dense in ascending occupied old-slot order.
    std::array<ParentProjectionModel, 2> models{{{12, 0}, {2, 0}}};
    std::array<ParentProjectionAccessory, 2> accessories{};
    ParentProjectionInput input{};
    explicit Session(bool writerId = true) {
        for (auto& image : images) image.fill(0x35);
        Pair(images[0], -1, 0); Pair(images[1], -1, 1);
        accessories = {{{19, 0, {images[1].data(), images[1].size()}},
                         {4, 0, {images[0].data(), images[0].size()}}}};
        input = {Header<ParentProjectionInput>(), 2, 2, models.data(), accessories.data()};
        CHECK(MMSPluginGetApi(1, 0, sizeof(api), &api) == MMS_OK);
        MmsCreateInfoV1 info{Header<MmsCreateInfoV1>()};
        if (writerId) info.pluginId = {"codec.facade", 12};
        CHECK(api.create(&fake.host, &info, &instance) == MMS_OK && instance);
        CHECK(api.start(instance) == MMS_OK);
        CHECK(fake.queries.size() == 1 && fake.queries[0] == "mms.scene" && !fake.registrations);
    }
    ~Session() { failAllocationAfter = -1; if (instance) { api.stop(instance); api.destroy(instance); } }
    MmsHandle Capture() {
        MmsHandle token = 0; CHECK(MMSFacadeCaptureAccessoryParents(&input, &token) == MMS_OK && token);
        CHECK(!fake.leases && fake.acquires == fake.releases);
        return token;
    }
    void Writable() { fake.flags = MMS_SCENE_EDIT_SOURCE_READABLE | MMS_SCENE_EDIT_SOURCE_WRITABLE; }
    void Closing() {
        MmsEventV1 event{Header<MmsEventV1>()}; event.kind = MMS_EVENT_UI_CLOSING;
        api.onEvent(instance, &event);
    }
};
struct Blocks {
    std::array<Image, 2> before, after;
    std::array<ParentProjectionBlock, 2> rows;
    explicit Blocks(const Session& s) : before(s.images), after(s.images) {
        rows = {{{Header<ParentProjectionBlock>(), parentProjectionAccessoryBlock, 4,
                    {before[0].data(), before[0].size()}, {after[0].data(), after[0].size()}},
                 {Header<ParentProjectionBlock>(), parentProjectionAccessoryBlock, 19,
                    {before[1].data(), before[1].size()}, {after[1].data(), after[1].size()}}}};
    }
    void Targets() { Pair(after[0], 2, 0); Pair(after[1], 12, 1); }
};

void ReadOnlyAndBatch() {
    {
        Session s(false); MmsHandle token = 0xfeed;
        CHECK(MMSFacadeCaptureAccessoryParents(&s.input, &token) == MMS_E_UNSUPPORTED && token == 0xfeed);
        std::vector<unsigned char> image(editorFlagExtent, 0xa5);
        CHECK(MMSFacadeProjectEditorFlags(image.data(), image.size()) == MMS_OK);
        CHECK(s.fake.queries.size() == 1);
    }
    Session s; const auto token = s.Capture(); Blocks blocks(s); blocks.Targets(); s.Writable();
    std::uint32_t changed = 0xface;
    CHECK(MMSFacadeApplyAccessoryParents(token, blocks.rows.data(), 2, &changed) == MMS_OK && changed == 1);
    CHECK(s.fake.registrations == 1 && s.fake.invokes == 1 && s.fake.batches == 1 && !s.fake.singletonCalls);
    CHECK(s.fake.lastBatch.size() == 2 && Same(s.fake.lastBatch[0].child, s.fake.accessories[0].object));
    CHECK(Same(s.fake.lastBatch[0].parentObject, s.fake.models[0].object));
    CHECK(Same(s.fake.lastBatch[0].parentBone, s.fake.bones[0][0].id));
    CHECK(Same(s.fake.lastBatch[1].parentObject, s.fake.models[1].object));
    CHECK(Same(s.fake.lastBatch[1].parentBone, s.fake.bones[1][1].id));
    CHECK(s.fake.history == 1 && !s.fake.redo);
    changed = 0xface;
    CHECK(MMSFacadeApplyAccessoryParents(token, blocks.rows.data(), 2, &changed) == MMS_E_STALE && changed == 0xface);
    CHECK(MMSFacadeReleaseAccessoryParents(token) == MMS_OK);
    CHECK(MMSFacadeReleaseAccessoryParents(token) == MMS_E_STALE);
}

void InvalidBlocks() {
    const auto rejected = [](const std::function<void(Session&, Blocks&)>& mutate, MmsResult expected) {
        Session s; const auto token = s.Capture(); Blocks blocks(s); blocks.Targets(); s.Writable();
        mutate(s, blocks); const auto before = s.fake.relations; std::uint32_t changed = 0xface;
        CHECK(MMSFacadeApplyAccessoryParents(token, blocks.rows.data(), 2, &changed) == expected);
        CHECK(changed == 0xface && !s.fake.batches && !s.fake.history && s.fake.redo);
        CHECK(SameRelations(before, s.fake.relations));
        CHECK(MMSFacadeReleaseAccessoryParents(token) == MMS_OK);
    };
    rejected([](auto&, auto& b) { b.after[1][0] ^= 1; }, MMS_E_UNSUPPORTED); // pointer byte
    rejected([](auto&, auto& b) { b.after[1][1000] ^= 1; }, MMS_E_UNSUPPORTED);
    rejected([](auto&, auto& b) { b.rows[1].kind = 0; }, MMS_E_UNSUPPORTED); // root/mesh/other
    rejected([](auto&, auto& b) { b.rows[1].kind = 7; }, MMS_E_UNSUPPORTED);
    rejected([](auto&, auto& b) { b.rows[1].slot = 4; }, MMS_E_CONFLICT);
    rejected([](auto&, auto& b) { b.rows[1].before.bytes = 1215; }, MMS_E_UNSUPPORTED);
    rejected([](auto&, auto& b) { b.rows[1].h.minor = 1; }, MMS_E_ARGUMENT);
    rejected([](auto&, auto& b) { Pair(b.after[1], 254, 0); }, MMS_E_NOT_FOUND);
    rejected([](auto&, auto& b) { Pair(b.after[1], 255, 0); }, MMS_E_ARGUMENT);
    rejected([](auto&, auto& b) { Pair(b.after[1], 12, 2); }, MMS_E_NOT_FOUND);
    rejected([](auto&, auto& b) { Pair(b.after[1], -1, 0); }, MMS_E_UNSUPPORTED);
    rejected([](auto&, auto& b) { b.before[1][0] ^= 1; b.after[1][0] ^= 1; }, MMS_E_STALE);
    rejected([](auto&, auto& b) { Pair(b.before[1], -1, 0); }, MMS_E_STALE);
    Session s; const auto token = s.Capture(); Blocks blocks(s); blocks.Targets(); s.Writable();
    for (std::size_t offset = 0; offset < sizeof(Image); ++offset) {
        if (offset >= 0x240 && offset < 0x248) continue;
        blocks.after[1][offset] ^= 1; std::uint32_t changed = 0xface;
        CHECK(MMSFacadeApplyAccessoryParents(token, blocks.rows.data(), 2, &changed) == MMS_E_UNSUPPORTED);
        CHECK(changed == 0xface && !s.fake.batches && !s.fake.history && s.fake.redo);
        blocks.after[1][offset] ^= 1;
    }
    CHECK(MMSFacadeReleaseAccessoryParents(token) == MMS_OK);
}

void SourceAndGenerations() {
    {
        Session s; s.fake.sourceResult = MMS_E_UNSUPPORTED; MmsHandle token = 0xfeed;
        CHECK(MMSFacadeCaptureAccessoryParents(&s.input, &token) == MMS_E_UNSUPPORTED && token == 0xfeed);
        s.fake.sourceResult = MMS_E_NOT_READY;
        CHECK(MMSFacadeCaptureAccessoryParents(&s.input, &token) == MMS_E_NOT_READY && token == 0xfeed);
    }
    Session s; auto token = s.Capture(); Blocks blocks(s); blocks.Targets(); std::uint32_t changed = 0xface;
    CHECK(MMSFacadeApplyAccessoryParents(token, blocks.rows.data(), 2, &changed) == MMS_E_NOT_READY);
    CHECK(changed == 0xface && !s.fake.batches); s.Writable(); ++s.fake.source;
    CHECK(MMSFacadeApplyAccessoryParents(token, blocks.rows.data(), 2, &changed) == MMS_E_STALE);
    CHECK(changed == 0xface && !s.fake.batches); CHECK(MMSFacadeReleaseAccessoryParents(token) == MMS_OK);
    token = s.Capture(); ++s.fake.models[0].object.generation;
    CHECK(MMSFacadeApplyAccessoryParents(token, blocks.rows.data(), 2, &changed) == MMS_E_STALE);
    CHECK(changed == 0xface && !s.fake.batches); CHECK(MMSFacadeReleaseAccessoryParents(token) == MMS_OK);
    token = s.Capture(); s.fake.models[1].object.id.lo += 100;
    CHECK(MMSFacadeApplyAccessoryParents(token, blocks.rows.data(), 2, &changed) == MMS_E_STALE);
    CHECK(changed == 0xface && !s.fake.batches); CHECK(MMSFacadeReleaseAccessoryParents(token) == MMS_OK);
    token = s.Capture(); ++s.fake.accessories[1].object.generation;
    CHECK(MMSFacadeApplyAccessoryParents(token, blocks.rows.data(), 2, &changed) == MMS_E_STALE);
    CHECK(MMSFacadeReleaseAccessoryParents(token) == MMS_OK);
    token = s.Capture();
    CHECK(MMSFacadeApplyAccessoryParents(token, blocks.rows.data(), 2, &changed) == MMS_OK && changed == 1);
    CHECK(Same(s.fake.lastBatch[0].parentObject, s.fake.models[0].object));
    CHECK(Same(s.fake.lastBatch[1].child, s.fake.accessories[1].object));
    CHECK(MMSFacadeReleaseAccessoryParents(token) == MMS_OK);
}

void CaptureValidation() {
    const auto rejected = [](const std::function<void(Session&)>& mutate, MmsResult expected) {
        Session s; mutate(s); MmsHandle token = 0xfeed;
        CHECK(MMSFacadeCaptureAccessoryParents(&s.input, &token) == expected && token == 0xfeed);
        CHECK(!s.fake.leases && s.fake.acquires == s.fake.releases && !s.fake.batches);
    };
    rejected([](auto& s) { s.models[1].slot = 12; }, MMS_E_CONFLICT);
    rejected([](auto& s) { s.accessories[1].slot = 19; }, MMS_E_CONFLICT);
    rejected([](auto& s) { s.models[1].slot = -1; }, MMS_E_ARGUMENT);
    rejected([](auto& s) { s.input.modelCount = 1; }, MMS_E_STALE);
    rejected([](auto& s) { s.fake.models[1].object.id = s.fake.models[0].object.id; }, MMS_E_CONFLICT);
    rejected([](auto& s) { s.fake.accessories[0].object.id = s.fake.models[0].object.id; }, MMS_E_CONFLICT);
    rejected([](auto& s) { s.fake.bones[0][1].id = s.fake.bones[0][0].id; }, MMS_E_CONFLICT);
    rejected([](auto& s) { Pair(s.images[0], 2, 0); }, MMS_E_STALE);
    rejected([](auto& s) { s.fake.models[0].boneCount = std::uint32_t(16u * 1024u * 1024u / sizeof(MmsId) + 1); }, MMS_E_MEMORY);
    rejected([](auto& s) { s.fake.models[0].object.generation = 0; }, MMS_E_FAILED);
    rejected([](auto& s) { s.fake.bones[0][0].id = {}; }, MMS_E_FAILED);
    rejected([](auto& s) { s.fake.edit.h.size = 56; }, MMS_E_VERSION);
    rejected([](auto& s) { s.fake.edit.h.minor = 1; }, MMS_E_VERSION);
    rejected([](auto& s) { s.fake.edit.setAccessoryAttachments = nullptr; }, MMS_E_UNSUPPORTED);
    rejected([](auto& s) { s.fake.ui.registerCommand = nullptr; }, MMS_E_UNSUPPORTED);
}

void NoOpBudgetAndOwnership() {
    {
        Session s; const auto token = s.Capture(); Blocks blocks(s); s.Writable(); std::uint32_t changed = 0xface;
        CHECK(s.fake.ui.invoke(s.fake.ui.context, s.fake.command.info.id, {}, {}) == MMS_E_NOT_READY);
        CHECK(!s.fake.batches); // A known command name without an active candidate grants nothing.
        CHECK(MMSFacadeApplyAccessoryParents(token, blocks.rows.data(), 2, &changed) == MMS_OK && changed == 0);
        CHECK(s.fake.batches == 1 && s.fake.history == 0 && s.fake.redo);
        CHECK(MMSFacadeReleaseAccessoryParents(token) == MMS_OK);
    }
    {
        Session s;
        Pair(s.images[0], 2, 0); Pair(s.images[1], 12, 1);
        s.fake.relations[0] = {Header<MmsSceneAttachmentV1>(), s.fake.models[0].object, s.fake.bones[0][0].id, 0, 0};
        s.fake.relations[1] = {Header<MmsSceneAttachmentV1>(), s.fake.models[1].object, s.fake.bones[1][1].id, 1, 0};
        const auto token = s.Capture(); Blocks blocks(s); Pair(blocks.after[0], -1, 0); s.Writable();
        std::uint32_t changed = 0xface;
        CHECK(MMSFacadeApplyAccessoryParents(token, blocks.rows.data(), 2, &changed) == MMS_OK && changed == 1);
        CHECK(Empty(s.fake.relations[0].parentObject.id) && s.fake.relations[0].parentBoneIndex == UINT32_MAX);
        CHECK(Same(s.fake.relations[1].parentObject, s.fake.models[1].object) && s.fake.relations[1].parentBoneIndex == 1);
        CHECK(s.fake.batches == 1 && s.fake.history == 1); CHECK(MMSFacadeReleaseAccessoryParents(token) == MMS_OK);
    }
    {
        Session s; const auto token = s.Capture(); s.Writable(); std::uint32_t changed = 0xface;
        CHECK(MMSFacadeApplyAccessoryParents(token, nullptr, 0, &changed) == MMS_OK && changed == 0);
        CHECK(!s.fake.batches && s.fake.redo); CHECK(MMSFacadeReleaseAccessoryParents(token) == MMS_OK);
    }
    {
        Session s; const auto token = s.Capture(); Blocks blocks(s); blocks.Targets(); s.Writable();
        for (auto& image : s.images) image.fill(0xff); // Captured images must be owned copies.
        std::uint32_t changed = 0xface;
        CHECK(MMSFacadeApplyAccessoryParents(token, blocks.rows.data(), 2, &changed) == MMS_OK && changed == 1);
        CHECK(MMSFacadeReleaseAccessoryParents(token) == MMS_OK);
    }
    {
        Session s; std::array<MmsHandle, 16> tokens{};
        for (auto& token : tokens) token = s.Capture();
        MmsHandle sentinel = 0xfeed;
        CHECK(MMSFacadeCaptureAccessoryParents(&s.input, &sentinel) == MMS_E_BUSY && sentinel == 0xfeed);
        for (auto token : tokens) CHECK(MMSFacadeReleaseAccessoryParents(token) == MMS_OK);
        auto next = s.Capture(); CHECK(next > tokens.back()); CHECK(MMSFacadeReleaseAccessoryParents(next) == MMS_OK);
    }
}

void LifecycleAndReentrancy() {
    {
        Session s; auto token = s.Capture(); Blocks blocks(s); blocks.Targets(); s.Writable();
        MmsResult worker = MMS_OK; std::uint32_t changed = 0xface;
        std::thread thread([&] { worker = MMSFacadeApplyAccessoryParents(token, blocks.rows.data(), 2, &changed); });
        thread.join(); CHECK(worker == MMS_E_THREAD && changed == 0xface && !s.fake.batches);
        CHECK(MMSFacadeCancelAccessoryParents(token) == MMS_OK);
        CHECK(MMSFacadeApplyAccessoryParents(token, blocks.rows.data(), 2, &changed) == MMS_E_STALE);
        CHECK(changed == 0xface && !s.fake.batches); CHECK(MMSFacadeReleaseAccessoryParents(token) == MMS_OK);
    }
    {
        Session s; const auto token = s.Capture(); Blocks blocks(s); blocks.Targets(); s.Writable();
        MmsResult cancelled = MMS_E_FAILED, released = MMS_OK;
        s.fake.duringSource = [&] {
            cancelled = MMSFacadeCancelAccessoryParents(token);
            released = MMSFacadeReleaseAccessoryParents(token);
        };
        std::uint32_t changed = 0xface;
        CHECK(MMSFacadeApplyAccessoryParents(token, blocks.rows.data(), 2, &changed) == MMS_E_STALE);
        CHECK(cancelled == MMS_OK && released == MMS_E_BUSY && changed == 0xface && !s.fake.batches);
        s.fake.duringSource = {}; CHECK(MMSFacadeReleaseAccessoryParents(token) == MMS_OK);
    }
    {
        Session s; const auto token = s.Capture(); Blocks blocks(s); blocks.Targets(); s.Writable();
        MmsResult release = MMS_OK, reenter = MMS_OK, stop = MMS_OK; std::uint32_t nested = 0xface;
        s.fake.duringSetter = [&] {
            release = MMSFacadeReleaseAccessoryParents(token);
            reenter = MMSFacadeApplyAccessoryParents(token, blocks.rows.data(), 2, &nested);
            stop = s.api.stop(s.instance); s.api.destroy(s.instance);
        };
        std::uint32_t changed = 0xface;
        CHECK(MMSFacadeApplyAccessoryParents(token, blocks.rows.data(), 2, &changed) == MMS_OK && changed == 1);
        CHECK(release == MMS_E_BUSY && reenter == MMS_E_BUSY && stop == MMS_E_BUSY && nested == 0xface);
        CHECK(MMSFacadeReleaseAccessoryParents(token) == MMS_OK);
        CHECK(s.api.stop(s.instance) == MMS_OK && !s.fake.registered && s.fake.unregistrations == 1);
    }
    for (bool throwing : {false, true}) {
        Session s; const auto token = s.Capture(); Blocks blocks(s); blocks.Targets(); s.Writable();
        s.fake.invokeAfter = MMS_E_FAILED; s.fake.throwAfter = throwing;
        MmsResult cancelled = MMS_E_FAILED;
        s.fake.afterInvoke = [&] { s.Closing(); cancelled = MMSFacadeCancelAccessoryParents(token); };
        std::uint32_t changed = 0xface;
        CHECK(MMSFacadeApplyAccessoryParents(token, blocks.rows.data(), 2, &changed) == MMS_OK && changed == 1);
        CHECK(cancelled == MMS_OK && s.fake.batches == 1 && s.fake.history == 1);
        CHECK(MMSFacadeReleaseAccessoryParents(token) == MMS_OK);
        CHECK(s.api.stop(s.instance) == MMS_OK && s.fake.unregistrations == 1);
    }
    {
        Session s; const auto token = s.Capture(); Blocks blocks(s); blocks.Targets(); s.Writable();
        s.Closing(); std::uint32_t changed = 0xface;
        CHECK(MMSFacadeApplyAccessoryParents(token, blocks.rows.data(), 2, &changed) == MMS_E_NOT_READY);
        CHECK(changed == 0xface && !s.fake.batches); CHECK(MMSFacadeReleaseAccessoryParents(token) == MMS_OK);
    }
}

void AllocationFailures() {
    bool captureRecovered = false, applyRecovered = false;
    for (int failure = 0; failure < 128 && !captureRecovered; ++failure) {
        Session s; MmsHandle token = 0xfeed;
        failAllocationAfter = failure;
        const auto result = MMSFacadeCaptureAccessoryParents(&s.input, &token);
        failAllocationAfter = -1;
        CHECK(!s.fake.leases && !s.fake.batches);
        if (result == MMS_OK) { CHECK(token != 0xfeed); CHECK(MMSFacadeReleaseAccessoryParents(token) == MMS_OK); captureRecovered = true; }
        else {
            CHECK(result == MMS_E_MEMORY && token == 0xfeed);
            auto retry = s.Capture(); CHECK(MMSFacadeReleaseAccessoryParents(retry) == MMS_OK);
        }
    }
    for (int failure = 0; failure < 128 && !applyRecovered; ++failure) {
        Session s; auto token = s.Capture(); Blocks blocks(s); blocks.Targets(); s.Writable();
        const auto before = s.fake.relations; std::uint32_t changed = 0xface;
        failAllocationAfter = failure;
        const auto result = MMSFacadeApplyAccessoryParents(token, blocks.rows.data(), 2, &changed);
        failAllocationAfter = -1;
        if (result == MMS_OK) { CHECK(changed == 1 && s.fake.history == 1); applyRecovered = true; }
        else {
            CHECK(result == MMS_E_MEMORY && changed == 0xface && !s.fake.history && s.fake.redo);
            CHECK(SameRelations(before, s.fake.relations));
            CHECK(MMSFacadeApplyAccessoryParents(token, blocks.rows.data(), 2, &changed) == MMS_OK && changed == 1);
        }
        CHECK(MMSFacadeReleaseAccessoryParents(token) == MMS_OK);
    }
    CHECK(captureRecovered && applyRecovered);
}
}
int main() {
    try {
        ReadOnlyAndBatch(); InvalidBlocks(); SourceAndGenerations(); CaptureValidation();
        NoOpBudgetAndOwnership(); LifecycleAndReentrancy(); AllocationFailures();
        std::printf("Facade parent projection codec/lifecycle PASS checks=%u; fake services only\n", checks);
        return 0;
    } catch (const std::exception& error) {
        failAllocationAfter = -1; std::fprintf(stderr, "FAIL %s\n", error.what()); return 1;
    }
}
