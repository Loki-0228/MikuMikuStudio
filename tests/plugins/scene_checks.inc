#include "render_image_store.hpp"

static void SceneTextureImageChecks() {
    auto data = std::make_shared<SceneData>();
    data->supported = MMS_CHANNEL_TEXTURES;
    data->sceneGeneration = 4;
    const MmsObjectRef first{{1,1},1}, second{{1,2},1};
    const MmsId firstTexture{2,1}, secondTexture{2,2}, screenTexture{2,3};
    const auto addObject = [&](MmsObjectRef owner, std::initializer_list<MmsId> ids) {
        SceneData::Channels object;
        object.object.h = Header<MmsObjectV1>();
        object.object.object = owner;
        std::vector<MmsTextureV1> rows;
        for (MmsId id : ids) {
            MmsTextureV1 row{};
            row.h = Header<MmsTextureV1>();
            row.id = id;
            rows.push_back(row);
        }
        object.values[MMS_CHANNEL_TEXTURES] = data->Keep(std::move(rows));
        data->objects.push_back(std::move(object));
    };
    addObject(first, {firstTexture, screenTexture});
    addObject(second, {secondTexture});
    data->virtualTextures.insert(screenTexture);

    RenderImageStore images;
    RenderImageStore::Client firstImages, secondImages;
    firstImages.owner = secondImages.owner = &images;
    SceneClient client, stranger;
    const auto imageApi = client.textureImages = images.Api(firstImages);
    const auto otherImages = stranger.textureImages = images.Api(secondImages);
    enum class Outcome { success, errorAfterAllocation, throwAfterAllocation, emptySuccess };
    auto outcome = Outcome::success;
    MmsHandle produced = 0;
    int calls = 0;
    auto capture = [&](uint64_t generation, const MmsTextureV1& row, const MmsRenderImageApiV1& api, MmsHandle* out) -> MmsResult {
        ++calls;
        if (generation != 4 || !Same(row.id, firstTexture)) return MMS_E_STALE;
        if (outcome == Outcome::emptySuccess) return MMS_OK;
        MmsRenderImageDescV1 desc{};
        desc.h = Header<MmsRenderImageDescV1>();
        desc.width = desc.height = 1;
        desc.rowStride = 4;
        desc.format = MMS_IMAGE_BGRA8;
        desc.colorSpace = MMS_IMAGE_COLOR_SRGB;
        desc.alphaMode = MMS_IMAGE_ALPHA_STRAIGHT;
        const uint8_t pixel[]{10,20,30,128};
        if (auto status = api.createCpu(api.context, &desc, {pixel, sizeof(pixel)}, out)) return status;
        produced = *out;
        if (outcome == Outcome::throwAfterAllocation) throw std::runtime_error("producer failure");
        return outcome == Outcome::errorAfterAllocation ? MMS_E_FAILED : MMS_OK;
    };
    auto scene = std::make_unique<SceneStore>(
        [&](const MmsSceneQueryV1&, auto& out) { out = data; return MMS_OK; },
        std::function<bool(MmsId)>{}, capture);
    MmsSceneApiV1 api{}, other{};
    CHECK(scene->Api(client, api) == MMS_OK && scene->Api(stranger, other) == MMS_OK);
    MmsSceneQueryV1 query{};
    query.h = Header<MmsSceneQueryV1>();
    query.flags = MMS_SCENE_CURRENT_TIME;
    query.channels = MMS_CHANNEL_TEXTURES;
    query.objects = {&first, 1, sizeof(first), 1};
    MmsSnapshotV1 snapshot{};
    CHECK(api.acquire(api.context, &query, &snapshot) == MMS_OK);

    MmsHandle image = 17;
    CHECK(other.acquireTextureImage(other.context, snapshot.handle, first, firstTexture, &image) == MMS_E_STALE);
    CHECK(api.acquireTextureImage(api.context, snapshot.handle, second, secondTexture, &image) == MMS_E_NOT_FOUND);
    CHECK(api.acquireTextureImage(api.context, snapshot.handle, first, secondTexture, &image) == MMS_E_NOT_FOUND);
    CHECK(api.acquireTextureImage(api.context, snapshot.handle, first, screenTexture, &image) == MMS_E_UNSUPPORTED);
    CHECK(calls == 0 && image == 17);

    MmsRenderImageInfoV1 info{};
    for (auto failure : {Outcome::errorAfterAllocation, Outcome::throwAfterAllocation, Outcome::emptySuccess}) {
        outcome = failure;
        produced = 0;
        CHECK(api.acquireTextureImage(api.context, snapshot.handle, first, firstTexture, &image) == MMS_E_FAILED);
        CHECK(image == 17);
        if (failure != Outcome::emptySuccess) {
            CHECK(produced && imageApi.describe(imageApi.context, produced, &info) == MMS_E_NOT_FOUND);
        }
    }
    outcome = Outcome::success;
    CHECK(api.acquireTextureImage(api.context, snapshot.handle, first, firstTexture, &image) == MMS_OK && image == produced);
    CHECK(otherImages.release(otherImages.context, image) == MMS_E_NOT_FOUND);
    api.release(api.context, snapshot.handle);
    scene.reset();
    data.reset();
    MmsRenderImageMapV1 mapping{};
    CHECK(imageApi.mapRead(imageApi.context, image, &mapping) == MMS_OK);
    CHECK(imageApi.release(imageApi.context, image) == MMS_OK);
    const uint8_t expected[]{10,20,30,128};
    CHECK(mapping.byteCount == sizeof(expected) && std::memcmp(mapping.pixels, expected, sizeof(expected)) == 0);
    CHECK(imageApi.unmap(imageApi.context, mapping.mapping) == MMS_OK && !images.HasLeases(firstImages));
}

static void SceneEditorFlagChecks() {
    RenderImageStore images;
    RenderImageStore::Client imageClient;
    imageClient.owner = &images;
    SceneClient client;
    client.textureImages = images.SceneTextureApi(imageClient);
    int snapshots = 0, reads = 0;
    const SceneStore::Capture sceneCapture = [&](const auto&, auto&) { ++snapshots; return MMS_E_FAILED; };
    const SceneStore::TextureCapture textureCapture = [](auto, const auto&, const auto&, auto*) { return MMS_E_FAILED; };
    MmsSceneApiV1 api{};
    SceneStore older(sceneCapture, {}, textureCapture);
    SceneClient olderClient;
    olderClient.textureImages = client.textureImages;
    CHECK(older.Api(olderClient, api) == MMS_OK && !api.readEditorFlags);

    uint64_t enabled = MMS_SCENE_EDITOR_GROUND_SHADOW;
    MmsResult status = MMS_OK;
    constexpr uint64_t known = MMS_SCENE_EDITOR_GROUND_SHADOW | MMS_SCENE_EDITOR_WIREFRAME;
    SceneStore store(sceneCapture, {}, textureCapture, [&](MmsSceneEditorFlagsV1& flags) {
        ++reads;
        flags.known = known;
        flags.enabled = enabled;
        return status;
    });
    CHECK(store.Api(client, api) == MMS_OK && api.h.size == sizeof(api) &&
        api.h.major == 1 && api.h.minor == 0 && api.acquireTextureImage && api.readEditorFlags);
    auto* context = api.context;
    struct Extended { MmsSceneEditorFlagsV1 flags; uint64_t canary; };
    Extended result{{{sizeof(Extended), 1, 0}, 0, 0}, 0x76543210};
    CHECK(api.readEditorFlags(context, &result.flags) == MMS_OK);
    CHECK(result.flags.known == known && result.flags.enabled == MMS_SCENE_EDITOR_GROUND_SHADOW);
    enabled = MMS_SCENE_EDITOR_WIREFRAME;
    CHECK(api.readEditorFlags(context, &result.flags) == MMS_OK && result.flags.enabled == enabled);
    CHECK(reads == 2 && snapshots == 0 && !store.HasLeases(client) && result.canary == 0x76543210);

    const MmsSceneEditorFlagsV1 marker{Header<MmsSceneEditorFlagsV1>(), 531, 122};
    auto flags = marker;
    status = MMS_E_NOT_READY;
    CHECK(api.readEditorFlags(context, &flags) == MMS_E_NOT_READY && reads == 3);
    CHECK(std::memcmp(&flags, &marker, sizeof(flags)) == 0);
    CHECK(api.readEditorFlags(context, nullptr) == MMS_E_ARGUMENT && api.readEditorFlags(nullptr, &flags) == MMS_E_ARGUMENT);
    for (MmsHeader invalid : {MmsHeader{sizeof(flags)-1,1,0}, MmsHeader{sizeof(flags),2,0}, MmsHeader{sizeof(flags),1,1}}) {
        flags.h = invalid;
        const auto before = flags;
        CHECK(api.readEditorFlags(context, &flags) == MMS_E_ARGUMENT && std::memcmp(&flags, &before, sizeof(flags)) == 0);
    }
    flags = marker;
    MmsResult workerResult = MMS_OK;
    std::thread worker([&] { workerResult = api.readEditorFlags(context, &flags); });
    worker.join();
    CHECK(workerResult == MMS_E_THREAD);
    client.stopping = true;
    CHECK(api.readEditorFlags(context, &flags) == MMS_E_NOT_READY);
    client.stopping = false;
    client.store = nullptr;
    CHECK(api.readEditorFlags(context, &flags) == MMS_E_NOT_READY);
    CHECK(reads == 3 && std::memcmp(&flags, &marker, sizeof(flags)) == 0 && snapshots == 0);
}

static void SceneLiveAccessChecks() {
    const MmsObjectRef modelA{{71, 81}, 2}, modelB{{72, 82}, 3}, accessory{{73, 83}, 4};
    const MmsId boneA{91, 101}, boneB{92, 102};
    MmsSceneLiveObjectV1 models[]{{Header<MmsSceneLiveObjectV1>(), modelA, MMS_OBJECT_MODEL, 2},
                                {Header<MmsSceneLiveObjectV1>(), modelB, MMS_OBJECT_MODEL, 7}};
    MmsSceneLiveObjectV1 accessories[]{{Header<MmsSceneLiveObjectV1>(), accessory, MMS_OBJECT_ACCESSORY, 0}};
    SceneClient client;
    uint64_t revision = 44;
    uint32_t modelCount = 2;
    bool prepared = false, bound = true, throwDescribe = false, throwRead = false, throwAttachment = false;
    bool stopDuringDescribe = false, unbindDuringAttachment = false;
    unsigned snapshots = 0, descriptions = 0, reads = 0, attachments = 0, malformed = 0, describeFault = 0;
    MmsResult describeResult = MMS_OK, readResult = MMS_OK, attachmentResult = MMS_OK;
    MmsObjectRef parent = modelA;
    MmsId parentBone = boneA;
    uint32_t parentIndex = 0;
    SceneStore::Capture capture = [&](const auto&, auto&) { ++snapshots; return MMS_E_FAILED; };
    SceneLiveAccess live;
    live.describe = [&](MmsSceneObjectListV1& out) {
        ++descriptions;
        out = {Header<MmsSceneObjectListV1>(), revision, modelCount, 1};
        if (describeFault == 1) out.revision = 0;
        if (describeFault == 2) out.h.minor = 1;
        if (throwDescribe) throw std::runtime_error("live describe failure");
        if (stopDuringDescribe) client.stopping = true;
        if (describeResult == MMS_OK) prepared = true;
        return describeResult;
    };
    live.read = [&](uint64_t wanted, uint32_t kind, uint32_t first, uint32_t count, MmsSceneLiveObjectV1* out) {
        ++reads;
        if (throwRead) throw std::runtime_error("live range failure before publication");
        if (readResult != MMS_OK) return readResult;
        if (!prepared) return MMS_E_NOT_READY;
        if (wanted != revision) return MMS_E_STALE;
        const auto available = kind == MMS_OBJECT_MODEL ? modelCount : 1u;
        if (first > available || count > available - first) return MMS_E_ARGUMENT;
        const auto* source = kind == MMS_OBJECT_MODEL ? models : accessories;
        if (count) std::memcpy(out, source + first, count * sizeof(*out));
        return MMS_OK;
    };
    live.attachment = [&](MmsObjectRef wanted, MmsSceneAttachmentV1& out) {
        ++attachments;
        if (throwAttachment) throw std::runtime_error("live attachment failure");
        if (!prepared) return MMS_E_NOT_READY;
        if (!Same(wanted.id, accessory.id)) return MMS_E_NOT_FOUND;
        if (!Same(wanted, accessory)) return MMS_E_STALE;
        out = {Header<MmsSceneAttachmentV1>(), {}, {}, UINT32_MAX, 0};
        if (bound) { out.parentObject = parent; out.parentBone = parentBone; out.parentBoneIndex = parentIndex; }
        if (malformed == 1) out.h.minor = 1;
        if (malformed == 2) out.reserved = 1;
        if (malformed == 3) out.parentObject.generation = 0;
        if (malformed == 4) out.parentBone = {};
        if (malformed == 5) out.parentBoneIndex = UINT32_MAX;
        if (malformed == 6) out.parentObject.id = {};
        if (unbindDuringAttachment) client.store = nullptr;
        return attachmentResult;
    };

    SceneStore unsupported(capture);
    SceneClient unsupportedClient;
    MmsSceneApiV1 api{};
    CHECK(unsupported.Api(unsupportedClient, api) == MMS_OK && !api.describeLiveObjects &&
        !api.readLiveObjects && !api.readAccessoryAttachment);
    auto incomplete = live;
    incomplete.attachment = {};
    SceneStore partial(capture, {}, {}, {}, std::move(incomplete));
    SceneClient partialClient;
    CHECK(partial.Api(partialClient, api) == MMS_OK && !api.describeLiveObjects &&
        !api.readLiveObjects && !api.readAccessoryAttachment);

    SceneStore store(capture, {}, {}, {}, std::move(live));
    CHECK(store.Api(client, api) == MMS_OK && api.h.size == sizeof(api) && api.h.major == 1 && api.h.minor == 0 &&
        api.describeLiveObjects && api.readLiveObjects && api.readAccessoryAttachment);
    MmsSceneLiveObjectV1 rows[3]{};
    std::memset(rows, 0x6b, sizeof(rows));
    unsigned char originalRows[sizeof(rows)]; std::memcpy(originalRows, rows, sizeof(rows));
    CHECK(api.readLiveObjects(api.context, revision, MMS_OBJECT_MODEL, 0, 2, rows) == MMS_E_NOT_READY &&
        std::memcmp(rows, originalRows, sizeof(rows)) == 0);
    struct ListReply { MmsSceneObjectListV1 value; uint64_t canary; } list{{{sizeof(ListReply), 1, 0}, 902, 903, 904}, 905};
    CHECK(api.describeLiveObjects(api.context, &list.value) == MMS_OK && list.value.revision == revision &&
        list.value.models == 2 && list.value.accessories == 1 && list.canary == 905);
    CHECK(api.readLiveObjects(api.context, revision, MMS_OBJECT_MODEL, 0, 2, rows) == MMS_OK &&
        std::memcmp(rows, models, sizeof(models)) == 0 &&
        std::memcmp(reinterpret_cast<unsigned char*>(rows) + sizeof(models), originalRows + sizeof(models), sizeof(rows[2])) == 0);
    CHECK(api.readLiveObjects(api.context, revision, MMS_OBJECT_ACCESSORY, 0, 1, rows) == MMS_OK &&
        std::memcmp(rows, accessories, sizeof(accessories)) == 0);
    CHECK(api.readLiveObjects(api.context, revision, MMS_OBJECT_MODEL, 2, 0, nullptr) == MMS_OK);
    CHECK(api.readLiveObjects(api.context, revision, MMS_OBJECT_MODEL, 3, 0, nullptr) == MMS_E_ARGUMENT);
    const auto readCalls = reads;
    CHECK(api.readLiveObjects(api.context, 0, MMS_OBJECT_MODEL, 0, 1, rows) == MMS_E_ARGUMENT);
    CHECK(api.readLiveObjects(api.context, revision, 0, 0, 1, rows) == MMS_E_ARGUMENT);
    CHECK(api.readLiveObjects(api.context, revision, MMS_OBJECT_MODEL, 0, 1, nullptr) == MMS_E_ARGUMENT);
    CHECK(api.readLiveObjects(api.context, revision, MMS_OBJECT_MODEL, UINT32_MAX, 1, rows) == MMS_E_ARGUMENT && reads == readCalls);
    std::memcpy(rows, originalRows, sizeof(rows));
    CHECK(api.readLiveObjects(api.context, revision, MMS_OBJECT_MODEL, 1, 2, rows) == MMS_E_ARGUMENT &&
        std::memcmp(rows, originalRows, sizeof(rows)) == 0);
    CHECK(api.readLiveObjects(api.context, revision - 1, MMS_OBJECT_MODEL, 0, 0, nullptr) == MMS_E_STALE);
    readResult = MMS_E_BUSY;
    CHECK(api.readLiveObjects(api.context, revision, MMS_OBJECT_MODEL, 0, 2, rows) == MMS_E_BUSY &&
        std::memcmp(rows, originalRows, sizeof(rows)) == 0);
    readResult = MMS_OK; throwRead = true;
    CHECK(api.readLiveObjects(api.context, revision, MMS_OBJECT_MODEL, 0, 2, rows) == MMS_E_FAILED &&
        std::memcmp(rows, originalRows, sizeof(rows)) == 0);
    throwRead = false;

    struct ParentReply { MmsSceneAttachmentV1 value; uint64_t canary; } relation{
        {{sizeof(ParentReply), 1, 0}, {}, {}, UINT32_MAX, 0}, 991};
    CHECK(api.readAccessoryAttachment(api.context, accessory, &relation.value) == MMS_OK &&
        Same(relation.value.parentObject, modelA) && Same(relation.value.parentBone, boneA) &&
        relation.value.parentBoneIndex == 0 && !relation.value.reserved && relation.canary == 991);
    // Changing the current host callback input is visible without registering
    // any motion key, reopening a source or acquiring a scene snapshot.
    parent = modelB; parentBone = boneB; parentIndex = 6;
    CHECK(api.readAccessoryAttachment(api.context, accessory, &relation.value) == MMS_OK &&
        Same(relation.value.parentObject, modelB) && Same(relation.value.parentBone, boneB) &&
        relation.value.parentBoneIndex == 6 && snapshots == 0 && !store.HasLeases(client));
    bound = false;
    CHECK(api.readAccessoryAttachment(api.context, accessory, &relation.value) == MMS_OK &&
        Empty(relation.value.parentObject.id) && !relation.value.parentObject.generation &&
        Empty(relation.value.parentBone) && relation.value.parentBoneIndex == UINT32_MAX && relation.canary == 991);
    bound = true;
    const auto marker = relation;
    attachmentResult = MMS_E_NOT_READY;
    CHECK(api.readAccessoryAttachment(api.context, accessory, &relation.value) == MMS_E_NOT_READY &&
        std::memcmp(&relation, &marker, sizeof(marker)) == 0);
    attachmentResult = MMS_OK;
    for (malformed = 1; malformed <= 6; ++malformed) {
        CHECK(api.readAccessoryAttachment(api.context, accessory, &relation.value) == MMS_E_FAILED &&
            std::memcmp(&relation, &marker, sizeof(marker)) == 0);
    }
    malformed = 0; throwAttachment = true;
    CHECK(api.readAccessoryAttachment(api.context, accessory, &relation.value) == MMS_E_FAILED &&
        std::memcmp(&relation, &marker, sizeof(marker)) == 0);
    throwAttachment = false;
    CHECK(api.readAccessoryAttachment(api.context, {accessory.id, accessory.generation + 1}, &relation.value) == MMS_E_STALE);
    CHECK(api.readAccessoryAttachment(api.context, modelA, &relation.value) == MMS_E_NOT_FOUND);
    const auto attachmentCalls = attachments;
    CHECK(api.readAccessoryAttachment(api.context, {}, &relation.value) == MMS_E_ARGUMENT);
    CHECK(api.readAccessoryAttachment(api.context, {accessory.id, 0}, &relation.value) == MMS_E_ARGUMENT);
    CHECK(api.readAccessoryAttachment(api.context, accessory, nullptr) == MMS_E_ARGUMENT && attachments == attachmentCalls);
    CHECK(api.describeLiveObjects(api.context, nullptr) == MMS_E_ARGUMENT);

    for (MmsHeader invalid : {MmsHeader{sizeof(list.value) - 1, 1, 0}, MmsHeader{sizeof(list.value), 2, 0},
                             MmsHeader{sizeof(list.value), 1, 1}}) {
        auto rejected = list; rejected.value.h = invalid; const auto before = rejected;
        CHECK(api.describeLiveObjects(api.context, &rejected.value) == MMS_E_ARGUMENT &&
            std::memcmp(&rejected, &before, sizeof(before)) == 0);
        auto badParent = relation;
        badParent.value.h = {invalid.size == sizeof(list.value) - 1 ? uint32_t(sizeof(relation.value) - 1)
                                                                  : uint32_t(sizeof(relation.value)),
                            invalid.major, invalid.minor};
        const auto oldParent = badParent;
        CHECK(api.readAccessoryAttachment(api.context, accessory, &badParent.value) == MMS_E_ARGUMENT &&
            std::memcmp(&badParent, &oldParent, sizeof(oldParent)) == 0);
    }
    const auto listMarker = list;
    describeResult = MMS_E_STALE;
    CHECK(api.describeLiveObjects(api.context, &list.value) == MMS_E_STALE && std::memcmp(&list, &listMarker, sizeof(list)) == 0);
    describeResult = MMS_OK; throwDescribe = true;
    CHECK(api.describeLiveObjects(api.context, &list.value) == MMS_E_FAILED && std::memcmp(&list, &listMarker, sizeof(list)) == 0);
    throwDescribe = false;
    for (describeFault = 1; describeFault <= 2; ++describeFault) {
        CHECK(api.describeLiveObjects(api.context, &list.value) == MMS_E_FAILED &&
            std::memcmp(&list, &listMarker, sizeof(list)) == 0);
    }
    describeFault = 0;
    modelCount = 1; ++revision;
    CHECK(api.readLiveObjects(api.context, revision - 1, MMS_OBJECT_MODEL, 0, 1, rows) == MMS_E_STALE &&
        std::memcmp(rows, originalRows, sizeof(rows)) == 0);
    CHECK(api.describeLiveObjects(api.context, &list.value) == MMS_OK && list.value.revision == revision && list.value.models == 1);

    const auto finalList = list;
    const auto finalParent = relation;
    const auto callsBeforeWorker = descriptions + reads + attachments;
    MmsResult threadResults[3]{MMS_OK, MMS_OK, MMS_OK};
    std::thread worker([&] {
        threadResults[0] = api.describeLiveObjects(api.context, &list.value);
        threadResults[1] = api.readLiveObjects(api.context, revision, MMS_OBJECT_MODEL, 0, 1, rows);
        threadResults[2] = api.readAccessoryAttachment(api.context, accessory, &relation.value);
    });
    worker.join();
    CHECK(threadResults[0] == MMS_E_THREAD && threadResults[1] == MMS_E_THREAD && threadResults[2] == MMS_E_THREAD &&
        descriptions + reads + attachments == callsBeforeWorker);
    const auto rejectRetired = [&] {
        CHECK(api.describeLiveObjects(api.context, &list.value) == MMS_E_NOT_READY);
        CHECK(api.readLiveObjects(api.context, revision, MMS_OBJECT_MODEL, 0, 1, rows) == MMS_E_NOT_READY);
        CHECK(api.readAccessoryAttachment(api.context, accessory, &relation.value) == MMS_E_NOT_READY);
        CHECK(std::memcmp(&list, &finalList, sizeof(list)) == 0 && std::memcmp(&relation, &finalParent, sizeof(relation)) == 0 &&
            std::memcmp(rows, originalRows, sizeof(rows)) == 0);
    };
    client.stopping = true; rejectRetired();
    client.stopping = false; client.store = nullptr; rejectRetired();
    CHECK(descriptions + reads + attachments == callsBeforeWorker);
    CHECK(store.Api(client, api) == MMS_OK);
    stopDuringDescribe = true;
    CHECK(api.describeLiveObjects(api.context, &list.value) == MMS_E_NOT_READY && std::memcmp(&list, &finalList, sizeof(list)) == 0);
    stopDuringDescribe = false; client.stopping = false; unbindDuringAttachment = true;
    CHECK(api.readAccessoryAttachment(api.context, accessory, &relation.value) == MMS_E_NOT_READY &&
        std::memcmp(&relation, &finalParent, sizeof(relation)) == 0);
    CHECK(api.describeLiveObjects(nullptr, &list.value) == MMS_E_ARGUMENT &&
        api.readLiveObjects(nullptr, revision, MMS_OBJECT_MODEL, 0, 1, rows) == MMS_E_ARGUMENT &&
        api.readAccessoryAttachment(nullptr, accessory, &relation.value) == MMS_E_ARGUMENT);
    CHECK(snapshots == 0 && !store.HasLeases(client));
}

static void SceneNameAccessChecks() {
    const MmsObjectRef object{{301, 401}, 9};
    const MmsId element{501, 601};
    SceneClient client;
    MmsSceneApiV1 api{};
    unsigned captures = 0, names = 0;
    unsigned fault = 0;
    bool stopping = false, unbinding = false, nesting = false;
    MmsResult providerResult = MMS_OK, nestedResult = MMS_OK;
    const std::string label = "骨骼材质\xf0\x9f\x8e\xb5";
    std::string source = label;
    MmsSceneNameQueryV1 seen{};
    MmsSceneNameQueryV1* changingQuery = nullptr;
    const SceneStore::Capture capture = [&](const auto&, auto&) { ++captures; return MMS_E_FAILED; };
    SceneStore missing(capture);
    SceneClient missingClient;
    MmsSceneApiV1 absent{};
    CHECK(missing.Api(missingClient, absent) == MMS_OK && !absent.readName && !absent.readSourcePath);
    SceneLiveAccess live;
    live.name = [&](const MmsSceneNameQueryV1& query, MmsSceneNameInfoV1& info, std::string& text) -> MmsResult {
        ++names; seen = query;
        info = {Header<MmsSceneNameInfoV1>(),
            query.kind == MMS_SCENE_NAME_OBJECT ? object.id :
                query.kind == MMS_SCENE_NAME_RENDER_MATERIAL ? MmsId{} : element,
            source.size()};
        text = source;
        if (!Same(query.object.id, object.id)) return MMS_E_NOT_FOUND;
        if (!Same(query.object, object)) return MMS_E_STALE;
        if (changingQuery) *changingQuery = {};
        if (nesting) {
            MmsSceneNameInfoV1 nested{Header<MmsSceneNameInfoV1>(), {91, 92}, 93};
            const auto before = nested;
            char bytes[]{'x', 'y', 'z'};
            nestedResult = api.readName(api.context, &query, &nested, bytes, sizeof(bytes));
            CHECK(std::memcmp(&nested, &before, sizeof(nested)) == 0 && bytes[0] == 'x' && bytes[2] == 'z');
        }
        if (fault == 1) --info.h.size;
        if (fault == 2) ++info.h.size;
        if (fault == 3) ++info.h.major;
        if (fault == 4) ++info.h.minor;
        if (fault == 5) ++info.utf8Bytes;
        if (fault == 6) info.element = {};
        if (fault == 7) info.element = {999, 998};
        if (fault == 8) { text = "\xc0\xaf"; info.utf8Bytes = text.size(); }
        if (fault == 9) { text = std::string("a\0b", 3); info.utf8Bytes = text.size(); }
        if (fault == 10) throw std::runtime_error("name provider failure after staging");
        if (fault == 11) throw std::bad_alloc();
        if (stopping) client.stopping = true;
        if (unbinding) client.store = nullptr;
        return providerResult;
    };
    SceneStore store(capture, {}, {}, {}, std::move(live));
    CHECK(store.Api(client, api) == MMS_OK && api.readName && !api.describeLiveObjects &&
        !api.readLiveObjects && !api.readAccessoryAttachment && !api.readSourcePath);
    MmsSceneNameQueryV1 query{Header<MmsSceneNameQueryV1>(), object, {},
        MMS_SCENE_NAME_BONE, 0, MMS_SCENE_NAME_PRIMARY, MMS_SCENE_NAME_RAW};
    const MmsSceneNameInfoV1 marker{Header<MmsSceneNameInfoV1>(), {71, 72}, 73};
    struct Reply { MmsSceneNameInfoV1 info; uint64_t canary; };
    struct TextReply { uint64_t before; char bytes[64]; uint64_t after; };
    const auto makeText = [] {
        TextReply value{}; value.before = UINT64_C(0x1122334455667788);
        std::memset(value.bytes, '*', sizeof(value.bytes)); value.after = UINT64_C(0x8877665544332211);
        return value;
    };
    const auto reject = [&](const MmsSceneNameQueryV1& request, MmsResult expected) {
        Reply reply{marker, UINT64_C(0x99aabbccddeeff00)};
        const auto before = reply;
        auto text = makeText(); const auto textBefore = text;
        CHECK(api.readName(api.context, &request, &reply.info, text.bytes, sizeof(text.bytes)) == expected);
        CHECK(std::memcmp(&reply, &before, sizeof(reply)) == 0 && std::memcmp(&text, &textBefore, sizeof(text)) == 0);
    };
    Reply reply{marker, UINT64_C(0x99aabbccddeeff00)};
    auto text = makeText();
    CHECK(api.readName(api.context, &query, &reply.info, nullptr, 0) == MMS_OK &&
        Same(reply.info.element, element) && reply.info.utf8Bytes == label.size());
    CHECK(api.readName(api.context, &query, &reply.info, text.bytes, label.size() + 1) == MMS_OK &&
        std::memcmp(text.bytes, label.c_str(), label.size() + 1) == 0 &&
        text.bytes[label.size() + 1] == '*' && reply.canary == UINT64_C(0x99aabbccddeeff00));
    CHECK(text.before == UINT64_C(0x1122334455667788) && text.after == UINT64_C(0x8877665544332211));
    for (auto kind : {MMS_SCENE_NAME_OBJECT, MMS_SCENE_NAME_BONE, MMS_SCENE_NAME_MORPH,
                      MMS_SCENE_NAME_MATERIAL, MMS_SCENE_NAME_RENDER_MATERIAL}) {
        for (auto language : {MMS_SCENE_NAME_PRIMARY, MMS_SCENE_NAME_ALTERNATE, MMS_SCENE_NAME_UI}) {
            for (auto form : {MMS_SCENE_NAME_RAW, MMS_SCENE_NAME_DISPLAY}) {
                auto request = query; request.kind = kind; request.language = language; request.form = form;
                auto info = marker;
                CHECK(api.readName(api.context, &request, &info, nullptr, 0) == MMS_OK);
                CHECK(seen.kind == kind && seen.language == language && seen.form == form && Same(seen.object, object));
                CHECK(kind == MMS_SCENE_NAME_RENDER_MATERIAL ? Empty(info.element) :
                    Same(info.element, kind == MMS_SCENE_NAME_OBJECT ? object.id : element));
            }
        }
    }
    auto expected = query; expected.expectedElement = element;
    auto info = marker;
    CHECK(api.readName(api.context, &expected, &info, nullptr, 0) == MMS_OK);
    expected.expectedElement = {1, 2}; reject(expected, MMS_E_STALE);
    expected.kind = MMS_SCENE_NAME_RENDER_MATERIAL;
    const auto beforeUnsupported = names;
    reject(expected, MMS_E_UNSUPPORTED); CHECK(names == beforeUnsupported);
    expected.kind = MMS_SCENE_NAME_OBJECT; expected.expectedElement = object.id;
    CHECK(api.readName(api.context, &expected, &info, nullptr, 0) == MMS_OK);
    expected.expectedElement = element; reject(expected, MMS_E_STALE);

    for (auto invalid : {MmsHeader{sizeof(query)-1, 1, 0}, MmsHeader{sizeof(query)+1, 1, 0},
                         MmsHeader{sizeof(query), 2, 0}, MmsHeader{sizeof(query), 1, 1}}) {
        auto bad = query; bad.h = invalid; reject(bad, MMS_E_ARGUMENT);
    }
    for (unsigned field = 0; field != 6; ++field) {
        auto bad = query;
        if (field == 0) bad.object.id = {};
        if (field == 1) bad.object.generation = 0;
        if (field == 2) bad.kind = MMS_SCENE_NAME_RENDER_MATERIAL + 1;
        if (field == 3) bad.language = MMS_SCENE_NAME_UI + 1;
        if (field == 4) bad.form = MMS_SCENE_NAME_DISPLAY + 1;
        if (field == 5) { bad.kind = MMS_SCENE_NAME_OBJECT; bad.index = 1; }
        reject(bad, MMS_E_ARGUMENT);
    }
    for (auto invalid : {MmsHeader{sizeof(info)-1, 1, 0}, MmsHeader{sizeof(info)+1, 1, 0},
                         MmsHeader{sizeof(info), 2, 0}, MmsHeader{sizeof(info), 1, 1}}) {
        info = marker; info.h = invalid; const auto before = info;
        const auto beforeCalls = names;
        CHECK(api.readName(api.context, &query, &info, nullptr, 0) == MMS_E_ARGUMENT &&
            std::memcmp(&info, &before, sizeof(info)) == 0 && names == beforeCalls);
    }
    for (auto capacity : {uint64_t(0), uint64_t(label.size())}) {
        reply = {marker, UINT64_C(0x99aabbccddeeff00)}; const auto before = reply;
        text = makeText(); const auto textBefore = text;
        CHECK(api.readName(api.context, &query, &reply.info, text.bytes, capacity) == MMS_E_MEMORY &&
            std::memcmp(&reply, &before, sizeof(reply)) == 0 && std::memcmp(&text, &textBefore, sizeof(text)) == 0);
    }
    info = marker; const auto infoBefore = info;
    CHECK(api.readName(api.context, &query, &info, nullptr, 1) == MMS_E_ARGUMENT &&
        std::memcmp(&info, &infoBefore, sizeof(info)) == 0);
    CHECK(api.readName(nullptr, &query, &info, nullptr, 0) == MMS_E_ARGUMENT &&
        api.readName(api.context, nullptr, &info, nullptr, 0) == MMS_E_ARGUMENT &&
        api.readName(api.context, &query, nullptr, nullptr, 0) == MMS_E_ARGUMENT);
    auto unknown = query; unknown.object.id = {1, 1}; reject(unknown, MMS_E_NOT_FOUND);
    unknown = query; ++unknown.object.generation; reject(unknown, MMS_E_STALE);
    for (fault = 1; fault != 12; ++fault) {
        if (fault == 7) continue; // A source element can be any nonzero stable ID.
        reject(query, fault == 11 ? MMS_E_MEMORY : MMS_E_FAILED);
    }
    fault = 7; expected = query; expected.kind = MMS_SCENE_NAME_OBJECT; reject(expected, MMS_E_FAILED);
    expected.kind = MMS_SCENE_NAME_RENDER_MATERIAL; reject(expected, MMS_E_FAILED); fault = 0;
    providerResult = MMS_E_BUSY; reject(query, MMS_E_BUSY); providerResult = MMS_OK;
    source.assign(MMS_SCENE_NAME_MAX_UTF8_BYTES + 1, 'x'); reject(query, MMS_E_MEMORY);
    source.assign(MMS_SCENE_NAME_MAX_UTF8_BYTES, 'x'); info = marker;
    CHECK(api.readName(api.context, &query, &info, nullptr, 0) == MMS_OK &&
        info.utf8Bytes == MMS_SCENE_NAME_MAX_UTF8_BYTES);
    source.clear(); text = makeText(); info = marker;
    CHECK(api.readName(api.context, &query, &info, text.bytes, 1) == MMS_OK &&
        !info.utf8Bytes && text.bytes[0] == 0 && text.bytes[1] == '*'); source = label;
    info = marker; const auto overlap = info;
    CHECK(api.readName(api.context, &query, &info, reinterpret_cast<char*>(&info), sizeof(info)) == MMS_E_ARGUMENT &&
        std::memcmp(&info, &overlap, sizeof(info)) == 0);
    CHECK(api.readName(api.context, &query, &info, reinterpret_cast<char*>(UINTPTR_MAX), label.size() + 1) == MMS_E_ARGUMENT &&
        std::memcmp(&info, &overlap, sizeof(info)) == 0);
    auto aliasedQuery = query;
    CHECK(api.readName(api.context, &aliasedQuery, &info, reinterpret_cast<char*>(&aliasedQuery), sizeof(aliasedQuery)) == MMS_OK &&
        std::memcmp(&aliasedQuery, label.c_str(), label.size() + 1) == 0);
    auto modifiedQuery = query; changingQuery = &modifiedQuery;
    CHECK(api.readName(api.context, &modifiedQuery, &info, nullptr, 0) == MMS_OK &&
        Same(info.element, element) && Same(seen.object, object)); changingQuery = nullptr;
    nesting = true;
    CHECK(api.readName(api.context, &query, &info, nullptr, 0) == MMS_OK && nestedResult == MMS_E_BUSY); nesting = false;
    stopping = true; reject(query, MMS_E_NOT_READY); stopping = false; client.stopping = false;
    unbinding = true; reject(query, MMS_E_NOT_READY); unbinding = false;
    CHECK(store.Api(client, api) == MMS_OK);
    MmsResult workerResult = MMS_OK; info = marker;
    std::thread worker([&] { workerResult = api.readName(api.context, &query, &info, nullptr, 0); }); worker.join();
    CHECK(workerResult == MMS_E_THREAD && std::memcmp(&info, &marker, sizeof(info)) == 0);
    client.stopping = true; reject(query, MMS_E_NOT_READY); client.stopping = false;
    client.store = nullptr; reject(query, MMS_E_NOT_READY);
    CHECK(store.Api(client, api) == MMS_OK && api.readName(api.context, &query, &info, nullptr, 0) == MMS_OK);
    CHECK(captures == 0 && !store.HasLeases(client));
}

static void SceneSourcePathAccessChecks() {
    const MmsObjectRef model{{701, 801}, 9}, accessory{{702, 802}, 4};
    const std::string original = "C:\\原始目录\\模型\xf0\x9f\x98\x80.pmx";
    std::string source = original;
    SceneClient client, otherClient;
    MmsSceneApiV1 api{}, other{};
    unsigned captures = 0, paths = 0, names = 0, fault = 0, nesting = 0;
    bool stopping = false, unbinding = false;
    MmsObjectRef seen{};
    MmsResult providerResult = MMS_OK, nestedResult = MMS_OK;
    const SceneStore::Capture capture = [&](const auto&, auto&) { ++captures; return MMS_E_FAILED; };
    SceneStore absent(capture); SceneClient absentClient; MmsSceneApiV1 missing{};
    CHECK(absent.Api(absentClient, missing) == MMS_OK && !missing.readSourcePath && !missing.readName);
    const MmsSceneSourcePathInfoV1 marker{Header<MmsSceneSourcePathInfoV1>(), 987};
    const auto nestedPath = [&] {
        auto info = marker; const auto before = info;
        char bytes[]{'x', 'y', 'z'};
        nestedResult = other.readSourcePath(other.context, model, &info, bytes, sizeof(bytes));
        CHECK(std::memcmp(&info, &before, sizeof(info)) == 0 && bytes[0] == 'x' && bytes[2] == 'z');
    };
    SceneLiveAccess live;
    live.path = [&](MmsObjectRef object, std::string& text) -> MmsResult {
        ++paths; seen = object; text = source;
        if (!Same(object.id, model.id) && !Same(object.id, accessory.id)) return MMS_E_NOT_FOUND;
        if (!Same(object, model) && !Same(object, accessory)) return MMS_E_STALE;
        if (nesting == 1) nestedPath();
        if (nesting == 2) {
            MmsSceneNameQueryV1 query{Header<MmsSceneNameQueryV1>(), model, {},
                MMS_SCENE_NAME_OBJECT, 0, MMS_SCENE_NAME_PRIMARY, MMS_SCENE_NAME_RAW};
            MmsSceneNameInfoV1 info{Header<MmsSceneNameInfoV1>(), {91, 92}, 93};
            const auto before = info; char bytes[]{'x', 'y', 'z'};
            nestedResult = other.readName(other.context, &query, &info, bytes, sizeof(bytes));
            CHECK(std::memcmp(&info, &before, sizeof(info)) == 0 && bytes[0] == 'x' && bytes[2] == 'z');
        }
        if (fault == 1) throw std::runtime_error("path provider failure after staging");
        if (fault == 2) throw std::bad_alloc();
        if (stopping) client.stopping = true;
        if (unbinding) client.store = nullptr;
        return providerResult;
    };
    live.name = [&](const MmsSceneNameQueryV1& query, MmsSceneNameInfoV1& info, std::string& text) {
        ++names;
        if (nesting == 3) nestedPath();
        text = "name"; info = {Header<MmsSceneNameInfoV1>(), query.object.id, text.size()};
        return MMS_OK;
    };
    SceneLiveAccess pathOnly; pathOnly.path = live.path;
    SceneStore independent(capture, {}, {}, {}, std::move(pathOnly));
    SceneClient independentClient; MmsSceneApiV1 independentApi{};
    CHECK(independent.Api(independentClient, independentApi) == MMS_OK && independentApi.readSourcePath &&
        !independentApi.readName && !independentApi.describeLiveObjects && !independentApi.readLiveObjects &&
        !independentApi.readAccessoryAttachment);
    auto info = marker;
    CHECK(independentApi.readSourcePath(independentApi.context, model, &info, nullptr, 0) == MMS_OK &&
        info.utf8Bytes == original.size());
    SceneStore store(capture, {}, {}, {}, std::move(live));
    CHECK(store.Api(client, api) == MMS_OK && store.Api(otherClient, other) == MMS_OK &&
        api.h.size == sizeof(MmsSceneApiV1) && api.h.major == 1 && api.h.minor == 0 && api.readName && api.readSourcePath &&
        !api.describeLiveObjects && !api.readLiveObjects && !api.readAccessoryAttachment);
    struct Reply { MmsSceneSourcePathInfoV1 info; uint64_t canary; };
    struct TextReply { uint64_t before; char bytes[128]; uint64_t after; };
    const auto makeText = [] {
        TextReply value{}; value.before = UINT64_C(0x1122334455667788);
        std::memset(value.bytes, '*', sizeof(value.bytes)); value.after = UINT64_C(0x8877665544332211);
        return value;
    };
    const auto reject = [&](MmsObjectRef object, MmsResult expected) {
        Reply reply{marker, UINT64_C(0x99aabbccddeeff00)}; const auto before = reply;
        auto text = makeText(); const auto textBefore = text;
        CHECK(api.readSourcePath(api.context, object, &reply.info, text.bytes, sizeof(text.bytes)) == expected);
        CHECK(std::memcmp(&reply, &before, sizeof(reply)) == 0 &&
            std::memcmp(&text, &textBefore, sizeof(text)) == 0);
    };
    Reply reply{marker, UINT64_C(0x99aabbccddeeff00)}; auto text = makeText();
    CHECK(api.readSourcePath(api.context, model, &reply.info, nullptr, 0) == MMS_OK &&
        reply.info.utf8Bytes == original.size() && Same(seen, model));
    CHECK(api.readSourcePath(api.context, model, &reply.info, text.bytes, original.size() + 1) == MMS_OK &&
        std::memcmp(text.bytes, original.c_str(), original.size() + 1) == 0 &&
        text.bytes[original.size() + 1] == '*' && reply.canary == UINT64_C(0x99aabbccddeeff00) &&
        text.before == UINT64_C(0x1122334455667788) && text.after == UINT64_C(0x8877665544332211));
    source = "C:\\原始目录\\附件\xf0\x9f\x8e\xb5.x";
    CHECK(api.readSourcePath(api.context, accessory, &reply.info, text.bytes, sizeof(text.bytes)) == MMS_OK &&
        std::memcmp(text.bytes, source.c_str(), source.size() + 1) == 0 && Same(seen, accessory));
    // More than 255 UTF-8 bytes is valid, without normalizing the path spelling.
    source = "C:\\原始目录\\.\\";
    for (unsigned i = 0; i != 100; ++i) source += "骨";
    source += "\xf0\x9f\x98\x80.pmx";
    CHECK(source.size() > 255);
    std::vector<char> longText(source.size() + 2, '*'); info = marker;
    CHECK(api.readSourcePath(api.context, model, &info, longText.data(), source.size() + 1) == MMS_OK &&
        info.utf8Bytes == source.size() && std::memcmp(longText.data(), source.c_str(), source.size() + 1) == 0 &&
        longText.back() == '*');
    for (size_t size : {size_t(254), size_t(255), size_t(256)}) {
        source.assign(size, 'x'); std::vector<char> bytes(size + 2, '*'); info = marker;
        CHECK(api.readSourcePath(api.context, model, &info, bytes.data(), size + 1) == MMS_OK &&
            info.utf8Bytes == size && std::memcmp(bytes.data(), source.c_str(), size + 1) == 0 && bytes.back() == '*');
    }
    source = original;
    for (auto bad : {MmsObjectRef{{}, model.generation}, MmsObjectRef{model.id, 0}}) {
        const auto before = paths; reject(bad, MMS_E_ARGUMENT); CHECK(paths == before);
    }
    reject({{999, 998}, 1}, MMS_E_NOT_FOUND);
    auto stale = model; ++stale.generation; reject(stale, MMS_E_STALE);
    for (auto header : {MmsHeader{sizeof(MmsHeader), 1, 0}, MmsHeader{sizeof(info)-1, 1, 0}, MmsHeader{sizeof(info)+1, 1, 0},
                        MmsHeader{sizeof(info), 2, 0}, MmsHeader{sizeof(info), 1, 1}}) {
        reply = {marker, UINT64_C(0x99aabbccddeeff00)}; reply.info.h = header;
        const auto before = reply; text = makeText(); const auto textBefore = text; const auto beforePaths = paths;
        CHECK(api.readSourcePath(api.context, model, &reply.info, text.bytes, sizeof(text.bytes)) == MMS_E_ARGUMENT &&
            std::memcmp(&reply, &before, sizeof(reply)) == 0 && std::memcmp(&text, &textBefore, sizeof(text)) == 0 &&
            paths == beforePaths);
    }
    for (auto capacity : {uint64_t(0), uint64_t(original.size())}) {
        reply = {marker, UINT64_C(0x99aabbccddeeff00)}; const auto before = reply;
        text = makeText(); const auto textBefore = text;
        CHECK(api.readSourcePath(api.context, model, &reply.info, text.bytes, capacity) == MMS_E_MEMORY &&
            std::memcmp(&reply, &before, sizeof(reply)) == 0 && std::memcmp(&text, &textBefore, sizeof(text)) == 0);
    }
    info = marker; const auto infoBefore = info; const auto beforeInvalid = paths;
    CHECK(api.readSourcePath(api.context, model, &info, nullptr, 1) == MMS_E_ARGUMENT &&
        std::memcmp(&info, &infoBefore, sizeof(info)) == 0 && paths == beforeInvalid);
    CHECK(api.readSourcePath(nullptr, model, &info, nullptr, 0) == MMS_E_ARGUMENT &&
        api.readSourcePath(api.context, model, nullptr, nullptr, 0) == MMS_E_ARGUMENT);
    CHECK(api.readSourcePath(api.context, model,
        reinterpret_cast<MmsSceneSourcePathInfoV1*>(UINTPTR_MAX - sizeof(info) + 1), nullptr, 0) == MMS_E_ARGUMENT &&
        paths == beforeInvalid);
    for (const auto& invalid : {std::string("\xc0\xaf"), std::string("\xed\xa0\x80"),
                               std::string("\xf4\x90\x80\x80"), std::string("\xe2\x82"), std::string("a\0b", 3)}) {
        source = invalid; reject(model, MMS_E_FAILED);
    }
    source = original;
    for (auto status : {MMS_E_NOT_FOUND, MMS_E_STALE, MMS_E_NOT_READY, MMS_E_UNSUPPORTED,
                        MMS_E_BUSY, MMS_E_FAILED, MMS_E_MEMORY}) {
        providerResult = status; reject(model, status);
    }
    providerResult = MMS_OK;
    fault = 1; reject(model, MMS_E_FAILED); fault = 2; reject(model, MMS_E_MEMORY); fault = 0;
    source.assign(MMS_SCENE_SOURCE_PATH_MAX_UTF8_BYTES + 1, 'x'); reject(model, MMS_E_MEMORY);
    source.assign(MMS_SCENE_SOURCE_PATH_MAX_UTF8_BYTES, 'x'); info = marker;
    CHECK(api.readSourcePath(api.context, model, &info, nullptr, 0) == MMS_OK &&
        info.utf8Bytes == MMS_SCENE_SOURCE_PATH_MAX_UTF8_BYTES);
    std::vector<char> maximum(source.size() + 2, '*'); info = marker;
    CHECK(api.readSourcePath(api.context, model, &info, maximum.data(), source.size() + 1) == MMS_OK &&
        std::memcmp(maximum.data(), source.c_str(), source.size() + 1) == 0 && maximum.back() == '*');
    source.clear(); text = makeText(); info = marker;
    CHECK(api.readSourcePath(api.context, model, &info, text.bytes, 1) == MMS_OK &&
        info.utf8Bytes == 0 && text.bytes[0] == '\0' && text.bytes[1] == '*');
    source = "abc";
    struct OverlapReply { char before[64]; MmsSceneSourcePathInfoV1 info; char after[64]; } overlap{};
    std::memset(overlap.before, '*', sizeof(overlap.before));
    std::memset(overlap.after, '*', sizeof(overlap.after)); overlap.info = marker;
    const auto overlapBefore = overlap;
    for (auto offset : {ptrdiff_t(-2), ptrdiff_t(0), ptrdiff_t(sizeof(info)-1)}) {
        CHECK(api.readSourcePath(api.context, model, &overlap.info,
            reinterpret_cast<char*>(&overlap) + offsetof(OverlapReply, info) + offset, 128) == MMS_E_ARGUMENT &&
            std::memcmp(&overlap, &overlapBefore, sizeof(overlap)) == 0);
    }
    info = marker;
    CHECK(api.readSourcePath(api.context, model, &info, reinterpret_cast<char*>(UINTPTR_MAX), 4) == MMS_E_ARGUMENT &&
        std::memcmp(&info, &marker, sizeof(info)) == 0);
    // Only the bytes actually written participate in overlap/range validation.
    CHECK(api.readSourcePath(api.context, model, &overlap.info, overlap.after, UINT64_MAX) == MMS_OK &&
        overlap.info.utf8Bytes == 3 && std::memcmp(overlap.after, "abc", 4) == 0 && overlap.after[4] == '*');
    auto aliasedObject = model; info = marker;
    CHECK(api.readSourcePath(api.context, aliasedObject, &info, reinterpret_cast<char*>(&aliasedObject),
        sizeof(aliasedObject)) == MMS_OK && Same(seen, model) && std::memcmp(&aliasedObject, "abc", 4) == 0);
    source = original;
    for (nesting = 1; nesting != 3; ++nesting) {
        info = marker;
        CHECK(api.readSourcePath(api.context, model, &info, nullptr, 0) == MMS_OK && nestedResult == MMS_E_BUSY);
    }
    nesting = 3;
    MmsSceneNameQueryV1 query{Header<MmsSceneNameQueryV1>(), model, {},
        MMS_SCENE_NAME_OBJECT, 0, MMS_SCENE_NAME_PRIMARY, MMS_SCENE_NAME_RAW};
    MmsSceneNameInfoV1 nameInfo{Header<MmsSceneNameInfoV1>()};
    CHECK(api.readName(api.context, &query, &nameInfo, nullptr, 0) == MMS_OK && nestedResult == MMS_E_BUSY);
    nesting = 0;
    stopping = true; reject(model, MMS_E_NOT_READY); stopping = false; client.stopping = false;
    unbinding = true; reject(model, MMS_E_NOT_READY); unbinding = false;
    CHECK(store.Api(client, api) == MMS_OK);
    MmsResult workerResult = MMS_OK; info = marker; text = makeText(); const auto workerText = text;
    const auto beforeWorker = paths;
    std::thread worker([&] { workerResult = api.readSourcePath(api.context, model, &info, text.bytes, sizeof(text.bytes)); });
    worker.join();
    CHECK(workerResult == MMS_E_THREAD && std::memcmp(&info, &marker, sizeof(info)) == 0 &&
        std::memcmp(&text, &workerText, sizeof(text)) == 0 && paths == beforeWorker);
    const auto beforeClosed = paths;
    client.stopping = true; reject(model, MMS_E_NOT_READY); client.stopping = false;
    client.store = nullptr; reject(model, MMS_E_NOT_READY); CHECK(paths == beforeClosed);
    CHECK(store.Api(client, api) == MMS_OK && api.readSourcePath(api.context, model, &info, nullptr, 0) == MMS_OK);
    struct OldScenePrefix { unsigned char bytes[96]; uint64_t canary; } old{};
    std::memset(old.bytes, 0x5a, sizeof(old.bytes)); old.canary = UINT64_C(0x1122334455667788); const auto oldBefore = old;
    CHECK(Table(1, 0, 96, old.bytes, api) == MMS_E_ARGUMENT && std::memcmp(&old, &oldBefore, sizeof(old)) == 0);
    auto untouched = api; const auto tableBefore = untouched;
    CHECK(Table(1, 1, sizeof(untouched), &untouched, api) == MMS_E_VERSION &&
        std::memcmp(&untouched, &tableBefore, sizeof(untouched)) == 0);
    CHECK(captures == 0 && names == 1 && !store.HasLeases(client) && !store.HasLeases(otherClient) &&
        !independent.HasLeases(independentClient));
}

static void SceneRevisionAccessChecks() {
    using Revisions = MmsSceneRevisionsV1;
    const MmsObjectRef model{{901, 902}, 3}, accessory{{903, 904}, 5};
    const Revisions marker{Header<Revisions>(), 91, 92, 93, 94, 95, 96, 97, 98, 99, 100};
    const Revisions valid{Header<Revisions>(), MMS_CHANNEL_MESH | MMS_CHANNEL_BINDING |
        MMS_CHANNEL_MATERIALS | MMS_CHANNEL_TEXTURES | MMS_CHANNEL_DRAW_ORDER,
        MMS_CHANNEL_BINDING | MMS_CHANNEL_TEXTURES, 11, 12, 13, 1, 14, 15, 16, 17};
    SceneClient client, otherClient;
    MmsSceneApiV1 api{}, other{};
    unsigned captures = 0, probes = 0;
    MmsResult nestedResult = MMS_OK;
    Revisions nested = marker;
    MmsSceneQueryV1 query{Header<MmsSceneQueryV1>()};
    query.flags = MMS_SCENE_CURRENT_TIME;
    MmsSnapshotV1 snapshot{};
    MmsResult nestedAcquire = MMS_OK;
    const auto nestedProbe = [&] {
        nested = marker;
        nestedResult = other.queryRevisions(other.context, model, MMS_OBJECT_MODEL, 0, &nested);
    };
    const SceneStore::Capture capture = [&](const auto&, auto&) {
        ++captures;
        nestedProbe();
        return MMS_E_NOT_READY;
    };
    SceneStore missing(capture);
    SceneClient missingClient;
    CHECK(missing.Api(missingClient, api) == MMS_OK && !api.queryRevisions);

    SceneLiveAccess live;
    Revisions candidate = valid;
    MmsResult provider = MMS_OK;
    enum class Action { Normal, Reenter, Stop, Detach, Throw, OutOfMemory };
    auto action = Action::Normal;
    live.revisions = [&](MmsObjectRef object, uint32_t kind, uint32_t slot, Revisions& out) -> MmsResult {
        ++probes;
        out = candidate;
        if (kind == MMS_OBJECT_MODEL ? !Same(object, model) || slot != 0 :
            kind != MMS_OBJECT_ACCESSORY || !Same(object, accessory) || slot != 254) return MMS_E_STALE;
        switch (action) {
        case Action::Reenter:
            action = Action::Normal;
            nestedProbe();
            nestedAcquire = other.acquire(other.context, &query, &snapshot);
            break;
        case Action::Stop: client.stopping = true; break;
        case Action::Detach: client.store = nullptr; break;
        case Action::Throw: throw std::runtime_error("revision provider failure after staging");
        case Action::OutOfMemory: throw std::bad_alloc();
        default: break;
        }
        return provider;
    };
    SceneStore store(capture, {}, {}, {}, std::move(live));
    CHECK(store.Api(client, api) == MMS_OK && store.Api(otherClient, other) == MMS_OK &&
        api.queryRevisions && other.queryRevisions && !api.readName && !api.readSourcePath &&
        !api.describeLiveObjects && !api.readLiveObjects && !api.readAccessoryAttachment);
    for (uint32_t bytes : {96u, 104u}) {
        MmsSceneApiV1 prefix{};
        const auto before = prefix;
        CHECK(Table(1, 0, bytes, &prefix, api) == MMS_E_ARGUMENT &&
            std::memcmp(&prefix, &before, sizeof(prefix)) == 0);
    }
    struct Reply { Revisions value; uint64_t canary; };
    const Reply markerReply{marker, UINT64_C(0xaabbccdd11223344)};
    auto reply = markerReply;
    const auto reject = [&](MmsResult expected, MmsObjectRef object, uint32_t kind, uint32_t slot) {
        const auto before = reply;
        CHECK(api.queryRevisions(api.context, object, kind, slot, &reply.value) == expected &&
            std::memcmp(&reply, &before, sizeof(reply)) == 0);
    };
    const auto rejectModel = [&](MmsResult expected) { reject(expected, model, MMS_OBJECT_MODEL, 0); };
    CHECK(api.queryRevisions(nullptr, model, MMS_OBJECT_MODEL, 0, &reply.value) == MMS_E_ARGUMENT &&
        api.queryRevisions(api.context, model, MMS_OBJECT_MODEL, 0, nullptr) == MMS_E_ARGUMENT &&
        std::memcmp(&reply, &markerReply, sizeof(reply)) == 0);
    reject(MMS_E_ARGUMENT, {{}, model.generation}, MMS_OBJECT_MODEL, 0);
    reject(MMS_E_ARGUMENT, {model.id, 0}, MMS_OBJECT_MODEL, 0);
    for (auto kind : {0u, 3u}) reject(MMS_E_ARGUMENT, model, kind, 0);
    for (auto slot : {255u, UINT32_MAX}) reject(MMS_E_ARGUMENT, model, MMS_OBJECT_MODEL, slot);
    const MmsHeader invalidHeaders[]{{sizeof(Revisions)-1, 1, 0}, {sizeof(Revisions)+1, 1, 0},
        {sizeof(Revisions), 2, 0}, {sizeof(Revisions), 1, 1}};
    for (auto h : invalidHeaders) {
        reply.value.h = h;
        rejectModel(MMS_E_ARGUMENT);
    }
    reply = markerReply;
    MmsResult workerResult = MMS_OK;
    std::thread worker([&] { workerResult = api.queryRevisions(api.context, model, MMS_OBJECT_MODEL, 0, &reply.value); });
    worker.join();
    CHECK(workerResult == MMS_E_THREAD && std::memcmp(&reply, &markerReply, sizeof(reply)) == 0 && probes == 0);

    reject(MMS_E_STALE, {model.id, model.generation + 1}, MMS_OBJECT_MODEL, 0);
    reject(MMS_E_STALE, model, MMS_OBJECT_MODEL, 1);
    for (auto status : {MMS_E_NOT_FOUND, MMS_E_NOT_READY, MMS_E_BUSY, MMS_E_UNSUPPORTED, MMS_E_MEMORY}) {
        provider = status;
        rejectModel(status);
    }
    provider = MMS_OK;
    action = Action::Throw; rejectModel(MMS_E_FAILED);
    action = Action::OutOfMemory; rejectModel(MMS_E_MEMORY);
    action = Action::Normal;
    for (auto h : invalidHeaders) {
        candidate.h = h;
        rejectModel(MMS_E_FAILED);
    }
    for (auto field : {&Revisions::structureRevision, &Revisions::meshRevision,
                       &Revisions::materialRevision, &Revisions::poseRevision}) {
        candidate = valid;
        candidate.*field = 0;
        rejectModel(MMS_E_FAILED);
    }
    candidate = valid; candidate.observedChannels |= UINT64_C(1) << 63; rejectModel(MMS_E_FAILED);
    candidate = valid; candidate.dirtyChannels |= UINT64_C(1) << 63; rejectModel(MMS_E_FAILED);
    candidate = valid; candidate.dirtyChannels |= MMS_CHANNEL_RIGIDS; rejectModel(MMS_E_FAILED);
    candidate = valid;
    action = Action::Stop; rejectModel(MMS_E_NOT_READY);
    action = Action::Normal;
    const auto stopped = probes;
    rejectModel(MMS_E_NOT_READY);
    CHECK(probes == stopped);
    client.stopping = false;
    action = Action::Detach; rejectModel(MMS_E_NOT_READY);
    action = Action::Normal;
    const auto detached = probes;
    rejectModel(MMS_E_NOT_READY);
    CHECK(probes == detached && store.Api(client, api) == MMS_OK);

    action = Action::Reenter;
    const auto beforeNested = probes;
    CHECK(api.queryRevisions(api.context, model, MMS_OBJECT_MODEL, 0, &reply.value) == MMS_OK &&
        std::memcmp(&reply.value, &valid, sizeof(valid)) == 0 && reply.canary == markerReply.canary);
    CHECK(nestedResult == MMS_E_BUSY && nestedAcquire == MMS_E_BUSY &&
        std::memcmp(&nested, &marker, sizeof(marker)) == 0 && probes == beforeNested + 1 && captures == 0);
    nestedResult = MMS_OK;
    CHECK(api.acquire(api.context, &query, &snapshot) == MMS_E_NOT_READY && captures == 1 &&
        nestedResult == MMS_E_BUSY && std::memcmp(&nested, &marker, sizeof(marker)) == 0 && probes == beforeNested + 1);
    candidate = {Header<Revisions>(), MMS_CHANNEL_DRAW_ORDER, 0, 21, 22, 23, 1};
    CHECK(other.queryRevisions(other.context, accessory, MMS_OBJECT_ACCESSORY, 254, &reply.value) == MMS_OK &&
        std::memcmp(&reply.value, &candidate, sizeof(candidate)) == 0 && reply.canary == markerReply.canary &&
        captures == 1 && !store.HasLeases(client) && !store.HasLeases(otherClient));
}

static MmsResult NoActiveTimelineModel(MmsModelTracksV1&, std::vector<MmsModelTrackV1>*,
                                       std::vector<MmsModelTimelineKeyV1>*) {
    return MMS_E_NOT_FOUND;
}

static MmsResult NoActiveTimelineLabels(const MmsModelTrackLabelsV1&, uint32_t&,
                                        std::vector<MmsModelTrackLabelV1>&, std::string&) {
    return MMS_E_NOT_FOUND;
}

static void SceneTimelineAccessChecks() {
    using View = MmsTimelineViewV1;
    using Key = MmsTimelineKeyV1;
    static_assert(sizeof(View) == 56 && offsetof(View, marqueeAnchorX) == 40 && offsetof(View, marqueeAnchorY) == 44 &&
                  offsetof(View, currentFrame) == 48 && offsetof(View, editMode) == 52);
    struct Reply { View view; Key keys[2]; uint32_t guard; };
    const Reply marker{{Header<View>(), -1, -2, 91, 92, 93, 94, 95, 96, -97, -98},
                       {{11, 12, 13, 14, 15, 16}, {21, 22, 23, 24, 25, 26}}, 0x12345678u};
    View candidate{Header<View>(), -4, 0, 80, UINT32_MAX, MMS_TIMELINE_MARQUEE, 0, 3,
                   (1u << MMS_TIMELINE_LIGHT) | (1u << MMS_TIMELINE_GRAVITY), 113, 64};
    const Key records[]{{MMS_TIMELINE_CAMERA, UINT32_MAX, 1, 4, 0, MMS_TIMELINE_SELECTED},
                        {MMS_TIMELINE_LIGHT, UINT32_MAX, 1, 4, 0, 0}};
    SceneClient client;
    MmsTimelineApiV1 api{};
    unsigned captures = 0, metadata = 0, enumerations = 0;
    const SceneStore::Capture capture = [&](const auto&, auto&) { ++captures; return MMS_E_FAILED; };
    SceneStore missing(capture);
    CHECK(missing.TimelineApi(client, api) == MMS_E_NOT_FOUND && !api.readView && !client.store.load());
    enum class Action { Normal, Fail, Reenter, Stop, Detach };
    auto action = Action::Normal;
    auto nested = marker;
    MmsResult nestedResult = MMS_OK;
    SceneLiveAccess live;
    live.timeline = [&](View& view, std::vector<Key>* keys) -> MmsResult {
        view = candidate;
        if (keys) {
            ++enumerations;
            keys->assign(records, records + 2);
        } else ++metadata;
        switch (action) {
        case Action::Fail: return MMS_E_STALE;
        case Action::Reenter:
            action = Action::Normal;
            nestedResult = api.readView(api.context, &nested.view, nested.keys, 2);
            break;
        case Action::Stop: client.stopping = true; break;
        case Action::Detach: client.store = nullptr; break;
        default: break;
        }
        return MMS_OK;
    };
    SceneStore incomplete(capture, {}, {}, {}, live);
    CHECK(incomplete.TimelineApi(client, api) == MMS_E_NOT_FOUND && !api.readView &&
          !api.readAccessoryTracks && !client.store.load());
    live.accessoryTracks = [](MmsAccessoryTracksV1& out, MmsAccessoryTrackV1*) {
        out = {Header<MmsAccessoryTracksV1>(), 0, UINT32_MAX};
        return MMS_OK;
    };
    SceneStore missingModels(capture, {}, {}, {}, live);
    CHECK(missingModels.TimelineApi(client, api) == MMS_E_NOT_FOUND && !api.readView &&
          !api.readAccessoryTracks && !api.readModelTracks && !client.store.load());
    live.modelTracks = NoActiveTimelineModel;
    SceneStore missingLabels(capture, {}, {}, {}, live);
    CHECK(missingLabels.TimelineApi(client, api) == MMS_E_NOT_FOUND && !api.readView &&
          !api.readAccessoryTracks && !api.readModelTracks && !api.readModelTrackLabels && !client.store.load());
    live.modelTrackLabels = NoActiveTimelineLabels;
    SceneStore store(capture, {}, {}, {}, std::move(live));
    CHECK(store.TimelineApi(client, api) == MMS_OK && Valid(&api) && api.readView &&
          api.readAccessoryTracks && api.readModelTracks && api.readModelTrackLabels);
    MmsTimelineApiV1 prefix{};
    for (auto bytes : {24u, 32u, 39u, 40u, 47u})
        CHECK(Table(1, 0, bytes, &prefix, api) == MMS_E_ARGUMENT && !prefix.h.size &&
              !prefix.readView && !prefix.readAccessoryTracks && !prefix.readModelTracks && !prefix.readModelTrackLabels);
    CHECK(Table(1, 1, sizeof(prefix), &prefix, api) == MMS_E_VERSION && !prefix.h.size);
    CHECK(Table(1, 0, sizeof(prefix), &prefix, api) == MMS_OK && prefix.readModelTracks == api.readModelTracks &&
          prefix.readModelTrackLabels == api.readModelTrackLabels);
    MmsModelTrackLabelsV1 labels{Header<MmsModelTrackLabelsV1>(), {{1, 2}, 3}, 4, 0, 73};
    CHECK(api.readModelTrackLabels(api.context, &labels, nullptr, 0, nullptr, 0) == MMS_E_NOT_FOUND && labels.count == 73);
    MmsModelTracksV1 model{Header<MmsModelTracksV1>()};
    model.count = 73;
    CHECK(api.readModelTracks(api.context, &model, nullptr, 0, nullptr, 0) == MMS_E_NOT_FOUND && model.count == 73);
    auto reply = marker;
    const auto reject = [&](MmsResult expected) {
        const auto before = reply;
        CHECK(api.readView(api.context, &reply.view, reply.keys, 2) == expected &&
            std::memcmp(&reply, &before, sizeof(reply)) == 0);
    };
    for (MmsHeader invalid : {MmsHeader{40, 1, 0}, MmsHeader{sizeof(View), 1, 1}}) {
        reply.view.h = invalid;
        reject(MMS_E_ARGUMENT);
    }
    reply = marker;
    // The old end of the view now overlaps the two anchor fields.
    CHECK(api.readView(api.context, &reply.view, reinterpret_cast<Key*>(&reply.view.marqueeAnchorX), 1) ==
        MMS_E_ARGUMENT && !std::memcmp(&reply, &marker, sizeof(reply)));
    MmsResult workerResult = MMS_OK;
    std::thread worker([&] { workerResult = api.readView(api.context, &reply.view, reply.keys, 2); });
    worker.join();
    CHECK(workerResult == MMS_E_THREAD && !metadata && !enumerations && !std::memcmp(&reply, &marker, sizeof(reply)));

    // A null buffer skips the key walk. A non-null zero-capacity buffer probes the required count.
    auto expected = marker;
    expected.view = candidate;
    CHECK(api.readView(api.context, &reply.view, nullptr, 0) == MMS_OK && metadata == 1 && !enumerations &&
        !std::memcmp(&reply, &expected, sizeof(reply)));
    expected = marker;
    expected.view.keyCount = 2;
    for (auto capacity : {0u, 1u}) {
        reply = marker;
        CHECK(api.readView(api.context, &reply.view, reply.keys, capacity) == MMS_E_MEMORY &&
            !std::memcmp(&reply, &expected, sizeof(reply)));
    }
    candidate.marqueeAnchorX = 191;
    candidate.marqueeAnchorY = 22;
    expected.view = candidate;
    expected.view.keyCount = 2;
    std::memcpy(expected.keys, records, sizeof(records));
    action = Action::Reenter;
    CHECK(api.readView(api.context, &reply.view, reply.keys, 2) == MMS_OK &&
        !std::memcmp(&reply, &expected, sizeof(reply)));
    CHECK(nestedResult == MMS_E_BUSY && !std::memcmp(&nested, &marker, sizeof(nested)) && enumerations == 3);
    candidate.flags = 0;
    expected.view = candidate;
    CHECK(api.readView(api.context, &reply.view, nullptr, 0) == MMS_OK && metadata == 2 && enumerations == 3 &&
        !std::memcmp(&reply, &expected, sizeof(reply)));

    reply = marker;
    candidate.h.size = 40;
    reject(MMS_E_FAILED);
    candidate.h = Header<View>();
    candidate.globalRowMask = 1u << MMS_TIMELINE_ACCESSORY;
    reject(MMS_E_FAILED);
    candidate.globalRowMask = 0;
    action = Action::Fail; reject(MMS_E_STALE);
    action = Action::Stop; reject(MMS_E_NOT_READY);
    client.stopping = false;
    action = Action::Detach; reject(MMS_E_NOT_READY);
    const auto detached = enumerations;
    reject(MMS_E_NOT_READY);
    CHECK(enumerations == detached && !captures && !store.HasLeases(client));
}

static void SceneAccessoryTrackAccessChecks() {
    using List = MmsAccessoryTracksV1;
    using Track = MmsAccessoryTrackV1;
    struct Reply { List list; Track tracks[2]; uint64_t guard; };
    const Reply marker{{Header<List>(), 71, 72, 73, 74},
                       {{{{1, 2}, 3}, 4, 5, 6, 7}, {{{8, 9}, 10}, 11, 12, 13, 14}}, 15};
    const List valid{Header<List>(), 2, 254, 1, 0};
    const Track first{{{11, 12}, 3}, 254, 0, 19, MMS_TIMELINE_ACCESSORY_ACTIVE};
    const Track second{{{21, 22}, 4}, 7, 1, 0, MMS_TIMELINE_ACCESSORY_SELECTED};
    auto candidate = valid;
    Track records[]{first, second};
    SceneClient client;
    MmsTimelineApiV1 api{};
    unsigned metadata = 0, reads = 0;
    enum class Action { Normal, Fail, Throw, Reenter, Stop, Detach };
    auto action = Action::Normal;
    MmsResult nestedList = MMS_OK, nestedGrid = MMS_OK;
    auto nested = marker;
    SceneLiveAccess live;
    live.timeline = [](MmsTimelineViewV1&, std::vector<MmsTimelineKeyV1>*) { return MMS_OK; };
    live.modelTracks = NoActiveTimelineModel;
    live.modelTrackLabels = NoActiveTimelineLabels;
    live.accessoryTracks = [&](List& out, Track* rows) -> MmsResult {
        out = candidate;
        if (rows) {
            ++reads;
            rows[0] = records[0];
            rows[1] = records[1];
        } else ++metadata;
        switch (action) {
        case Action::Fail: return MMS_E_STALE;
        case Action::Throw: throw std::runtime_error("accessory list failed during capture");
        case Action::Reenter: {
            action = Action::Normal;
            nestedList = api.readAccessoryTracks(api.context, &nested.list, nested.tracks, 2);
            MmsTimelineViewV1 grid{Header<MmsTimelineViewV1>()};
            nestedGrid = api.readView(api.context, &grid, nullptr, 0);
            break;
        }
        case Action::Stop: client.stopping = true; break;
        case Action::Detach: client.store = nullptr; break;
        default: break;
        }
        return MMS_OK;
    };
    SceneStore store([](const auto&, auto&) { return MMS_E_FAILED; }, {}, {}, {}, std::move(live));
    CHECK(store.TimelineApi(client, api) == MMS_OK && api.readAccessoryTracks && api.readModelTracks);
    auto read = api.readAccessoryTracks;
    auto reply = marker;
    const auto reject = [&](MmsResult result) {
        const auto before = reply;
        CHECK(read(api.context, &reply.list, reply.tracks, 2) == result &&
              !std::memcmp(&before, &reply, sizeof(reply)));
    };
    const MmsHeader invalid[]{{sizeof(List)-1, 1, 0}, {sizeof(List)+1, 1, 0},
                              {sizeof(List), 2, 0}, {sizeof(List), 1, 1}};
    for (auto header : invalid) {
        reply.list.h = header;
        reject(MMS_E_ARGUMENT);
    }
    reply = marker;
    CHECK(read(nullptr, &reply.list, reply.tracks, 2) == MMS_E_ARGUMENT &&
          read(api.context, nullptr, reply.tracks, 2) == MMS_E_ARGUMENT &&
          read(api.context, &reply.list, nullptr, 1) == MMS_E_ARGUMENT &&
          read(api.context, &reply.list, reinterpret_cast<Track*>(&reply.list.listScroll), 1) == MMS_E_ARGUMENT &&
          !std::memcmp(&marker, &reply, sizeof(reply)));
    MmsResult workerResult = MMS_OK;
    std::thread worker([&] { workerResult = read(api.context, &reply.list, reply.tracks, 2); });
    worker.join();
    CHECK(workerResult == MMS_E_THREAD && !reads && !metadata && !std::memcmp(&marker, &reply, sizeof(reply)));

    auto expected = marker;
    expected.list = valid;
    CHECK(read(api.context, &reply.list, nullptr, 0) == MMS_OK && metadata == 1 && !reads &&
          !std::memcmp(&expected, &reply, sizeof(reply)));
    expected = marker;
    expected.list.count = 2;
    for (auto capacity : {0u, 1u}) {
        reply = marker;
        CHECK(read(api.context, &reply.list, reply.tracks, capacity) == MMS_E_MEMORY &&
              !std::memcmp(&expected, &reply, sizeof(reply)));
    }
    // The retry must return the new generation even when the slot did not change.
    ++records[0].object.generation;
    action = Action::Reenter;
    expected.list = valid;
    std::memcpy(expected.tracks, records, sizeof(records));
    CHECK(read(api.context, &reply.list, reply.tracks, 2) == MMS_OK &&
          !std::memcmp(&expected, &reply, sizeof(reply)));
    CHECK(nestedList == MMS_E_BUSY && nestedGrid == MMS_E_BUSY && !std::memcmp(&nested, &marker, sizeof(nested)));

    records[0] = first;
    reply = marker;
    action = Action::Fail; reject(MMS_E_STALE);
    action = Action::Throw; reject(MMS_E_FAILED);
    action = Action::Normal;
    for (auto header : invalid) {
        candidate.h = header;
        reject(MMS_E_FAILED);
    }
    candidate = valid; candidate.reserved = 1; reject(MMS_E_FAILED);
    candidate = valid; candidate.count = 256; reject(MMS_E_FAILED);
    candidate = valid; candidate.listScroll = -1; reject(MMS_E_FAILED);
    candidate = valid; candidate.listScroll = 2; reject(MMS_E_FAILED);
    candidate = valid; candidate.selectedSlot = 8; reject(MMS_E_FAILED);
    candidate = valid;
    records[1].object.generation = 0; reject(MMS_E_FAILED);
    records[1] = second; records[1].object.id = {}; reject(MMS_E_FAILED);
    records[1] = second; records[1].ownerSlot = first.ownerSlot; reject(MMS_E_FAILED);
    records[1] = second; records[1].ownerSlot = 255; reject(MMS_E_FAILED);
    records[1] = second; records[1].order = 255; reject(MMS_E_FAILED);
    records[1] = second; records[1].order = first.order; reject(MMS_E_FAILED);
    records[1] = second; records[1].flags = 4; reject(MMS_E_FAILED);
    candidate = {Header<List>(), 0, UINT32_MAX};
    expected = marker;
    expected.list = candidate;
    CHECK(read(api.context, &reply.list, reply.tracks, 2) == MMS_OK &&
          !std::memcmp(&expected, &reply, sizeof(reply)));
    action = Action::Stop; reject(MMS_E_NOT_READY);
    client.stopping = false;
    action = Action::Detach; reject(MMS_E_NOT_READY);
    const auto detached = reads;
    reject(MMS_E_NOT_READY);
    CHECK(reads == detached && !store.HasLeases(client));
}

static void SceneModelTrackAccessChecks() {
    using List = MmsModelTracksV1;
    using Track = MmsModelTrackV1;
    using Key = MmsModelTimelineKeyV1;
    struct Reply { List list; Track tracks[6]; Key keys[2]; uint64_t guard; };
    Reply marker{};
    std::memset(&marker, 0x5a, sizeof(marker));
    marker.list.h = Header<List>();
    const List valid{Header<List>(), {{11, 12}, 13}, 79,
                     {Header<MmsTimelineViewV1>(), -3, 0, 8, 7, 0, 0, 1, MMS_TIMELINE_GLOBAL_ROW_MASK}, 6, 2, 1, 4};
    // Scrolling hides DISPLAY but leaves the root pinned. Both references
    // under the mixed header identify the same collapsed cell.
    const std::vector<Track> tracks{{MMS_TIMELINE_BONE, 1, 0, 0, 0},
                                    {MMS_TIMELINE_DISPLAY, UINT32_MAX, 1, UINT32_MAX, 0},
                                    {MMS_TIMELINE_GROUP, 2, 2, 1, MMS_TIMELINE_TRACK_FACIAL},
                                    {MMS_TIMELINE_GROUP, 3, 3, 2, MMS_TIMELINE_COLLAPSED},
                                    {MMS_TIMELINE_MORPH, 0, 3, 2, MMS_TIMELINE_COLLAPSED},
                                    {MMS_TIMELINE_BONE, 0, 3, 2, MMS_TIMELINE_COLLAPSED}};
    const std::vector<Key> keys{{MMS_TIMELINE_MORPH, 0, 6, 3, MMS_TIMELINE_SELECTED},
                                {MMS_TIMELINE_DISPLAY, UINT32_MAX, UINT32_MAX, -2, MMS_TIMELINE_KEY_PARTIAL}};
    auto candidate = valid;
    auto rows = tracks;
    auto points = keys;
    SceneClient client;
    MmsTimelineApiV1 api{};
    SceneLiveAccess live;
    unsigned calls = 0, rowReads = 0, keyReads = 0;
    enum class Action { Normal, Fail, Throw, Reenter, Stop, Detach };
    auto action = Action::Normal;
    auto nested = marker;
    MmsResult nestedRead = MMS_OK, nestedView = MMS_OK;
    live.timeline = [](MmsTimelineViewV1&, std::vector<MmsTimelineKeyV1>*) { return MMS_OK; };
    live.accessoryTracks = [](MmsAccessoryTracksV1&, MmsAccessoryTrackV1*) { return MMS_OK; };
    live.modelTrackLabels = NoActiveTimelineLabels;
    live.modelTracks = [&](List& out, std::vector<Track>* members, std::vector<Key>* data) -> MmsResult {
        ++calls;
        out = candidate;
        if (members) { ++rowReads; *members = rows; }
        if (data) { ++keyReads; *data = points; }
        switch (action) {
        case Action::Fail: return MMS_E_STALE;
        case Action::Throw: throw std::runtime_error("model track provider failed after collection");
        case Action::Reenter: {
            action = Action::Normal;
            nestedRead = api.readModelTracks(api.context, &nested.list, nested.tracks, 6, nested.keys, 2);
            MmsTimelineViewV1 grid{Header<MmsTimelineViewV1>()};
            nestedView = api.readView(api.context, &grid, nullptr, 0);
            break;
        }
        case Action::Stop: client.stopping = true; break;
        case Action::Detach: client.store = nullptr; break;
        default: break;
        }
        return MMS_OK;
    };
    SceneStore store([](const auto&, auto&) { return MMS_E_FAILED; }, {}, {}, {}, std::move(live));
    CHECK(store.TimelineApi(client, api) == MMS_OK && api.readModelTracks);
    const auto read = api.readModelTracks;
    auto reply = marker;
    const auto full = [&] { return read(api.context, &reply.list, reply.tracks, 6, reply.keys, 2); };
    const auto reject = [&](MmsResult result) {
        const auto before = reply;
        CHECK(full() == result && !std::memcmp(&reply, &before, sizeof(reply)));
    };
    for (auto header : {MmsHeader{sizeof(List)-1, 1, 0}, MmsHeader{sizeof(List)+1, 1, 0},
                        MmsHeader{sizeof(List), 2, 0}, MmsHeader{sizeof(List), 1, 1}}) {
        reply.list.h = header;
        reject(MMS_E_ARGUMENT);
    }
    reply = marker;
    CHECK(read(nullptr, &reply.list, nullptr, 0, nullptr, 0) == MMS_E_ARGUMENT);
    CHECK(read(api.context, nullptr, reply.tracks, 6, reply.keys, 2) == MMS_E_ARGUMENT);
    CHECK(read(api.context, &reply.list, nullptr, 1, reply.keys, 2) == MMS_E_ARGUMENT);
    CHECK(read(api.context, &reply.list, reply.tracks, 6, nullptr, 1) == MMS_E_ARGUMENT);
    CHECK(read(api.context, &reply.list, reinterpret_cast<Track*>(&reply.list.view), 1, nullptr, 0) == MMS_E_ARGUMENT);
    CHECK(read(api.context, &reply.list, nullptr, 0, reinterpret_cast<Key*>(&reply.list.count), 1) == MMS_E_ARGUMENT);
    // Both output arrays are nonempty. Cover overlap in either order.
    CHECK(read(api.context, &reply.list, reply.tracks, 6, reinterpret_cast<Key*>(reply.tracks + 5), 2) == MMS_E_ARGUMENT);
    CHECK(read(api.context, &reply.list, reply.tracks + 1, 3, reinterpret_cast<Key*>(reply.tracks), 2) == MMS_E_ARGUMENT);
    MmsResult workerResult = MMS_OK;
    std::thread worker([&] { workerResult = full(); });
    worker.join();
    CHECK(workerResult == MMS_E_THREAD && !calls && !std::memcmp(&reply, &marker, sizeof(reply)));

    auto expected = marker;
    expected.list = valid;
    CHECK(read(api.context, &reply.list, nullptr, 0, nullptr, 0) == MMS_OK && calls == 1 && !rowReads && !keyReads &&
          !std::memcmp(&reply, &expected, sizeof(reply)));
    std::memcpy(expected.tracks, tracks.data(), sizeof(expected.tracks));
    CHECK(read(api.context, &reply.list, reply.tracks, 6, nullptr, 0) == MMS_OK && rowReads == 1 && !keyReads &&
          !std::memcmp(&reply, &expected, sizeof(reply)));
    reply = expected = marker;
    expected.list = valid;
    expected.list.view.keyCount = 2;
    std::memcpy(expected.keys, keys.data(), sizeof(expected.keys));
    CHECK(read(api.context, &reply.list, nullptr, 0, reply.keys, 2) == MMS_OK && rowReads == 1 && keyReads == 1 &&
          !std::memcmp(&reply, &expected, sizeof(reply)));

    // A short array never publishes the other one, even if that one fits.
    expected = marker;
    expected.list.count = 6;
    expected.list.view.keyCount = 2;
    for (auto capacities : {std::pair{5u, 2u}, std::pair{6u, 1u}, std::pair{0u, 0u}}) {
        reply = marker;
        CHECK(read(api.context, &reply.list, reply.tracks, capacities.first, reply.keys, capacities.second) ==
              MMS_E_MEMORY && !std::memcmp(&reply, &expected, sizeof(reply)));
    }
    ++candidate.rowsRevision;
    ++candidate.object.generation;
    action = Action::Reenter;
    expected.list = candidate;
    expected.list.view.keyCount = 2;
    std::memcpy(expected.tracks, tracks.data(), sizeof(expected.tracks));
    std::memcpy(expected.keys, keys.data(), sizeof(expected.keys));
    CHECK(full() == MMS_OK && !std::memcmp(&reply, &expected, sizeof(reply)));
    CHECK(nestedRead == MMS_E_BUSY && nestedView == MMS_E_BUSY && !std::memcmp(&nested, &marker, sizeof(nested)));

    reply = marker;
    action = Action::Fail; reject(MMS_E_STALE);
    action = Action::Throw; reject(MMS_E_FAILED);
    action = Action::Normal;
    candidate.object.generation = 0; reject(MMS_E_FAILED);
    candidate = valid; candidate.view.modelSlot = 255; reject(MMS_E_FAILED);
    candidate = valid; candidate.view.globalRowMask |= 0x80000000u; reject(MMS_E_FAILED);
    candidate = valid; candidate.view.h.minor = 1; reject(MMS_E_FAILED);
    candidate = valid; candidate.view.previewDelta = 2; reject(MMS_E_FAILED);
    candidate = valid; --candidate.count; reject(MMS_E_FAILED);
    candidate = valid;
    rows[0].row = 1; reject(MMS_E_FAILED);
    rows = tracks; rows[0].index = valid.boneCount; reject(MMS_E_FAILED);
    rows = tracks; rows[1].index = 0; reject(MMS_E_FAILED);
    rows = tracks; rows[1].kind = MMS_TIMELINE_BONE; rows[1].index = 0; reject(MMS_E_FAILED);
    rows = tracks; rows[2].index = 3; reject(MMS_E_FAILED);
    rows = tracks; rows[4].flags = MMS_TIMELINE_TRACK_FACIAL; reject(MMS_E_FAILED);
    rows = tracks; rows[4].flags = 0; reject(MMS_E_FAILED);
    rows = tracks; rows[4].row = 4; reject(MMS_E_FAILED);
    rows = tracks; rows[3].flags |= MMS_TIMELINE_TRACK_FACIAL; reject(MMS_E_FAILED);
    rows = tracks; std::swap(rows[4], rows[5]); reject(MMS_E_FAILED);
    rows = tracks; rows[4].group = valid.groupCount; reject(MMS_E_FAILED);
    rows = tracks; rows[4].index = valid.morphCount; reject(MMS_E_FAILED);
    rows = tracks; rows[5].group = 1; reject(MMS_E_FAILED);
    rows = tracks; rows[5].row = 200; reject(MMS_E_FAILED);
    CHECK(read(api.context, &reply.list, reply.tracks, 1, reply.keys, 2) == MMS_E_FAILED &&
          !std::memcmp(&reply, &marker, sizeof(reply)));
    rows = tracks;
    points[0].slot = UINT32_MAX; reject(MMS_E_FAILED);
    points = keys; points[0].index = valid.morphCount; reject(MMS_E_FAILED);
    points = keys; points[0].flags = MMS_TIMELINE_COLLAPSED; reject(MMS_E_FAILED);
    points = keys; points[1].slot = 1; reject(MMS_E_FAILED);
    points = keys; points[1].flags |= MMS_TIMELINE_SELECTED; reject(MMS_E_FAILED);
    points = keys; points[1].frame = 3; points[1].slot = 1; reject(MMS_E_FAILED);
    points = keys; points[1].kind = MMS_TIMELINE_BONE; points[1].index = 0; reject(MMS_E_FAILED);
    points = keys;
    action = Action::Stop; reject(MMS_E_NOT_READY);
    client.stopping = false;
    action = Action::Detach; reject(MMS_E_NOT_READY);
    const auto detached = calls;
    reject(MMS_E_NOT_READY);
    CHECK(calls == detached && !store.HasLeases(client));
}

static void SceneModelTrackLabelAccessChecks() {
    using List = MmsModelTrackLabelsV1;
    using Label = MmsModelTrackLabelV1;
    struct Reply { List list; Label rows[6]; char text[16]; uint64_t guard; };
    Reply marker{};
    std::memset(&marker, 0x5a, sizeof(marker));
    marker.list = {Header<List>(), {{7, 8}, 9}, 10, MMS_TIMELINE_TEXT_UTF8, 71, 72, 73};
    const std::vector<Label> valid{
        {MMS_TIMELINE_BONE, 1, 0, MMS_TIMELINE_LABEL_EXPANDED | MMS_TIMELINE_LABEL_SELECTED, 0, 1, 0},
        {MMS_TIMELINE_DISPLAY, UINT32_MAX, 1, MMS_TIMELINE_LABEL_EXPANDED, 1, 1, 2},
        {MMS_TIMELINE_GROUP, 2, 2, 0, 4, 3, 0},
        {MMS_TIMELINE_MORPH, 3, 2, MMS_TIMELINE_LABEL_MARKED | MMS_TIMELINE_LABEL_SELECTED, 7, 1, 0},
        {MMS_TIMELINE_MORPH, 3, 2, 0, 8, 1, 0},
        {MMS_TIMELINE_BONE, 0, 2, MMS_TIMELINE_LABEL_SELECTED, 9, 1, 1}};
    const std::string utf8 = "RDIK\xe8\xa1\xa8mmbB";
    const std::string stored = "RDIK\x95\x5c" "AmmbB";
    auto rows = valid;
    auto bytes = utf8;
    uint32_t groupCount = 3;
    unsigned calls = 0;
    SceneClient client;
    MmsTimelineApiV1 api{};
    SceneLiveAccess live;
    enum class Action { Normal, Reenter, Throw, Stop, Detach };
    auto action = Action::Normal;
    auto nested = marker;
    MmsResult nestedLabels = MMS_OK, nestedTracks = MMS_OK;
    live.timeline = [](MmsTimelineViewV1&, std::vector<MmsTimelineKeyV1>*) { return MMS_OK; };
    live.accessoryTracks = [](MmsAccessoryTracksV1&, MmsAccessoryTrackV1*) { return MMS_OK; };
    live.modelTracks = NoActiveTimelineModel;
    live.modelTrackLabels = [&](const List& request, uint32_t& groups, std::vector<Label>& result,
                                 std::string& data) -> MmsResult {
        ++calls;
        groups = groupCount;
        result = rows;
        data = request.format == MMS_TIMELINE_TEXT_STORED ? stored : bytes;
        if (!Same(request.object, marker.list.object) || request.rowsRevision != marker.list.rowsRevision)
            return MMS_E_STALE;
        switch (action) {
        case Action::Reenter: {
            action = Action::Normal;
            nestedLabels = api.readModelTrackLabels(api.context, &nested.list, nested.rows, 6, nested.text, 11);
            MmsModelTracksV1 tracks{Header<MmsModelTracksV1>()};
            nestedTracks = api.readModelTracks(api.context, &tracks, nullptr, 0, nullptr, 0);
            break;
        }
        case Action::Throw: throw std::runtime_error("label provider failed after collection");
        case Action::Stop: client.stopping = true; break;
        case Action::Detach: client.store = nullptr; break;
        default: break;
        }
        return MMS_OK;
    };
    SceneStore store([](const auto&, auto&) { return MMS_E_FAILED; }, {}, {}, {}, std::move(live));
    CHECK(store.TimelineApi(client, api) == MMS_OK && api.readModelTrackLabels);
    const auto read = api.readModelTrackLabels;
    auto reply = marker;
    const auto full = [&] { return read(api.context, &reply.list, reply.rows, 6, reply.text, 11); };
    const auto reject = [&](MmsResult result) {
        const auto before = reply;
        CHECK(full() == result && !std::memcmp(&reply, &before, sizeof(reply)));
    };
    for (auto header : {MmsHeader{sizeof(List)-1, 1, 0}, MmsHeader{sizeof(List)+1, 1, 0},
                        MmsHeader{sizeof(List), 2, 0}, MmsHeader{sizeof(List), 1, 1}}) {
        reply.list.h = header;
        reject(MMS_E_ARGUMENT);
    }
    reply = marker; reply.list.object.id = {}; reject(MMS_E_ARGUMENT);
    reply = marker; reply.list.object.generation = 0; reject(MMS_E_ARGUMENT);
    reply = marker; reply.list.format = 2; reject(MMS_E_ARGUMENT);
    reply = marker;
    CHECK(read(nullptr, &reply.list, nullptr, 0, nullptr, 0) == MMS_E_ARGUMENT);
    CHECK(read(api.context, nullptr, reply.rows, 6, reply.text, 11) == MMS_E_ARGUMENT);
    CHECK(read(api.context, &reply.list, nullptr, 1, nullptr, 0) == MMS_E_ARGUMENT);
    CHECK(read(api.context, &reply.list, nullptr, 0, nullptr, 1) == MMS_E_ARGUMENT);
    CHECK(read(api.context, &reply.list, reply.rows, 6, nullptr, 0) == MMS_E_ARGUMENT);
    CHECK(read(api.context, &reply.list, nullptr, 0, reply.text, 11) == MMS_E_ARGUMENT);
    CHECK(read(api.context, &reply.list, reinterpret_cast<Label*>(&reply.list.count), 1, reply.text, 11) == MMS_E_ARGUMENT);
    CHECK(read(api.context, &reply.list, reply.rows, 6, reinterpret_cast<char*>(&reply.list.groupCount), 1) == MMS_E_ARGUMENT);
    CHECK(read(api.context, &reply.list, reply.rows, 6, reinterpret_cast<char*>(reply.rows + 5), 11) == MMS_E_ARGUMENT);
    CHECK(read(api.context, &reply.list, reply.rows + 1, 5, reinterpret_cast<char*>(reply.rows), sizeof(Label)+1) ==
          MMS_E_ARGUMENT);
    MmsResult workerResult = MMS_OK;
    std::thread worker([&] { workerResult = full(); });
    worker.join();
    CHECK(workerResult == MMS_E_THREAD && !calls && !std::memcmp(&reply, &marker, sizeof(reply)));

    auto expected = marker;
    expected.list.count = 6;
    expected.list.byteCount = 11;
    for (auto sizes : {std::pair{5u, 11u}, std::pair{6u, 10u}, std::pair{0u, 0u}}) {
        reply = marker;
        CHECK(read(api.context, &reply.list, reply.rows, sizes.first, reply.text, sizes.second) == MMS_E_MEMORY &&
              !std::memcmp(&reply, &expected, sizeof(reply)));
    }
    expected.list.groupCount = 3;
    CHECK(read(api.context, &reply.list, nullptr, 0, nullptr, 0) == MMS_OK &&
          !std::memcmp(&reply, &expected, sizeof(reply)));
    action = Action::Reenter;
    std::memcpy(expected.rows, valid.data(), sizeof(expected.rows));
    std::memcpy(expected.text, utf8.data(), utf8.size());
    CHECK(full() == MMS_OK && !std::memcmp(&reply, &expected, sizeof(reply)));
    CHECK(nestedLabels == MMS_E_BUSY && nestedTracks == MMS_E_BUSY && !std::memcmp(&nested, &marker, sizeof(nested)));
    // A repeated reference can change its mark and text without a geometry revision.
    expected.rows[4].flags = rows[4].flags = MMS_TIMELINE_LABEL_MARKED | MMS_TIMELINE_LABEL_SELECTED;
    expected.text[8] = bytes[8] = 'x';
    CHECK(full() == MMS_OK && !std::memcmp(&reply, &expected, sizeof(reply)));
    reply.list.format = expected.list.format = MMS_TIMELINE_TEXT_STORED;
    std::memcpy(expected.text, stored.data(), stored.size());
    CHECK(full() == MMS_OK && !std::memcmp(&reply, &expected, sizeof(reply)));

    reply = marker; ++reply.list.object.generation; reject(MMS_E_STALE);
    reply = marker; ++reply.list.object.id.lo; reject(MMS_E_STALE);
    reply = marker; reply.list.rowsRevision = 0; reject(MMS_E_STALE);
    reply = marker;
    action = Action::Throw; reject(MMS_E_FAILED);
    action = Action::Normal;
    rows = valid;
    groupCount = 7; reject(MMS_E_FAILED);
    groupCount = 3;
    rows[0].kind = MMS_TIMELINE_GROUP; reject(MMS_E_FAILED);
    rows = valid; rows[1].index = 0; reject(MMS_E_FAILED);
    rows = valid; rows[2].flags = MMS_TIMELINE_LABEL_MARKED; reject(MMS_E_FAILED);
    rows = valid; rows[3].group = groupCount; reject(MMS_E_FAILED);
    rows = valid; rows[3].flags = MMS_TIMELINE_LABEL_EXPANDED; reject(MMS_E_FAILED);
    rows = valid; rows[3].kind = MMS_TIMELINE_BONE; reject(MMS_E_FAILED);
    rows = valid; rows[3].index = UINT32_MAX; reject(MMS_E_FAILED);
    rows = valid; --rows[4].offset; reject(MMS_E_FAILED);
    rows = valid; rows[5].alternateBytes = UINT32_MAX; reject(MMS_E_FAILED);
    rows = valid; rows[5].alternateBytes = 0; reject(MMS_E_FAILED);
    rows = valid; rows[2].primaryBytes = 1; rows[2].alternateBytes = 2; reject(MMS_E_FAILED);
    rows = valid; rows[2].primaryBytes = 2; --rows[3].offset; ++rows[3].primaryBytes; reject(MMS_E_FAILED);
    rows = valid; bytes = stored; reject(MMS_E_FAILED);
    bytes = utf8; bytes[5] = '\0'; reject(MMS_E_FAILED);
    bytes.clear(); rows.clear(); groupCount = 0;
    expected = marker;
    expected.list.count = expected.list.byteCount = expected.list.groupCount = 0;
    CHECK(full() == MMS_OK && !std::memcmp(&reply, &expected, sizeof(reply)));
    reply = marker;
    action = Action::Stop; reject(MMS_E_NOT_READY);
    client.stopping = false;
    action = Action::Detach; reject(MMS_E_NOT_READY);
    const auto detached = calls;
    reject(MMS_E_NOT_READY);
    CHECK(calls == detached && !store.HasLeases(client));
}

static void SceneChecks() {
    SceneTextureImageChecks();
    SceneEditorFlagChecks();
    SceneLiveAccessChecks();
    SceneNameAccessChecks();
    SceneSourcePathAccessChecks();
    SceneRevisionAccessChecks();
    SceneTimelineAccessChecks();
    SceneAccessoryTrackAccessChecks();
    SceneModelTrackAccessChecks();
    SceneModelTrackLabelAccessChecks();
    SceneIdentity identities; int token = 0;
    const auto original = identities.Get(&token).object;
    const auto boneId = identities.Element(&token, MMS_CHANNEL_BONES, 0);
    CHECK(!Empty(original.id) && original.generation && !Empty(boneId));
    CHECK(Same(original, identities.Get(&token).object));
    auto saved = identities.Get(&token);
    identities.Forget(&token); CHECK(identities.Known(original.id));
    const auto replacement = identities.Get(&token).object;
    CHECK(!Same(original.id, replacement.id) && original.generation != replacement.generation);
    identities.Replace({{&token, saved}});
    CHECK(Same(identities.Get(&token).object.id, original.id));
    {
        SceneIdentity adapted; int changed = 0, unchanged = 0;
        const auto changedObject = adapted.Get(&changed).object;
        const auto unchangedObject = adapted.Get(&unchanged).object;
        const auto changedBone = adapted.Element(&changed, MMS_CHANNEL_BONES, 0);
        const auto changedVertex = adapted.Element(&changed, MMS_CHANNEL_MESH, 2);
        const auto unchangedBone = adapted.Element(&unchanged, MMS_CHANNEL_BONES, 0);
        const auto changedEntry = adapted.Get(&changed), unchangedEntry = adapted.Get(&unchanged);
        adapted.Replace({{&changed, changedEntry, false}, {&unchanged, unchangedEntry}});
        CHECK(Same(adapted.Get(&changed).object.id, changedObject.id));
        CHECK(adapted.Get(&changed).object.generation != changedObject.generation);
        CHECK(adapted.Get(&changed).elements.empty());
        CHECK(adapted.Known(changedBone) && adapted.Known(changedVertex));
        CHECK(!Same(adapted.Element(&changed, MMS_CHANNEL_BONES, 0), changedBone));
        CHECK(!Same(adapted.Element(&changed, MMS_CHANNEL_MESH, 2), changedVertex));
        CHECK(Same(adapted.Get(&unchanged).object.id, unchangedObject.id));
        CHECK(Same(adapted.Element(&unchanged, MMS_CHANNEL_BONES, 0), unchangedBone));
        const auto settled = adapted.Get(&changed);
        const auto unchangedIdentity = [&] {
            const auto& current = adapted.Get(&changed);
            return Same(current.object, settled.object) &&
                std::equal(current.elements.begin(), current.elements.end(),
                    settled.elements.begin(), settled.elements.end(), [](const auto& a, const auto& b) {
                        return a.first == b.first && Same(a.second, b.second);
                    });
        };
        auto bad = changedEntry;
        bad.elements.begin()->second = unchangedBone;
        CHECK(Throws([&] { adapted.Replace({{&changed, bad, false}, {&unchanged, unchangedEntry}}); }));
        CHECK(unchangedIdentity());
        bad = changedEntry; bad.elements.begin()->second = {};
        CHECK(Throws([&] { adapted.Replace({{&changed, bad, false}}); }));
        CHECK(unchangedIdentity());
    }
    CHECK(identities.Get(&token).object.generation != original.generation);
    CHECK(Same(identities.Element(&token, MMS_CHANNEL_BONES, 0), boneId));
    CHECK(Throws([&] { identities.Replace({{&token, saved},{&token, saved}}); }));
    CHECK(Same(identities.Get(&token).object.id, original.id));
    const auto makeData = [&](const char* name) {
        auto data = std::make_shared<SceneData>(); data->time = {1,30}; data->supported = MMS_CHANNEL_BONES;
        SceneData::Channels object; object.object.h = Header<MmsObjectV1>(); object.object.object = identities.Get(&token).object;
        object.object.name = data->Keep(std::string(name));
        MmsBoneV1 bone{}; bone.h = Header<MmsBoneV1>(); bone.id = boneId; bone.name = data->Keep(std::string("骨骼"));
        object.values[MMS_CHANNEL_BONES] = data->Keep(std::vector<MmsBoneV1>{bone});
        data->objects.push_back(object); return data;
    };
    auto current = makeData("旧模型");
    MmsSceneApiV1 api{}; bool nested = false; MmsResult nestedResult = MMS_OK;
    SceneStore store([&](const MmsSceneQueryV1& query, auto& out) {
        if(nested) { MmsSnapshotV1 ignored{}; nestedResult = api.acquire(api.context,&query,&ignored); }
        out = current; return MMS_OK;
    }, [&](MmsId id) { return identities.Known(id); });
    SceneClient client, stranger; MmsSceneApiV1 other{};
    CHECK(store.Api(client, api) == MMS_OK && store.Api(stranger, other) == MMS_OK);
    MmsSceneQueryV1 query{}; query.h = Header<MmsSceneQueryV1>(); query.time = {2,60}; query.channels = MMS_CHANNEL_BONES;
    MmsSnapshotV1 old{};
    CHECK(api.acquire(api.context,&query,&old)==MMS_OK && store.HasLeases(client));
    auto now=query;now.flags=MMS_SCENE_CURRENT_TIME;now.time={};MmsSnapshotV1 latest{};
    CHECK(api.acquire(api.context,&now,&latest)==MMS_OK);api.release(api.context,latest.handle);
    now.flags=2;CHECK(api.acquire(api.context,&now,&latest)==MMS_E_ARGUMENT);
    MmsSpan objects{}, bones{};
    CHECK(api.objects(api.context,old.handle,&objects)==MMS_OK && objects.count==1);
    const auto* oldObject = static_cast<const MmsObjectV1*>(objects.data);
    CHECK(api.readChannel(api.context,old.handle,oldObject->object,MMS_CHANNEL_BONES,&bones)==MMS_OK && bones.count==1);
    CHECK(other.objects(other.context,old.handle,&objects)==MMS_E_STALE);
    other.release(other.context,old.handle); CHECK(store.HasLeases(client));
    current = makeData("新模型"); current->revision = 2;
    CHECK(String(oldObject->name)=="旧模型" && String(static_cast<const MmsBoneV1*>(bones.data)->name)=="骨骼");
    MmsSnapshotV1 newer{}; nested=true;
    CHECK(api.acquire(api.context,&query,&newer)==MMS_OK && nestedResult==MMS_E_BUSY); nested=false;
    CHECK(newer.sceneRevision==2 && old.sceneRevision==1);
    query.time={2,30}; CHECK(api.acquire(api.context,&query,&newer)==MMS_E_NOT_READY);
    query.time={0,0}; CHECK(api.acquire(api.context,&query,&newer)==MMS_E_ARGUMENT);
    query.time={1,30}; query.channels=MMS_CHANNEL_MESH;
    CHECK(api.acquire(api.context,&query,&newer)==MMS_E_UNSUPPORTED);
    query.channels=MMS_CHANNEL_BONES;
    CHECK(api.readChannel(api.context,old.handle,oldObject->object,3,&bones)==MMS_E_ARGUMENT);
    auto stale = oldObject->object; ++stale.generation;
    query.objects={&stale,1,sizeof(stale),1}; CHECK(api.acquire(api.context,&query,&newer)==MMS_E_STALE);
    query.objects={&oldObject->object,1,sizeof(stale),1}; current->objects.clear();
    CHECK(api.acquire(api.context,&query,&newer)==MMS_E_STALE);
    query.objects={};
    MmsResult workerAcquire=MMS_OK, workerRead=MMS_E_FAILED;
    std::thread worker([&] { MmsSnapshotV1 ignored{}; MmsSpan records{};
        workerAcquire=api.acquire(api.context,&query,&ignored);
        workerRead=api.objects(api.context,old.handle,&records);
        api.release(api.context,old.handle);
    }); worker.join();
    CHECK(workerAcquire==MMS_E_THREAD && workerRead==MMS_OK);
    CHECK(api.objects(api.context,old.handle,&objects)==MMS_E_STALE);
    api.release(api.context,newer.handle); CHECK(!store.HasLeases(client));
    client.stopping=true; CHECK(api.acquire(api.context,&query,&newer)==MMS_E_NOT_READY);
    CHECK(Normalize({INT64_MIN,uint64_t(1)<<63}).numerator==-1);
    CHECK(Normalize({0,UINT64_MAX}).denominator==1);
}
