// Exercise native stable identities at the old opaque-ID boundary, including
// failed cache replacement and the actual MMHack entry's no-fallback route.
#include <Windows.h>
#include "../../src/legacy_adapter/native_attachment.hpp"
#include "../../src/legacy_adapter/object_aliases.hpp"
#include "../../src/legacy_mmhack/runtime.hpp"
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <new>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace { thread_local int failAllocationAfter = -1; }
void* operator new(std::size_t bytes) {
    if (failAllocationAfter == 0) throw std::bad_alloc();
    if (failAllocationAfter > 0) --failAllocationAfter;
    if (auto* allocation = std::malloc(bytes ? bytes : 1)) return allocation;
    throw std::bad_alloc();
}
void* operator new[](std::size_t bytes) { return ::operator new(bytes); }
void operator delete(void* allocation) noexcept { std::free(allocation); }
void operator delete[](void* allocation) noexcept { std::free(allocation); }
void operator delete(void* allocation, std::size_t) noexcept { std::free(allocation); }
void operator delete[](void* allocation, std::size_t) noexcept { std::free(allocation); }

extern "C" BOOL WINAPI GetAcsAttachedPmd(std::uint64_t, std::uint64_t*, int*);

namespace {
using mikumikustudio::facade_native::AttachmentProjection;
using mikumikustudio::facade_native::LegacyObjectAliases;
unsigned checks = 0;
#define CHECK(condition) do { ++checks; if (!(condition)) throw std::runtime_error( \
    std::string(__FILE__) + ":" + std::to_string(__LINE__) + " " #condition); } while (false)

template<class T> constexpr MmsHeader Header() { return {sizeof(T), 1, 0}; }
bool Same(MmsId a, MmsId b) { return a.lo == b.lo && a.hi == b.hi; }
bool Same(MmsObjectRef a, MmsObjectRef b) { return Same(a.id, b.id) && a.generation == b.generation; }

struct Output {
    std::uint64_t before = UINT64_C(0xcafebabedeadbeef);
    std::uint64_t model = UINT64_C(0xfedcba9876543210);
    std::int32_t bone = -615;
    std::uint32_t after = UINT32_C(0xaabbccdd);
    void Guards() const {
        CHECK(before == UINT64_C(0xcafebabedeadbeef) && after == UINT32_C(0xaabbccdd));
    }
    void Unchanged() const {
        Guards();
        CHECK(model == UINT64_C(0xfedcba9876543210) && bone == -615);
    }
};

struct Calls {
    unsigned describe = 0, enumerate = 0, attachment = 0, aliasCount = 0, aliasId = 0;
    unsigned modelAliasId = 0, accessoryAliasId = 0;
    unsigned acquire = 0, release = 0, otherSnapshot = 0;
};

struct Fake {
    inline static Fake* current = nullptr;
    static constexpr unsigned firstAccessoryAlias = 0x7001, secondAccessoryAlias = 0x7002;
    static constexpr unsigned firstModelAlias = 0x1101, secondModelAlias = 0x2202;
    inline static constexpr MmsObjectRef firstModel{{101, 201}, 3};
    inline static constexpr MmsObjectRef secondModel{{102, 202}, 4};
    inline static constexpr MmsObjectRef firstAccessory{{301, 401}, 7};
    inline static constexpr MmsObjectRef secondAccessory{{302, 402}, 8};
    Fake* previous = current;
    Calls calls;
    std::vector<MmsSceneLiveObjectV1> models{
        {Header<MmsSceneLiveObjectV1>(), firstModel, MMS_OBJECT_MODEL, 2},
        {Header<MmsSceneLiveObjectV1>(), secondModel, MMS_OBJECT_MODEL, 5}};
    std::vector<MmsSceneLiveObjectV1> accessories{
        {Header<MmsSceneLiveObjectV1>(), firstAccessory, MMS_OBJECT_ACCESSORY, 0}};
    std::vector<unsigned> modelAliases{firstModelAlias, secondModelAlias};
    std::vector<unsigned> accessoryAliases{firstAccessoryAlias};
    std::uint64_t revision = 11;
    MmsHeader listHeader = Header<MmsSceneObjectListV1>();
    std::uint32_t describedModelOverride = UINT32_MAX;
    bool mismatchModelCount = false;
    MmsResult describeResult = MMS_OK, enumerationResult = MMS_OK, attachmentResult = MMS_OK;
    std::uint32_t failingEnumerationKind = 0;
    bool throwOnAccessoryEnumeration = false;
    MmsObjectRef registeredParent = firstModel;
    MmsSceneAttachmentV1 live{Header<MmsSceneAttachmentV1>(), firstModel, {501, 601}, 0, 0};
    bool separateAccessoryRelations = false;
    MmsSceneAttachmentV1 secondLive{Header<MmsSceneAttachmentV1>(), secondModel, {502, 602}, 4, 0};
    void (*afterDescribe)(Fake&) = nullptr;
    void (*afterEnumeration)(Fake&) = nullptr;
    void (*afterAttachment)(Fake&) = nullptr;
    void (*afterAlias)(Fake&, std::uint32_t, int) = nullptr;
    AttachmentProjection* nestedProjection = nullptr;
    MmsResult nestedResult = MMS_E_FAILED;
    Output nestedOutput;
    unsigned nestedCalls = 0;
    MmsSceneApiV1 api{};
    LegacyObjectAliases aliases{ModelCount, AccessoryCount, ModelId, AccessoryId};

    Fake() {
        current = this;
        api.h = Header<MmsSceneApiV1>(); api.context = this;
        api.acquire = Acquire; api.release = Release; api.objects = Objects; api.readChannel = Channel;
        api.acquireTextureImage = Texture; api.readEditorFlags = Flags;
        api.describeLiveObjects = Describe; api.readLiveObjects = Enumerate;
        api.readAccessoryAttachment = Attachment;
    }
    ~Fake() { current = previous; }
    Fake(const Fake&) = delete;
    Fake& operator=(const Fake&) = delete;

    static int MMS_CALL ModelCount() {
        ++current->calls.aliasCount;
        return int(current->modelAliases.size()) + (current->mismatchModelCount ? 1 : 0);
    }
    static int MMS_CALL AccessoryCount() {
        ++current->calls.aliasCount;
        return int(current->accessoryAliases.size());
    }
    static unsigned MMS_CALL ModelId(int index) {
        ++current->calls.aliasId; ++current->calls.modelAliasId;
        const auto value = index >= 0 && std::size_t(index) < current->modelAliases.size() ? current->modelAliases[index] : 0;
        if (current->afterAlias) current->afterAlias(*current, MMS_OBJECT_MODEL, index);
        return value;
    }
    static unsigned MMS_CALL AccessoryId(int index) {
        ++current->calls.aliasId; ++current->calls.accessoryAliasId;
        const auto value = index >= 0 && std::size_t(index) < current->accessoryAliases.size() ? current->accessoryAliases[index] : 0;
        if (current->afterAlias) current->afterAlias(*current, MMS_OBJECT_ACCESSORY, index);
        return value;
    }
    static MmsResult MMS_CALL Acquire(void* context, const MmsSceneQueryV1*, MmsSnapshotV1*) {
        ++static_cast<Fake*>(context)->calls.acquire; return MMS_E_FAILED;
    }
    static void MMS_CALL Release(void* context, MmsHandle) { ++static_cast<Fake*>(context)->calls.release; }
    static MmsResult MMS_CALL Objects(void* context, MmsHandle, MmsSpan*) {
        ++static_cast<Fake*>(context)->calls.otherSnapshot; return MMS_E_FAILED;
    }
    static MmsResult MMS_CALL Channel(void* context, MmsHandle, MmsObjectRef, std::uint32_t, MmsSpan*) {
        ++static_cast<Fake*>(context)->calls.otherSnapshot; return MMS_E_FAILED;
    }
    static MmsResult MMS_CALL Texture(void* context, MmsHandle, MmsObjectRef, MmsId, MmsHandle*) {
        ++static_cast<Fake*>(context)->calls.otherSnapshot; return MMS_E_FAILED;
    }
    static MmsResult MMS_CALL Flags(void* context, MmsSceneEditorFlagsV1*) {
        ++static_cast<Fake*>(context)->calls.otherSnapshot; return MMS_E_FAILED;
    }
    static MmsResult MMS_CALL Describe(void* context, MmsSceneObjectListV1* out) {
        auto& source = *static_cast<Fake*>(context); ++source.calls.describe;
        *out = {source.listHeader, source.revision,
            source.describedModelOverride == UINT32_MAX ? std::uint32_t(source.models.size()) : source.describedModelOverride,
            std::uint32_t(source.accessories.size())};
        if (source.afterDescribe) source.afterDescribe(source);
        return source.describeResult;
    }
    static MmsResult MMS_CALL Enumerate(void* context, std::uint64_t revision, std::uint32_t kind,
                                       std::uint32_t first, std::uint32_t count, MmsSceneLiveObjectV1* out) {
        auto& source = *static_cast<Fake*>(context); ++source.calls.enumerate;
        if (kind == MMS_OBJECT_ACCESSORY && source.throwOnAccessoryEnumeration) throw std::bad_alloc();
        if (revision != source.revision) return MMS_E_STALE;
        if (source.enumerationResult != MMS_OK && (!source.failingEnumerationKind || source.failingEnumerationKind == kind))
            return source.enumerationResult;
        const auto& rows = kind == MMS_OBJECT_MODEL ? source.models : source.accessories;
        if (first > rows.size() || count > rows.size() - first || (count && !out)) return MMS_E_ARGUMENT;
        if (count) std::memcpy(out, rows.data() + first, count * sizeof(*out));
        if (source.afterEnumeration) source.afterEnumeration(source);
        return MMS_OK;
    }
    static MmsResult MMS_CALL Attachment(void* context, MmsObjectRef object, MmsSceneAttachmentV1* out) {
        auto& source = *static_cast<Fake*>(context); ++source.calls.attachment;
        if (source.attachmentResult != MMS_OK) {
            *out = {Header<MmsSceneAttachmentV1>(), {}, {}, 123, 0};
            return source.attachmentResult;
        }
        bool knownId = false;
        for (const auto& row : source.accessories) {
            knownId = knownId || Same(row.object.id, object.id);
            if (Same(row.object, object)) {
                *out = source.separateAccessoryRelations && Same(object.id, secondAccessory.id)
                    ? source.secondLive : source.live;
                if (source.afterAttachment) source.afterAttachment(source);
                return MMS_OK;
            }
        }
        return knownId ? MMS_E_STALE : MMS_E_NOT_FOUND;
    }
    MmsResult Read(AttachmentProjection& projection, std::uint64_t id, Output& result) {
        return projection.Read(api, aliases, id, result.model, result.bone);
    }
    void NoSnapshots() const { CHECK(calls.acquire == 0 && calls.release == 0 && calls.otherSnapshot == 0); }
    void AddAccessory() {
        accessories.push_back({Header<MmsSceneLiveObjectV1>(), secondAccessory, MMS_OBJECT_ACCESSORY, 0});
        accessoryAliases.push_back(secondAccessoryAlias); ++revision;
    }
    void RestoreFirstWorld() {
        accessories.resize(1); accessoryAliases.resize(1);
        modelAliases[0] = firstModelAlias;
        live = {Header<MmsSceneAttachmentV1>(), firstModel, {501, 601}, 0, 0};
        ++revision;
    }
};

void BasicAndSteadyRead() {
    Fake host;
    AttachmentProjection projection;
    Output output;
    CHECK(host.Read(projection, Fake::firstAccessoryAlias, output) == MMS_OK);
    output.Guards();
    CHECK(output.model == Fake::firstModelAlias && output.bone == 0);
    CHECK(host.calls.describe >= 2 && host.calls.enumerate == 2);
    const auto before = host.calls;
    for (unsigned i = 0; i != 100; ++i) {
        const bool other = i % 2 == 0;
        // Registered keys remain on A. The live draft can independently bind
        // B, including a valid index zero, without recapturing motion tracks.
        host.live.parentObject = other ? Fake::secondModel : Fake::firstModel;
        host.live.parentBone = other ? MmsId{502, 602} : MmsId{501, 601};
        host.live.parentBoneIndex = other ? 4 : 0;
        failAllocationAfter = 0;
        const auto result = host.Read(projection, Fake::firstAccessoryAlias, output);
        failAllocationAfter = -1;
        CHECK(result == MMS_OK);
        CHECK(output.model == (other ? Fake::secondModelAlias : Fake::firstModelAlias) && output.bone == (other ? 4 : 0));
        output.Guards();
    }
    CHECK(host.calls.attachment == before.attachment + 100 && host.calls.describe >= before.describe + 200 &&
        host.calls.enumerate == before.enumerate && host.calls.aliasCount >= before.aliasCount + 400 &&
        host.calls.aliasId >= before.aliasId + 600 && host.calls.modelAliasId >= before.modelAliasId + 400 &&
        host.calls.accessoryAliasId >= before.accessoryAliasId + 200);
    CHECK(Same(host.registeredParent, Fake::firstModel));
    host.live = {Header<MmsSceneAttachmentV1>(), {}, {}, UINT32_MAX, 0};
    CHECK(host.Read(projection, Fake::firstAccessoryAlias, output) == MMS_OK && output.model == 0 && output.bone == -1);
    output.Guards(); host.NoSnapshots();
}

void ProjectedAliasesResolveCurrentParent() {
    mikumikustudio::facade_native::ObjectAliases aliases;
    Fake host;
    AttachmentProjection projection;
    const MmsObjectRef first{{UINT64_C(0x100000000), 41}, 7};
    const MmsObjectRef second{{UINT64_C(0x100000000), 42}, 7};
    MmsObjectRef child{{UINT64_C(0x200000000), 41}, 7};
    host.models[0].object = first;
    host.models[1].object = second;
    host.accessories[0].object = child;

    const auto refresh = [&] {
        for (size_t i = 0; i < host.models.size(); ++i)
            host.modelAliases[i] = aliases.project(MMS_OBJECT_MODEL, host.models[i].object);
        host.accessoryAliases[0] = aliases.project(MMS_OBJECT_ACCESSORY, host.accessories[0].object);
        ++host.revision;
    };
    refresh();
    const auto a = host.modelAliases[0], b = host.modelAliases[1], c = host.accessoryAliases[0];
    CHECK(a && b && c && a != b && a != c && b != c);
    CHECK(aliases.project(MMS_OBJECT_MODEL, {}) == 0);
    CHECK(aliases.project(UINT32_MAX, child) == 0);

    Output live;
    host.live.parentObject = first;
    CHECK(host.Read(projection, c, live) == MMS_OK && live.model == a && live.bone == 0);
    std::swap(host.models[0], host.models[1]);
    refresh();
    CHECK(host.modelAliases[0] == b && host.modelAliases[1] == a && host.accessoryAliases[0] == c);
    host.live.parentObject = second;
    host.live.parentBoneIndex = 4;
    CHECK(host.Read(projection, c, live) == MMS_OK && live.model == b && live.bone == 4);

    ++child.generation;
    host.accessories[0].object = child;
    refresh();
    const auto replacement = host.accessoryAliases[0];
    CHECK(replacement && replacement != a && replacement != b && replacement != c);
    Output retired;
    CHECK(host.Read(projection, c, retired) == MMS_E_NOT_FOUND);
    retired.Unchanged();
    CHECK(host.Read(projection, replacement, live) == MMS_OK && live.model == b && live.bone == 4);
    live.Guards();
}

void ProxyAliasesChangeWithoutNativeIdentityChange() {
    Fake host;
    AttachmentProjection projection;
    Output initial;
    CHECK(host.Read(projection, Fake::firstAccessoryAlias, initial) == MMS_OK);
    const auto originalModel = host.models[0].object;
    const auto originalAccessory = host.accessories[0].object;
    const auto originalRevision = host.revision;
    // Render proxies can replace an opaque alias without changing a source
    // stable reference, generation, or the native live-list revision.
    host.modelAliases[0] = 0x4404;
    const auto beforeModel = host.calls;
    Output current;
    CHECK(host.Read(projection, Fake::firstAccessoryAlias, current) == MMS_OK && current.model == 0x4404 && current.bone == 0);
    current.Guards();
    CHECK(host.calls.describe > beforeModel.describe && host.calls.enumerate == beforeModel.enumerate + 2 &&
        host.calls.attachment == beforeModel.attachment + 1);
    CHECK(Same(host.models[0].object, originalModel) && Same(host.accessories[0].object, originalAccessory) &&
        host.revision == originalRevision);

    host.accessoryAliases[0] = 0x8808;
    const auto beforeAccessory = host.calls;
    Output orphaned;
    CHECK(host.Read(projection, Fake::firstAccessoryAlias, orphaned) == MMS_E_NOT_FOUND); orphaned.Unchanged();
    CHECK(host.calls.describe > beforeAccessory.describe && host.calls.enumerate == beforeAccessory.enumerate + 2 &&
        host.calls.attachment == beforeAccessory.attachment);
    const auto refreshed = host.calls;
    CHECK(host.Read(projection, 0x8808, current) == MMS_OK && current.model == 0x4404 && current.bone == 0);
    current.Guards();
    CHECK(host.calls.describe > refreshed.describe && host.calls.enumerate == refreshed.enumerate &&
        host.calls.aliasCount > refreshed.aliasCount && host.calls.modelAliasId >= refreshed.modelAliasId + 4 &&
        host.calls.accessoryAliasId >= refreshed.accessoryAliasId + 2);
    CHECK(host.Read(projection, Fake::firstAccessoryAlias, orphaned) == MMS_E_NOT_FOUND); orphaned.Unchanged();
    CHECK(Same(host.models[0].object, originalModel) && Same(host.accessories[0].object, originalAccessory) &&
        host.revision == originalRevision);
    host.NoSnapshots();
}

void DenseOrderChangesKeepStableIdentity() {
    Fake host;
    AttachmentProjection projection;
    host.AddAccessory();
    host.live = {Header<MmsSceneAttachmentV1>(), Fake::secondModel, {502, 602}, 4, 0};
    Output current;
    CHECK(host.Read(projection, Fake::secondAccessoryAlias, current) == MMS_OK && current.model == Fake::secondModelAlias);

    // Reordering only models exercises the cached parent's ordinal check.
    std::swap(host.models[0], host.models[1]); std::swap(host.modelAliases[0], host.modelAliases[1]);
    ++host.revision;
    const auto beforeModel = host.calls;
    CHECK(host.Read(projection, Fake::secondAccessoryAlias, current) == MMS_OK &&
        current.model == Fake::secondModelAlias && current.bone == 4);
    CHECK(host.calls.describe > beforeModel.describe && host.calls.enumerate == beforeModel.enumerate + 2 &&
        host.calls.attachment == beforeModel.attachment + 1);
    // Removing the first accessory shifts the retained accessory to ordinal
    // zero. Its stable identity and old opaque alias are still the same.
    host.accessories.erase(host.accessories.begin()); host.accessoryAliases.erase(host.accessoryAliases.begin());
    ++host.revision;
    const auto beforeAccessory = host.calls;
    CHECK(host.Read(projection, Fake::secondAccessoryAlias, current) == MMS_OK &&
        current.model == Fake::secondModelAlias && current.bone == 4);
    CHECK(host.calls.describe > beforeAccessory.describe && host.calls.enumerate == beforeAccessory.enumerate + 2 &&
        host.calls.attachment == beforeAccessory.attachment + 1);
    CHECK(Same(host.models[0].object, Fake::secondModel) && Same(host.accessories[0].object, Fake::secondAccessory));
    current.Guards();
    Output removed;
    CHECK(host.Read(projection, Fake::firstAccessoryAlias, removed) == MMS_E_NOT_FOUND); removed.Unchanged();
    host.NoSnapshots();
}

void WarmOrdinalAliasReuseReadsCurrentObject() {
    Fake host;
    host.AddAccessory();
    host.separateAccessoryRelations = true;
    AttachmentProjection projection;
    Output first;
    CHECK(host.Read(projection, Fake::firstAccessoryAlias, first) == MMS_OK);
    CHECK(first.model == Fake::firstModelAlias && first.bone == 0);
    // Both native objects remain live. A rebuilt render-proxy cohort can
    // reuse the ordinal aliases while changing which stable object they name.
    // Merely checking the old alias at its old ordinal still accepts A here.
    std::swap(host.accessories[0], host.accessories[1]);
    ++host.revision;
    Output current;
    CHECK(host.Read(projection, Fake::firstAccessoryAlias, current) == MMS_OK);
    CHECK(current.model == Fake::secondModelAlias && current.bone == 4);
    current.Guards(); host.NoSnapshots();
}

void WarmModelOrdinalAliasReuseReadsCurrentParent() {
    Fake host;
    AttachmentProjection projection;
    Output first;
    CHECK(host.Read(projection, Fake::firstAccessoryAlias, first) == MMS_OK);
    CHECK(first.model == Fake::firstModelAlias && first.bone == 0);
    std::swap(host.models[0], host.models[1]);
    ++host.revision;
    Output current;
    CHECK(host.Read(projection, Fake::firstAccessoryAlias, current) == MMS_OK);
    CHECK(current.model == Fake::secondModelAlias && current.bone == 0);
    current.Guards(); host.NoSnapshots();
}

void WarmWholeCohortRejectsAmbiguousAliases() {
    for (unsigned change = 0; change != 5; ++change) {
        Fake host;
        host.AddAccessory();
        AttachmentProjection projection;
        Output first;
        CHECK(host.Read(projection, Fake::firstAccessoryAlias, first) == MMS_OK);
        const auto nativeRevision = host.revision;
        const auto before = host.calls;
        switch (change) {
        case 0: host.modelAliases[1] = Fake::firstModelAlias; break;
        case 1: host.accessoryAliases[1] = Fake::firstAccessoryAlias; break;
        case 2: host.modelAliases[1] = Fake::secondAccessoryAlias; break;
        case 3: host.modelAliases[1] = 0; break;
        default: host.accessoryAliases[1] = 0; break;
        }
        // Neither requested endpoint changes. Alias discovery is independent
        // of native-list revision and must validate every kind together.
        CHECK(host.modelAliases[0] == Fake::firstModelAlias &&
            host.accessoryAliases[0] == Fake::firstAccessoryAlias && host.revision == nativeRevision);
        for (unsigned repeat = 0; repeat != 2; ++repeat) {
            Output refused;
            CHECK(host.Read(projection, Fake::firstAccessoryAlias, refused) == MMS_E_CONFLICT);
            refused.Unchanged();
        }
        CHECK(host.calls.attachment == before.attachment && host.calls.enumerate == before.enumerate);
        host.modelAliases[1] = Fake::secondModelAlias;
        host.accessoryAliases[1] = Fake::secondAccessoryAlias;
        Output recovered;
        failAllocationAfter = 0;
        const auto result = host.Read(projection, Fake::firstAccessoryAlias, recovered);
        failAllocationAfter = -1;
        CHECK(result == MMS_OK && recovered.model == Fake::firstModelAlias && recovered.bone == 0);
        recovered.Guards(); host.NoSnapshots();
    }
}

void WarmUnrelatedReplacementRefreshesWholeCohort() {
    Fake host;
    host.AddAccessory();
    AttachmentProjection projection;
    Output current;
    CHECK(host.Read(projection, Fake::firstAccessoryAlias, current) == MMS_OK);
    // A same-count replacement or generation change outside both endpoints
    // invalidates the cohort, even though this attachment itself is unchanged.
    const auto beforeModel = host.calls;
    host.models[1].object = {{901, 902}, 93};
    ++host.revision;
    CHECK(host.Read(projection, Fake::firstAccessoryAlias, current) == MMS_OK &&
        current.model == Fake::firstModelAlias && current.bone == 0);
    CHECK(host.calls.enumerate == beforeModel.enumerate + 2);
    host.live.parentObject = host.models[1].object;
    host.live.parentBone = {903, 904}; host.live.parentBoneIndex = 4;
    const auto afterModel = host.calls;
    CHECK(host.Read(projection, Fake::firstAccessoryAlias, current) == MMS_OK &&
        current.model == Fake::secondModelAlias && current.bone == 4);
    CHECK(host.calls.enumerate == afterModel.enumerate);

    const auto beforeAccessory = host.calls;
    host.accessories[1].object = {{905, 906}, 97};
    ++host.revision;
    CHECK(host.Read(projection, Fake::firstAccessoryAlias, current) == MMS_OK &&
        current.model == Fake::secondModelAlias);
    CHECK(host.calls.enumerate == beforeAccessory.enumerate + 2);
    const auto afterAccessory = host.calls;
    CHECK(host.Read(projection, Fake::secondAccessoryAlias, current) == MMS_OK &&
        current.model == Fake::secondModelAlias && current.bone == 4);
    CHECK(host.calls.enumerate == afterAccessory.enumerate);
    current.Guards(); host.NoSnapshots();
}

void WarmUnrelatedAliasChangeRefreshesWithoutNativeRevision() {
    Fake host;
    host.AddAccessory();
    AttachmentProjection projection;
    Output current;
    CHECK(host.Read(projection, Fake::firstAccessoryAlias, current) == MMS_OK);
    const auto revision = host.revision;
    host.modelAliases[1] = 0x3303;
    host.accessoryAliases[1] = 0x7707;
    CHECK(host.Read(projection, Fake::firstAccessoryAlias, current) == MMS_OK &&
        current.model == Fake::firstModelAlias && current.bone == 0);
    CHECK(host.revision == revision);
    host.live.parentObject = Fake::secondModel;
    host.live.parentBone = {502, 602}; host.live.parentBoneIndex = 4;
    const auto prepared = host.calls;
    CHECK(host.Read(projection, 0x7707, current) == MMS_OK && current.model == 0x3303 && current.bone == 4);
    CHECK(host.calls.enumerate == prepared.enumerate);
    Output retired;
    CHECK(host.Read(projection, Fake::secondAccessoryAlias, retired) == MMS_E_NOT_FOUND);
    retired.Unchanged(); current.Guards(); host.NoSnapshots();
}

void CallbackDriftRejectsWithoutPublishingOutput() {
    for (unsigned change = 0; change != 5; ++change) {
        Fake host;
        host.AddAccessory();
        AttachmentProjection projection;
        Output initial;
        CHECK(host.Read(projection, Fake::firstAccessoryAlias, initial) == MMS_OK);
        switch (change) {
        case 0:
            host.afterDescribe = [](Fake& f) { ++f.revision; };
            break;
        case 1:
            host.afterAttachment = [](Fake& f) { ++f.revision; };
            break;
        case 2:
            host.afterAttachment = [](Fake& f) { f.mismatchModelCount = true; };
            break;
        case 3:
            host.afterAttachment = [](Fake& f) {
                f.modelAliases[1] = f.modelAliases[1] == 0x3303 ? 0x4404 : 0x3303;
            };
            break;
        default:
            // Mutation after the last alias getter makes each observed or
            // verified sequence belong to an older alias cohort.
            host.afterAlias = [](Fake& f, std::uint32_t kind, int index) {
                if (kind == MMS_OBJECT_ACCESSORY && index == 1)
                    f.modelAliases[1] = f.modelAliases[1] == 0x3303 ? 0x4404 : 0x3303;
            };
            break;
        }
        Output refused;
        CHECK(host.Read(projection, Fake::firstAccessoryAlias, refused) == MMS_E_STALE);
        refused.Unchanged();
        host.afterDescribe = nullptr; host.afterAttachment = nullptr; host.afterAlias = nullptr;
        host.mismatchModelCount = false; host.modelAliases[1] = Fake::secondModelAlias;
        Output recovered;
        CHECK(host.Read(projection, Fake::firstAccessoryAlias, recovered) == MMS_OK &&
            recovered.model == Fake::firstModelAlias && recovered.bone == 0);
        recovered.Guards(); host.NoSnapshots();
    }
}

void DiscoveryCallbackDriftDoesNotPublishPartialCohort() {
    Fake host;
    AttachmentProjection projection;
    Output initial;
    CHECK(host.Read(projection, Fake::firstAccessoryAlias, initial) == MMS_OK);
    host.AddAccessory();
    host.afterEnumeration = [](Fake& f) { ++f.revision; };
    Output refused;
    CHECK(host.Read(projection, Fake::secondAccessoryAlias, refused) == MMS_E_STALE);
    refused.Unchanged();
    host.afterEnumeration = nullptr;
    Output recovered;
    CHECK(host.Read(projection, Fake::secondAccessoryAlias, recovered) == MMS_OK &&
        recovered.model == Fake::firstModelAlias && recovered.bone == 0);
    recovered.Guards(); host.NoSnapshots();
}

void RecursiveCallbacksDoNotOverwriteScratch() {
    for (unsigned callback = 0; callback != 3; ++callback) {
        Fake host;
        host.AddAccessory();
        AttachmentProjection projection;
        Output initial;
        CHECK(host.Read(projection, Fake::firstAccessoryAlias, initial) == MMS_OK);
        host.nestedProjection = &projection;
        const auto nested = [](Fake& f) {
            ++f.nestedCalls;
            f.nestedResult = f.Read(*f.nestedProjection, Fake::secondAccessoryAlias, f.nestedOutput);
        };
        if (callback == 0) host.afterDescribe = nested;
        else if (callback == 1) host.afterAttachment = nested;
        else host.afterAlias = [](Fake& f, std::uint32_t, int) {
            ++f.nestedCalls;
            f.nestedResult = f.Read(*f.nestedProjection, Fake::secondAccessoryAlias, f.nestedOutput);
        };
        const auto before = host.calls;
        Output current;
        failAllocationAfter = 0;
        const auto result = host.Read(projection, Fake::firstAccessoryAlias, current);
        failAllocationAfter = -1;
        CHECK(result == MMS_OK && current.model == Fake::firstModelAlias && current.bone == 0);
        CHECK(host.nestedCalls > 0 && host.nestedResult == MMS_E_BUSY);
        host.nestedOutput.Unchanged();
        CHECK(host.calls.enumerate == before.enumerate && host.calls.attachment == before.attachment + 1);
        current.Guards(); host.NoSnapshots();
    }
}

void GenerationAndRemoval() {
    Fake host;
    AttachmentProjection projection;
    Output initial;
    CHECK(host.Read(projection, Fake::firstAccessoryAlias, initial) == MMS_OK);
    ++host.models[0].object.generation;
    host.modelAliases[0] = 0x3303;
    host.live.parentObject = host.models[0].object;
    ++host.revision;
    const auto before = host.calls;
    Output replaced;
    CHECK(host.Read(projection, Fake::firstAccessoryAlias, replaced) == MMS_OK && replaced.model == 0x3303 && replaced.bone == 0);
    CHECK(host.calls.describe > before.describe && host.calls.enumerate == before.enumerate + 2 &&
        host.calls.attachment == before.attachment + 1);
    // A native generation rejection must refresh the cached accessory ref
    // even when the selected opaque alias and ordinal are unchanged.
    ++host.accessories[0].object.generation; ++host.revision;
    const auto beforeGeneration = host.calls;
    CHECK(host.Read(projection, Fake::firstAccessoryAlias, replaced) == MMS_OK && replaced.model == 0x3303 && replaced.bone == 0);
    CHECK(host.calls.describe > beforeGeneration.describe && host.calls.enumerate == beforeGeneration.enumerate + 2 &&
        host.calls.attachment == beforeGeneration.attachment + 1);
    // A replacement occupying the same dense position has a fresh generation
    // and opaque ID. The old request must not resurrect its previous mapping.
    ++host.accessories[0].object.generation;
    host.accessoryAliases[0] = 0x7717;
    host.live.parentObject = Fake::secondModel; host.live.parentBone = {502, 602}; host.live.parentBoneIndex = 3;
    ++host.revision;
    Output removed;
    CHECK(host.Read(projection, Fake::firstAccessoryAlias, removed) == MMS_E_NOT_FOUND); removed.Unchanged();
    CHECK(host.Read(projection, 0x7717, replaced) == MMS_OK && replaced.model == Fake::secondModelAlias && replaced.bone == 3);
    CHECK(host.Read(projection, Fake::firstAccessoryAlias, removed) == MMS_E_NOT_FOUND); removed.Unchanged();
    CHECK(host.Read(projection, 0x7fff, removed) == MMS_E_NOT_FOUND); removed.Unchanged();
    host.NoSnapshots();
}

template<class Change> void RejectFresh(Change change, MmsResult expected) {
    Fake host;
    AttachmentProjection projection;
    change(host);
    Output output;
    CHECK(host.Read(projection, Fake::firstAccessoryAlias, output) == expected);
    output.Unchanged(); host.NoSnapshots();
}

void InvalidDiscoveryAndServices() {
    RejectFresh([](Fake& f) { f.api.h.size -= 8; }, MMS_E_VERSION);
    RejectFresh([](Fake& f) { f.api.h.major = 2; }, MMS_E_VERSION);
    RejectFresh([](Fake& f) { f.api.h.minor = 1; }, MMS_E_VERSION);
    RejectFresh([](Fake& f) { f.api.describeLiveObjects = nullptr; }, MMS_E_UNSUPPORTED);
    RejectFresh([](Fake& f) { f.api.readLiveObjects = nullptr; }, MMS_E_UNSUPPORTED);
    RejectFresh([](Fake& f) { f.api.readAccessoryAttachment = nullptr; }, MMS_E_UNSUPPORTED);
    RejectFresh([](Fake& f) { f.aliases.modelCount = nullptr; }, MMS_E_UNSUPPORTED);
    RejectFresh([](Fake& f) { f.aliases.accessoryCount = nullptr; }, MMS_E_UNSUPPORTED);
    RejectFresh([](Fake& f) { f.aliases.modelId = nullptr; }, MMS_E_UNSUPPORTED);
    RejectFresh([](Fake& f) { f.aliases.accessoryId = nullptr; }, MMS_E_UNSUPPORTED);
    RejectFresh([](Fake& f) { f.describeResult = MMS_E_BUSY; }, MMS_E_BUSY);
    RejectFresh([](Fake& f) { f.enumerationResult = MMS_E_FAILED; }, MMS_E_FAILED);
    RejectFresh([](Fake& f) { f.attachmentResult = MMS_E_UNSUPPORTED; }, MMS_E_UNSUPPORTED);
    RejectFresh([](Fake& f) { f.attachmentResult = MMS_E_STALE; }, MMS_E_STALE);
    RejectFresh([](Fake& f) { f.attachmentResult = MMS_E_NOT_READY; }, MMS_E_STALE);
    RejectFresh([](Fake& f) { f.attachmentResult = MMS_E_NOT_FOUND; }, MMS_E_STALE);
    RejectFresh([](Fake& f) { f.listHeader.size -= 1; }, MMS_E_FAILED);
    RejectFresh([](Fake& f) { f.listHeader.minor = 1; }, MMS_E_FAILED);
    RejectFresh([](Fake& f) { f.revision = 0; }, MMS_E_FAILED);
    RejectFresh([](Fake& f) { f.describedModelOverride = 65537; }, MMS_E_MEMORY);
    RejectFresh([](Fake& f) { f.mismatchModelCount = true; }, MMS_E_STALE);
    RejectFresh([](Fake& f) { f.modelAliases[0] = 0; }, MMS_E_CONFLICT);
    RejectFresh([](Fake& f) { f.modelAliases[1] = f.modelAliases[0]; }, MMS_E_CONFLICT);
    RejectFresh([](Fake& f) { f.accessoryAliases[0] = f.modelAliases[0]; }, MMS_E_CONFLICT);
    RejectFresh([](Fake& f) { f.models[1].object.id = f.models[0].object.id; }, MMS_E_CONFLICT);
    RejectFresh([](Fake& f) { f.accessories[0].object.id = f.models[0].object.id; }, MMS_E_CONFLICT);
    RejectFresh([](Fake& f) { f.models[0].h.size -= 1; }, MMS_E_CONFLICT);
    RejectFresh([](Fake& f) { f.models[0].h.minor = 1; }, MMS_E_CONFLICT);
    RejectFresh([](Fake& f) { f.models[0].kind = MMS_OBJECT_ACCESSORY; }, MMS_E_CONFLICT);
    RejectFresh([](Fake& f) { f.accessories[0].boneCount = 1; }, MMS_E_CONFLICT);
    RejectFresh([](Fake& f) { f.models[0].object.id = {}; }, MMS_E_CONFLICT);
    RejectFresh([](Fake& f) { f.accessories[0].object.generation = 0; }, MMS_E_CONFLICT);
    Fake host; AttachmentProjection projection; Output invalid;
    CHECK(host.Read(projection, 0, invalid) == MMS_E_ARGUMENT); invalid.Unchanged();
    CHECK(host.Read(projection, UINT64_C(0x100007001), invalid) == MMS_E_ARGUMENT); invalid.Unchanged();
    CHECK(!host.calls.describe && !host.calls.attachment); host.NoSnapshots();
}

void InvalidRelations() {
    RejectFresh([](Fake& f) { f.live.h.minor = 1; }, MMS_E_FAILED);
    RejectFresh([](Fake& f) { f.live.h.size -= 1; }, MMS_E_FAILED);
    RejectFresh([](Fake& f) { f.live.reserved = 1; }, MMS_E_FAILED);
    RejectFresh([](Fake& f) { f.live.parentObject.id = {}; }, MMS_E_FAILED);
    RejectFresh([](Fake& f) { f.live.parentObject.generation = 0; }, MMS_E_STALE);
    RejectFresh([](Fake& f) { f.live.parentObject.id = {999, 888}; }, MMS_E_STALE);
    RejectFresh([](Fake& f) { f.live.parentBone = {}; }, MMS_E_FAILED);
    RejectFresh([](Fake& f) { f.live.parentBoneIndex = 2; }, MMS_E_FAILED);
    RejectFresh([](Fake& f) { f.live.parentBoneIndex = UINT32_MAX; }, MMS_E_FAILED);
    RejectFresh([](Fake& f) { f.models[0].boneCount = UINT32_MAX; f.live.parentBoneIndex = std::uint32_t(INT32_MAX) + 1; }, MMS_E_FAILED);
    RejectFresh([](Fake& f) { f.live = {Header<MmsSceneAttachmentV1>(), {}, {1, 1}, UINT32_MAX, 0}; }, MMS_E_FAILED);
    RejectFresh([](Fake& f) { f.live = {Header<MmsSceneAttachmentV1>(), {}, {}, 0, 0}; }, MMS_E_FAILED);
}

void FailedReplacementKeepsBothMaps() {
    Fake host;
    AttachmentProjection projection;
    Output initial;
    CHECK(host.Read(projection, Fake::firstAccessoryAlias, initial) == MMS_OK && initial.model == Fake::firstModelAlias);
    host.AddAccessory(); host.modelAliases[0] = 0x9909;
    host.failingEnumerationKind = MMS_OBJECT_ACCESSORY; host.enumerationResult = MMS_E_FAILED;
    Output refused;
    CHECK(host.Read(projection, Fake::secondAccessoryAlias, refused) == MMS_E_FAILED); refused.Unchanged();
    host.RestoreFirstWorld(); host.enumerationResult = MMS_OK;
    const auto before = host.calls;
    Output recovered;
    CHECK(host.Read(projection, Fake::firstAccessoryAlias, recovered) == MMS_OK && recovered.model == Fake::firstModelAlias && recovered.bone == 0);
    CHECK(host.calls.describe > before.describe && host.calls.enumerate >= before.enumerate &&
        host.calls.aliasCount > before.aliasCount && host.calls.aliasId > before.aliasId);
    // A later successful replacement can still publish both directions.
    host.AddAccessory(); host.modelAliases[0] = 0x9909;
    CHECK(host.Read(projection, Fake::secondAccessoryAlias, recovered) == MMS_OK && recovered.model == 0x9909 && recovered.bone == 0);
    host.NoSnapshots();
}

void AllocationFailureKeepsPublishedMaps() {
    unsigned failures = 0;
    bool reachedSuccess = false;
    for (int allocation = 0; allocation != 128 && !reachedSuccess; ++allocation) {
        Fake host;
        AttachmentProjection projection;
        Output initial;
        CHECK(host.Read(projection, Fake::firstAccessoryAlias, initial) == MMS_OK && initial.model == Fake::firstModelAlias);
        host.AddAccessory(); host.modelAliases[0] = 0x9909;
        Output replacement;
        MmsResult result = MMS_E_FAILED;
        bool failed = false;
        failAllocationAfter = allocation;
        try { result = host.Read(projection, Fake::secondAccessoryAlias, replacement); }
        catch (const std::bad_alloc&) { failed = true; }
        catch (...) { failAllocationAfter = -1; throw; }
        failAllocationAfter = -1;
        if (failed) {
            ++failures; replacement.Unchanged();
            host.RestoreFirstWorld();
            const auto before = host.calls;
            Output recovered;
            CHECK(host.Read(projection, Fake::firstAccessoryAlias, recovered) == MMS_OK && recovered.model == Fake::firstModelAlias && recovered.bone == 0);
            CHECK(host.calls.describe > before.describe && host.calls.enumerate >= before.enumerate &&
                host.calls.aliasCount > before.aliasCount && host.calls.aliasId > before.aliasId);
        } else {
            CHECK(result == MMS_OK && replacement.model == 0x9909 && replacement.bone == 0);
            reachedSuccess = true;
        }
        host.NoSnapshots();
    }
    CHECK(reachedSuccess && failures >= 4);
    std::printf("Allocation failure points recovered without partial cache publication: %u\n", failures);
}

void AliasOnlyEnumerationFailureKeepsPublishedMapsWithoutRebuild() {
    Fake host;
    AttachmentProjection projection;
    Output initial;
    CHECK(host.Read(projection, Fake::firstAccessoryAlias, initial) == MMS_OK &&
        initial.model == Fake::firstModelAlias && initial.bone == 0);
    const auto revision = host.revision;
    const auto models = host.models.size(), accessories = host.accessories.size();
    host.modelAliases[0] = 0x9909;
    host.failingEnumerationKind = MMS_OBJECT_ACCESSORY;
    host.enumerationResult = MMS_E_FAILED;
    const auto beforeFailure = host.calls;
    Output refused;
    CHECK(host.Read(projection, Fake::firstAccessoryAlias, refused) == MMS_E_FAILED);
    refused.Unchanged();
    CHECK(host.calls.enumerate == beforeFailure.enumerate + 2 &&
        host.calls.attachment == beforeFailure.attachment);
    // Restore only the alias. Changing revision or native rows here would
    // permit a fresh rebuild to hide partial publication of either map.
    host.modelAliases[0] = Fake::firstModelAlias;
    host.enumerationResult = MMS_OK;
    CHECK(host.revision == revision && host.models.size() == models && host.accessories.size() == accessories);
    const auto beforeRecovery = host.calls;
    Output recovered;
    failAllocationAfter = 0;
    const auto result = host.Read(projection, Fake::firstAccessoryAlias, recovered);
    failAllocationAfter = -1;
    CHECK(result == MMS_OK && recovered.model == Fake::firstModelAlias && recovered.bone == 0);
    CHECK(host.calls.enumerate == beforeRecovery.enumerate &&
        host.calls.attachment == beforeRecovery.attachment + 1);
    recovered.Guards(); host.NoSnapshots();
}

void AliasOnlyAllocationFailureKeepsPublishedMapsWithoutRebuild() {
    unsigned failures = 0;
    bool reachedSuccess = false;
    for (int allocation = 0; allocation != 128 && !reachedSuccess; ++allocation) {
        Fake host;
        AttachmentProjection projection;
        Output initial;
        CHECK(host.Read(projection, Fake::firstAccessoryAlias, initial) == MMS_OK &&
            initial.model == Fake::firstModelAlias && initial.bone == 0);
        const auto revision = host.revision;
        const auto models = host.models.size(), accessories = host.accessories.size();
        host.modelAliases[0] = 0x9909;
        Output replacement;
        MmsResult result = MMS_E_FAILED;
        bool failed = false;
        failAllocationAfter = allocation;
        try { result = host.Read(projection, Fake::firstAccessoryAlias, replacement); }
        catch (const std::bad_alloc&) { failed = true; }
        catch (...) { failAllocationAfter = -1; throw; }
        failAllocationAfter = -1;
        CHECK(host.revision == revision && host.models.size() == models && host.accessories.size() == accessories);
        if (failed) {
            ++failures; replacement.Unchanged();
            host.modelAliases[0] = Fake::firstModelAlias;
            const auto beforeRecovery = host.calls;
            Output recovered;
            failAllocationAfter = 0;
            const auto recovery = host.Read(projection, Fake::firstAccessoryAlias, recovered);
            failAllocationAfter = -1;
            CHECK(recovery == MMS_OK && recovered.model == Fake::firstModelAlias && recovered.bone == 0);
            CHECK(host.calls.enumerate == beforeRecovery.enumerate &&
                host.calls.attachment == beforeRecovery.attachment + 1);
            recovered.Guards();
        } else {
            CHECK(result == MMS_OK && replacement.model == 0x9909 && replacement.bone == 0);
            replacement.Guards();
            reachedSuccess = true;
        }
        host.NoSnapshots();
    }
    CHECK(reachedSuccess && failures >= 4);
    std::printf("Alias-only allocation failure points recovered with no allocation or native rebuild: %u\n", failures);
}

MmsResult nativeResult = MMS_OK;
std::uint64_t nativeModel = 0;
std::int32_t nativeBone = -1;
unsigned nativeCalls = 0, rawAliasCalls = 0;
MmsResult MMS_CALL NativeAttachment(std::uint64_t id, std::uint64_t* model, std::int32_t* bone) {
    ++nativeCalls;
    if (id != Fake::firstAccessoryAlias) return MMS_E_ARGUMENT;
    *model = nativeModel; *bone = nativeBone;
    return nativeResult;
}
unsigned WINAPI RawAlias(int) { ++rawAliasCalls; return 0xbad; }

void ModernEntryNeverReadsRawBacking() {
    auto& runtime = mme_re::mmhack::runtime();
    struct Restore {
        mme_re::mmhack::Runtime& value;
        mme_re::mmhack::HostApi host = value.host;
        decltype(mme_re::mmhack::State::object_backings) backings = value.state.object_backings;
        ~Restore() { value.host = host; value.state.object_backings.swap(backings); }
    } restore{runtime};
    runtime.host = {};
    runtime.host.native_scene_host = true;
    runtime.host.pmd_id = RawAlias;
    runtime.state.object_backings.clear();
    runtime.state.object_backings[Fake::firstAccessoryAlias] = {reinterpret_cast<std::byte*>(std::uintptr_t(1)), L"invalid-raw-backing"};
    // If the entry fell through to its old ReadProcessMemory path, address
    // 0x241 would fail and the production entry would raise noncontinuable SEH.
    std::uint64_t model = 0x1234;
    int bone = 73;
    CHECK(GetAcsAttachedPmd(Fake::firstAccessoryAlias, &model, &bone) == FALSE && !model && bone == -1);
    CHECK(!nativeCalls && !rawAliasCalls);
    runtime.host.native_accessory_attachment = NativeAttachment;
    nativeResult = MMS_E_STALE; nativeModel = 0x5678; nativeBone = 4;
    model = 0x1234; bone = 73;
    CHECK(GetAcsAttachedPmd(Fake::firstAccessoryAlias, &model, &bone) == FALSE && !model && bone == -1);
    nativeResult = MMS_E_NOT_READY;
    CHECK(GetAcsAttachedPmd(Fake::firstAccessoryAlias, &model, &bone) == FALSE && !model && bone == -1);
    nativeResult = MMS_OK; nativeModel = 0xbeef; nativeBone = 0;
    CHECK(GetAcsAttachedPmd(Fake::firstAccessoryAlias, &model, &bone) == TRUE && model == 0xbeef && bone == 0);
    nativeModel = 0; nativeBone = -1;
    CHECK(GetAcsAttachedPmd(Fake::firstAccessoryAlias, &model, &bone) == FALSE && !model && bone == -1);
    runtime.host.native_scene_host = false;
    nativeModel = 0xabcd; nativeBone = 3;
    CHECK(GetAcsAttachedPmd(Fake::firstAccessoryAlias, &model, &bone) == TRUE && model == 0xabcd && bone == 3);
    CHECK(nativeCalls == 5 && rawAliasCalls == 0);
}
}

int main() {
    try {
        BasicAndSteadyRead();
        ProjectedAliasesResolveCurrentParent();
        WarmOrdinalAliasReuseReadsCurrentObject();
        WarmModelOrdinalAliasReuseReadsCurrentParent();
        WarmWholeCohortRejectsAmbiguousAliases();
        WarmUnrelatedReplacementRefreshesWholeCohort();
        WarmUnrelatedAliasChangeRefreshesWithoutNativeRevision();
        CallbackDriftRejectsWithoutPublishingOutput();
        DiscoveryCallbackDriftDoesNotPublishPartialCohort();
        RecursiveCallbacksDoNotOverwriteScratch();
        ProxyAliasesChangeWithoutNativeIdentityChange();
        DenseOrderChangesKeepStableIdentity();
        GenerationAndRemoval();
        InvalidDiscoveryAndServices();
        InvalidRelations();
        FailedReplacementKeepsBothMaps();
        AllocationFailureKeepsPublishedMaps();
        AliasOnlyEnumerationFailureKeepsPublishedMapsWithoutRebuild();
        AliasOnlyAllocationFailureKeepsPublishedMapsWithoutRebuild();
        ModernEntryNeverReadsRawBacking();
        std::printf("Facade native attachment projection and modern MMHack boundary PASS checks=%u\n", checks);
        return 0;
    } catch (const std::exception& error) {
        failAllocationAfter = -1;
        std::fprintf(stderr, "FAIL: %s\n", error.what());
        return 1;
    }
}
