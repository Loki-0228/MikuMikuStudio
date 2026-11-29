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

static void SceneChecks() {
    SceneTextureImageChecks();
    SceneEditorFlagChecks();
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
