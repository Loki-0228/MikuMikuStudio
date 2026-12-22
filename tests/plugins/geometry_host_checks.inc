#include "mikumikustudio/pmx21_morph.hpp"
#if !MMD_ORIGINAL_PROFILE
#include "../../src/plugins/native_model_toon.hpp"
#include "../../src/plugins/native_pose_scope.hpp"
#endif
namespace scene_geometry_checks {
using namespace mikumikustudio::plugins;
bool Near(float a,float b) { return std::fabs(a-b)<.00001f; }
template<class T> const T& Channel(const MmsSceneApiV1& api,MmsHandle handle,MmsObjectRef object,uint32_t channel) {
    MmsSpan span{};Check(api.readChannel(api.context,handle,object,channel,&span)==MMS_OK && span.count && span.stride==sizeof(T),"typed geometry channel");
    return *static_cast<const T*>(span.data);
}
void CheckTextureMetadata(const MmsSceneApiV1& api, MmsHandle snapshot, MmsObjectRef object,
                          MmsId reference, const char* filename, uint32_t width, uint32_t height,
                          bool importerClearedPath = false) {
    MmsSpan textures{};
    Check(api.readChannel(api.context, snapshot, object, MMS_CHANNEL_TEXTURES, &textures) == MMS_OK &&
          (!textures.count || (textures.data && textures.stride == sizeof(MmsTextureV1))), "texture channel rows");
    const auto* rows = static_cast<const MmsTextureV1*>(textures.data);
    const MmsTextureV1* match = nullptr;
    for (uint64_t i = 0; i < textures.count; ++i) {
        if (std::filesystem::u8path(String(rows[i].path)).filename() == filename) {
            Check(!match, "one texture row for the fixture filename");
            match = &rows[i];
        }
    }
    if (importerClearedPath) {
        Check(Empty(reference) && !match, "PMX importer cleared the missing diffuse path and no texture ID was published");
        return;
    }
    Check(match && !Empty(reference) && Same(reference, match->id), "material references its named texture row");
    std::printf("TEXTURE %s width=%u height=%u format=%u colorSpace=%u\n",
                filename, match->width, match->height, match->format, match->colorSpace);
    Check(match->width == width && match->height == height && match->colorSpace == 0 &&
          match->format == (width ? D3DFMT_A8R8G8B8 : D3DFMT_UNKNOWN) && (!width || match->revision),
          "texture description matches the resident resource or the unknown fallback");
}
void CheckTextureImage(const MmsSceneApiV1& scene, const MmsRenderImageApiV1& images, MmsHandle snapshot,
                       MmsObjectRef object, MmsId texture, MmsResult expected, uint32_t width, uint32_t height,
                       const unsigned char* firstPixel) {
    MmsHandle image = 12345;
    const auto result = scene.acquireTextureImage(scene.context, snapshot, object, texture, &image);
    std::printf("TEXTURE_IMAGE result=%d expected=%d\n", result, expected);
    Check(result == expected, "scene texture capture result");
    if (result != MMS_OK) {
        Check(image == 12345, "failed capture preserves output");
        return;
    }
    MmsRenderImageInfoV1 info{};
    MmsRenderImageMapV1 mapping{};
    Check(images.describe(images.context, image, &info) == MMS_OK && info.width == width &&
          info.height == height && info.format == MMS_IMAGE_BGRA8 && info.colorSpace == MMS_IMAGE_COLOR_UNKNOWN &&
          info.alphaMode == MMS_IMAGE_ALPHA_UNKNOWN, "captured scene texture image metadata");
    Check(images.mapRead(images.context, image, &mapping) == MMS_OK && mapping.pixels && mapping.rowStride == width * 4 &&
          mapping.byteCount == uint64_t(height) * mapping.rowStride, "captured texture maps tightly packed rows");
    Check(images.release(images.context, image) == MMS_OK && std::memcmp(mapping.pixels, firstPixel, 4) == 0,
          "released image mapping retains the fixture's first BGRA pixel");
    Check(images.unmap(images.context, mapping.mapping) == MMS_OK, "release scene texture mapping");
}
#include "definition_host_checks.inc"
void CheckResidentFormats(D3DRenderer& host, const MmsRenderImageApiV1& capture, const MmsRenderImageApiV1& images) {
    struct Case { D3DFORMAT native; uint32_t format, alpha; };
    const Case cases[] = {
        {D3DFMT_A8R8G8B8, MMS_IMAGE_BGRA8, MMS_IMAGE_ALPHA_UNKNOWN},
        {D3DFMT_X8R8G8B8, MMS_IMAGE_BGRA8, MMS_IMAGE_ALPHA_OPAQUE},
        {D3DFMT_A8B8G8R8, MMS_IMAGE_RGBA8, MMS_IMAGE_ALPHA_UNKNOWN},
        {D3DFMT_X8B8G8R8, MMS_IMAGE_RGBA8, MMS_IMAGE_ALPHA_OPAQUE},
        {D3DFMT_R5G6B5, 0, 0},
    };
    auto scratch = std::make_unique<D3DRenderer>();
    std::array<std::wstring, std::size(cases)> names{};
    std::array<Microsoft::WRL::ComPtr<IDirect3DTexture9>, std::size(cases)> textures{};
    for (size_t i = 0; i < std::size(cases); ++i) {
        Check(SUCCEEDED(host.device->CreateTexture(2, 2, 1, 0, cases[i].native, D3DPOOL_SCRATCH,
                                                  textures[i].GetAddressOf(), nullptr)), "create private format texture");
        names[i] = L"fixture-" + std::to_wstring(i);
        scratch->resourcePool[i].heapBuffer = names[i].data();
        scratch->resourcePool[i].comObject = textures[i].Get();
    }
    const std::array<unsigned char, 16> source{1,2,3,19,4,5,6,37,7,8,9,53,10,11,12,71};
    for (size_t i = 0; i < std::size(cases); ++i) {
        const auto& test = cases[i];
        auto& texture = textures[i];
        if (test.format) {
            D3DLOCKED_RECT locked{};
            Check(SUCCEEDED(texture->LockRect(0, &locked, nullptr, 0)) && locked.pBits && locked.Pitch >= 8,
                  "lock private format texture for upload");
            for (size_t row = 0; row < 2; ++row)
                std::memcpy(static_cast<unsigned char*>(locked.pBits) + row * locked.Pitch, source.data() + row * 8, 8);
            Check(SUCCEEDED(texture->UnlockRect(0)), "publish private format pixels");
            Check(SUCCEEDED(texture->LockRect(0, &locked, nullptr, D3DLOCK_READONLY)) && locked.pBits && locked.Pitch >= 8,
                  "read back the native format fixture");
            for (size_t row = 0; row < 2; ++row)
                Check(!std::memcmp(static_cast<const unsigned char*>(locked.pBits) + row * locked.Pitch,
                                   source.data() + row * 8, 8), "source preserves channel and unused X bytes");
            Check(SUCCEEDED(texture->UnlockRect(0)), "release fixture read lock");
        }
        const std::string path = Utf8(names[i]);
        MmsTextureV1 row{};
        row.h = Header<MmsTextureV1>();
        row.path = Text(path);
        D3DSURFACE_DESC level{};
        Check(DescribeTextureResource(scratch.get(), names[i].c_str(), level, row.revision), "describe private format texture");
        row.width = level.Width;
        row.height = level.Height;
        row.format = level.Format;
        MmsHandle image = 12345;
        const auto result = CopySceneTextureImage(scratch.get(), row, capture, &image);
        std::printf("D3D_FORMAT native=%u image=%u alpha=%u result=%d\n", row.format, test.format, test.alpha, result);
        if (!test.format) {
            Check(result == MMS_E_UNSUPPORTED && image == 12345, "unsupported texture format preserves output");
            continue;
        }
        Check(result == MMS_OK, "capture private four-channel texture");
        MmsRenderImageInfoV1 info{};
        Check(images.describe(images.context, image, &info) == MMS_OK && info.format == test.format &&
              info.alphaMode == test.alpha && info.colorSpace == MMS_IMAGE_COLOR_UNKNOWN,
              "CPU image reports native channel order and alpha interpretation");
        MmsRenderImageMapV1 mapping{};
        Check(images.mapRead(images.context, image, &mapping) == MMS_OK && mapping.rowStride == 8 &&
              mapping.byteCount == source.size(), "mapped native format has two packed rows");
        auto expected = source;
        if (test.alpha == MMS_IMAGE_ALPHA_OPAQUE)
            for (size_t a = 3; a < expected.size(); a += 4) expected[a] = 255;
        Check(!std::memcmp(mapping.pixels, expected.data(), expected.size()), "all color and alpha bytes match");
        Check(images.unmap(images.context, mapping.mapping) == MMS_OK &&
              images.release(images.context, image) == MMS_OK, "release private texture image");
    }
    // Return the thread-local lookup index to the active renderer before destroying the fixture resources.
    FindTextureResource(&host, names.front().c_str());
}
#if !MMD_ORIGINAL_PROFILE
void CheckToonEdits(MMDApp& app, const MmsSceneApiV1& api, MmsObjectRef object) {
    constexpr auto channels = MMS_CHANNEL_MATERIALS | MMS_CHANNEL_TEXTURES;
    const auto capture = [&](uint64_t mask) {
        MmsSceneQueryV1 query{};
        query.h = Header<MmsSceneQueryV1>(); query.time = {0,1}; query.channels = mask;
        query.objects = {&object, 1, sizeof(object), 1};
        MmsSnapshotV1 snapshot{};
        Check(api.acquire(api.context, &query, &snapshot) == MMS_OK, "capture selected Toon channels");
        return snapshot.handle;
    };
    const auto revisions = [&] {
        MmsSceneRevisionsV1 result{};
        result.h = Header<MmsSceneRevisionsV1>();
        Check(api.queryRevisions(api.context, object, MMS_OBJECT_MODEL, 0, &result) == MMS_OK,
              "read live Toon channel revisions");
        return result;
    };
    const auto toon = [&](MmsHandle handle) {
        const auto id = Channel<MmsMaterialV1>(api, handle, object, MMS_CHANNEL_MATERIALS).toon;
        MmsSpan textures{};
        Check(api.readChannel(api.context, handle, object, MMS_CHANNEL_TEXTURES, &textures) == MMS_OK &&
              textures.stride == sizeof(MmsTextureV1), "read Toon texture rows");
        const auto* rows = static_cast<const MmsTextureV1*>(textures.data);
        for (uint64_t i = 0; i < textures.count; ++i)
            if (Same(id, rows[i].id)) return rows[i];
        Check(false, "material Toon ID resolves to a texture");
        return MmsTextureV1{};
    };
    auto& model = *mdl::Mdl(app.ModelSlot(0));
    auto& material = mdl::Materials(app.ModelSlot(0))[0];
    const auto original = material;
    const auto dirty = app.EnhancedModelDirty();
    decltype(model.pmdToonFileNames) names;
    std::memcpy(names, model.pmdToonFileNames, sizeof(names));
    // Keep this fixture independent of the installation's built-in Toon bitmaps.
    std::memset(model.pmdToonFileNames, 0, sizeof(names));
    material.toonReference = 0;
    auto& entry = model.pmdToonFileNames[0];
    strcpy_s(entry, "color.bmp");
    const auto a = capture(channels);
    const auto before = revisions();
    const auto first = toon(a);
    const auto directory = Utf8(model.modelDirectory);
    Check(String(first.path) == directory + "color.bmp" && first.width == 16 && first.height == 16,
          "indexed Toon exposes the resident file in the model directory");
    {
        StorageStore storage;
        SharedHistory history(storage);
        NativePoseTestBinding binding(app, history);
        NativeModelToonPlan plan;
        ModelToonDraft draft;
        Check(plan.Begin(app, 0) == MMS_OK && plan.Read(draft) == MMS_OK, "begin real Toon table edit");
        draft[0] = L"shade.bmp";
        std::shared_ptr<HistoryChange> change;
        std::unique_ptr<SharedHistory::NativeTransaction> pending;
        Check(plan.Set(draft) == MMS_OK && plan.Take(change) == MMS_OK && change &&
              history.PrepareNative("Change model Toon", change, pending, SharedHistory::NativeIntent::ExplicitCommit) == MMS_OK &&
              !revisions().dirtyChannels, "staging a Toon edit leaves published revisions clean");
        Check(history.CommitNative(std::move(pending)) == MMS_OK && revisions().dirtyChannels == channels,
              "committing a Toon edit invalidates materials and textures");
        const auto partial = capture(MMS_CHANNEL_MATERIALS);
        const auto mid = revisions();
        Check(mid.dirtyChannels == MMS_CHANNEL_TEXTURES && mid.materialRevision > before.materialRevision &&
              mid.textureRevision == before.textureRevision, "material capture leaves texture revision pending");
        api.release(api.context, partial);
        const auto b = capture(channels);
        const auto second = toon(b);
        const auto after = revisions();
        Check(!after.dirtyChannels && after.textureRevision > before.textureRevision &&
              after.meshRevision == before.meshRevision && after.structureRevision == before.structureRevision &&
              Same(first.id, second.id) && String(second.path) == directory + "shade.bmp" &&
              second.width == first.width && second.height == first.height && String(toon(a).path) == directory + "color.bmp",
              "same-size Toon edit preserves slot ID, mesh and old lease");
        auto previous = after;
        for (bool redo : {false, true}) {
            Check(history.History(redo) == MMS_OK && revisions().dirtyChannels == channels,
                  "Toon undo and redo invalidate both channels without reloading");
            const auto current = capture(channels);
            const auto row = toon(current);
            const auto now = revisions();
            Check(row.revision == second.revision && Same(row.id, first.id) &&
                  String(row.path) == directory + (redo ? "shade.bmp" : "color.bmp") && !now.dirtyChannels &&
                  now.textureRevision > previous.textureRevision && now.materialRevision > previous.materialRevision,
                  "changing only the Toon path advances both revisions within one cache generation");
            previous = now;
            api.release(api.context, current);
        }
        api.release(api.context, b);
    }
    api.release(api.context, a);
    if (model.physicsMode == 2) {
        material.toonReference = 0xfe;
        wcscpy_s(material.toonPath, material.texturePath);
        const auto own = capture(channels);
        Check(String(toon(own).path) == directory + "color.bmp", "private PMX Toon ignores indexed overrides");
        api.release(api.context, own);
    }
    material.toonReference = 0;
    strcpy_s(entry, "toon07.bmp");
    const auto shared = capture(channels);
    Check(Empty(Channel<MmsMaterialV1>(api, shared, object, MMS_CHANNEL_MATERIALS).toon),
          "remapped shared Toon has no file-backed texture");
    api.release(api.context, shared);
    material = original;
    std::memcpy(model.pmdToonFileNames, names, sizeof(names));
    app.EnhancedModelDirty() = dirty;
}
#endif
void Run(MMDApp* app) {
    wchar_t path[32768]{};GetEnvironmentVariableW(L"MMS_SCENE_TEST_MODEL",path,32768);LoadModelFile(app,path,false);
    Check(app->ModelSlot(0)!=nullptr,"load original geometry model");
    auto& model=*mdl::Mdl(app->ModelSlot(0));const bool pmx=model.physicsMode==2;
    GetEnvironmentVariableW(L"MMS_SCENE_TEST_ACCESSORY",path,32768);LoadAccessoryFile(path);
    Check(app->AccessorySlot(0)!=nullptr,"load original accessory geometry");
    auto store = CreateSceneStore(app);
    RenderImageStore imageStore;
    RenderImageStore::Client imageClient;
    imageClient.owner = &imageStore;
    SceneClient client;
    client.textureImages = imageStore.SceneTextureApi(imageClient);
    const auto images = imageStore.Api(imageClient);
    MmsSceneApiV1 scene{};
    Check(store->Api(client, scene) == MMS_OK, "bind scene texture image service");
    const auto& api = scene;
    MmsSceneQueryV1 query{};query.h=Header<MmsSceneQueryV1>();query.time={0,1};
    query.channels=511;
    MmsSnapshotV1 snapshot{};Check(api.acquire(api.context,&query,&snapshot)==MMS_OK,"acquire bind geometry and materials");
    MmsSpan objects{};api.objects(api.context,snapshot.handle,&objects);Check(objects.count==2,"enumerate model and accessory");
    const auto object=static_cast<const MmsObjectV1*>(objects.data)[0];
    const auto accessory=static_cast<const MmsObjectV1*>(objects.data)[1];
    const auto& mesh=Channel<MmsMeshV1>(api,snapshot.handle,object.object,MMS_CHANNEL_MESH);
    const auto& binding=Channel<MmsBindingV1>(api,snapshot.handle,object.object,MMS_CHANNEL_BINDING);
    const auto& material=Channel<MmsMaterialV1>(api,snapshot.handle,object.object,MMS_CHANNEL_MATERIALS);
    const auto& acsMaterial=Channel<MmsMaterialV1>(api,snapshot.handle,accessory.object,MMS_CHANNEL_MATERIALS);
    wchar_t missingOption[2]{};
    const bool hasTextureFixture = GetEnvironmentVariableW(L"MMS_GEOMETRY_MISSING_TEXTURES", missingOption, 2) == 1;
    const bool missing = hasTextureFixture && missingOption[0] == L'1';
    const bool screen = GetEnvironmentVariableW(L"MMS_GEOMETRY_SCREEN_TEXTURE", nullptr, 0) != 0;
    CheckTextureImage(scene, images, snapshot.handle, object.object, {UINT64_MAX, UINT64_MAX},
                      MMS_E_NOT_FOUND, 0, 0, nullptr);
    const unsigned char modelPixel[] = {30, 70, 220, 255}, accessoryPixel[] = {20, 50, 80, 255};
    if (screen) {
        CheckResidentFormats(*app->Renderer(), client.textureImages, images);
        CheckTextureMetadata(api, snapshot.handle, object.object, material.texture, "screen.bmp", 16, 16);
        CheckTextureMetadata(api, snapshot.handle, accessory.object, acsMaterial.texture, "screen.bmp", 0, 0);
        Check(!Same(material.texture, acsMaterial.texture), "same filename has distinct file and virtual texture IDs");
        CheckTextureImage(scene, images, snapshot.handle, object.object, material.texture, MMS_OK, 16, 16, modelPixel);
        CheckTextureImage(scene, images, snapshot.handle, accessory.object, acsMaterial.texture, MMS_E_UNSUPPORTED, 0, 0, nullptr);
        api.release(api.context, snapshot.handle);
        ResetAppState(app);
        return;
    }
    CheckTextureMetadata(api, snapshot.handle, object.object, material.texture,
                         missing ? "missing-model.bmp" : "color.bmp", missing ? 0 : 16, missing ? 0 : 16, missing && pmx);
    CheckTextureMetadata(api, snapshot.handle, accessory.object, acsMaterial.texture,
                         missing ? "missing-accessory.bmp" : hasTextureFixture ? "accessory.bmp" : "color.bmp",
                         missing ? 0 : hasTextureFixture ? 8 : 16, missing ? 0 : hasTextureFixture ? 4 : 16);
    if (missing) {
        if (!pmx)
            CheckTextureImage(scene, images, snapshot.handle, object.object, material.texture, MMS_E_NOT_FOUND, 0, 0, nullptr);
        CheckTextureImage(scene, images, snapshot.handle, accessory.object, acsMaterial.texture, MMS_E_NOT_FOUND, 0, 0, nullptr);
        api.release(api.context,snapshot.handle);
        ResetAppState(app);
        return;
    }
    CheckTextureImage(scene, images, snapshot.handle, object.object, material.texture, MMS_OK, 16, 16, modelPixel);
    CheckTextureImage(scene, images, snapshot.handle, accessory.object, acsMaterial.texture, MMS_OK,
                      hasTextureFixture ? 8 : 16, hasTextureFixture ? 4 : 16, hasTextureFixture ? accessoryPixel : modelPixel);
    Check(!Same(material.texture, acsMaterial.texture), "model and accessory texture slots have independent IDs");
    const auto& texture=Channel<MmsTextureV1>(api,snapshot.handle,object.object,MMS_CHANNEL_TEXTURES);
    Check(mesh.vertices.count==(pmx?5u:4u) && mesh.triangles.count==2,"original model topology counts");
    const auto* vertices=static_cast<const MmsVertexV1*>(mesh.vertices.data);
    const auto* triangles=static_cast<const MmsTriangleV1*>(mesh.triangles.data);
    const auto* weights=static_cast<const MmsWeightV1*>(binding.weights.data);
    Check(triangles[0].vertex[0]==0 && triangles[0].vertex[1]==1 && triangles[0].vertex[2]==2 && Same(triangles[0].material,material.id),"triangle indices and stable material association");
    Check(binding.bindVertices.count==mesh.vertices.count && binding.morphVertices.data==binding.bindVertices.data && binding.weights.count==mesh.vertices.count,"stage zero binding arrays correspond");
    const auto* mapping=static_cast<const uint32_t*>(binding.vertexBindings.data);
    Check(binding.vertexBindings.stride==4 && mapping[mesh.vertices.count-1]==mesh.vertices.count-1,"display vertex maps to binding index");
    MmsSpan bones{};api.readChannel(api.context,snapshot.handle,object.object,MMS_CHANNEL_BONES,&bones);
    const auto* bone=static_cast<const MmsBoneV1*>(bones.data);
    Check(Same(weights[0].bones[0],bone[0].id),"weights use bone IDs from the same scene");
    const auto definitionIds=Definitions(app,api,snapshot.handle,object.object,pmx);
    app->CurrentFrame()=17;auto current=query;current.flags=MMS_SCENE_CURRENT_TIME;current.time={};MmsSnapshotV1 currentSnapshot{};
    Check(api.acquire(api.context,&current,&currentSnapshot)==MMS_OK && app->CurrentFrame()==17,"current-time query works away from frame zero without seeking");
    api.release(api.context,currentSnapshot.handle);app->CurrentFrame()=0;
    if(pmx) {
        Check(Near(vertices[0].position[0],0) && Near(vertices[4].position[1],8) && Near(mesh.boundsMax[0],4),"PMX source positions and bounds");
        for(unsigned i=0;i<4;++i)Check(weights[i].type==i,"PMX weight type retained");
        Check(Near(weights[0].weights[0],1) && Empty(weights[0].bones[1]) && Near(weights[1].weights[1],.75f),"implicit BDEF weights and absent bones normalized");
        Check(Near(weights[4].weights[3],.4f) && Same(weights[4].bones[3],bone[3].id),"BDEF4 keeps all four bones and weights");
        Check(Near(weights[3].sdefCenter[0],1) && Near(weights[3].sdefR0[0],-3) && Near(weights[3].sdefR1[0],1),"SDEF exports weighted-pivot offsets");
        std::printf("UV base=%g,%g,%g,%g absent=%g SDEF=%g\n",vertices[0].additionalUv[0],vertices[0].additionalUv[1],vertices[0].additionalUv[2],vertices[0].additionalUv[3],vertices[0].additionalUv[4],weights[0].sdefCenter[0]);
        Check(Near(vertices[0].additionalUv[3],4) && vertices[0].additionalUv[4]==0 && weights[0].sdefCenter[0]==0,"unused UV and SDEF fields are zero");
        auto& source=model.pmxVertices[0];auto& sourceMaterial=static_cast<mdl::ModelMaterialRecord*>(model.materials)[0];
        const auto saved=source;const float savedDiffuse=sourceMaterial.diffuse[0];
        source.position[0]=99;source.uv[0]=99;source.additionalUvByComponent[0][0]=99;sourceMaterial.diffuse[0]=99;
        MmsSnapshotV1 morphed{};Check(api.acquire(api.context,&query,&morphed)==MMS_OK,"capture while working arrays contain morph output");
        const auto& restored=Channel<MmsMeshV1>(api,morphed.handle,object.object,MMS_CHANNEL_MESH);
        const auto& restoredMaterial=Channel<MmsMaterialV1>(api,morphed.handle,object.object,MMS_CHANNEL_MATERIALS);
        const auto& v=*static_cast<const MmsVertexV1*>(restored.vertices.data);
        Check(Near(v.position[0],0) && Near(v.uv[0],.25f) && Near(v.additionalUv[0],1) && Near(restoredMaterial.diffuse[0],.8f),"bind snapshot restores position, UV and material bases");
        Check(source.position[0]==99 && sourceMaterial.diffuse[0]==99,"snapshot leaves live morph state unchanged");
        source=saved;sourceMaterial.diffuse[0]=savedDiffuse;api.release(api.context,morphed.handle);
        model.pmxVertices[4].weightType=mdl::PmxWeightType::qdef;
        MmsSnapshotV1 qdef{};Check(api.acquire(api.context,&query,&qdef)==MMS_OK,"acquire a runtime QDEF record independently of file importer");
        const auto& qdefBinding=Channel<MmsBindingV1>(api,qdef.handle,object.object,MMS_CHANNEL_BINDING);
        const auto& qdefWeight=static_cast<const MmsWeightV1*>(qdefBinding.weights.data)[4];
        Check(qdefWeight.type==MMS_WEIGHT_QDEF && Near(qdefWeight.weights[3],.4f) && Same(qdefWeight.bones[3],bone[3].id),"QDEF ABI preserves all influences");
        // This direct fixture edit has no history transaction. The bind snapshot
        // and the affected mesh must change independently of the edit revision.
        MmsSpan changed{};
        Check(api.objects(api.context,qdef.handle,&changed)==MMS_OK && changed.count==2,
              "enumerate binding revision owners");
        const auto* rows=static_cast<const MmsObjectV1*>(changed.data);
        Check(qdef.structureRevision>snapshot.structureRevision &&
              Same(rows[0].object,object.object) && rows[0].meshRevision>object.meshRevision &&
              rows[0].structureRevision==object.structureRevision &&
              rows[0].materialRevision==object.materialRevision &&
              Same(rows[1].object,accessory.object) && rows[1].meshRevision==accessory.meshRevision,
              "QDEF changes the aggregate bind revision and only the model mesh revision");
        model.pmxVertices[4].weightType=mdl::PmxWeightType::bdef4;api.release(api.context,qdef.handle);
        // Exercise definition revisions only after the independent QDEF
        // comparison against the initial snapshot.
        if(!Empty(definitionIds.flip)) CheckMorph21Snapshot(api,object.object,model,snapshot);
    } else {
        Check(Near(vertices[0].position[0],-6) && Near(mesh.boundsMax[1],16) && Near(weights[0].weights[0],1),"PMD source positions and percentage weights");
        Check(triangles[1].vertex[0]==2 && triangles[1].vertex[1]==1 && triangles[1].vertex[2]==3,"PMD padded CPU indices decoded");
    }
    const auto& acsMesh=Channel<MmsMeshV1>(api,snapshot.handle,accessory.object,MMS_CHANNEL_MESH);
    const auto& acsBinding=Channel<MmsBindingV1>(api,snapshot.handle,accessory.object,MMS_CHANNEL_BINDING);
    Check(acsMesh.vertices.count==3 && acsMesh.triangles.count==1 && Near(acsMesh.boundsMax[0],1),"accessory original mesh and bounds");
    const auto& acsWeight=*static_cast<const MmsWeightV1*>(acsBinding.weights.data);
    Check(acsWeight.type==MMS_WEIGHT_NONE && Empty(acsWeight.bones[0]) && acsWeight.weights[0]==0,"accessory does not invent a skinning bone");
    Check(Same(static_cast<const MmsTriangleV1*>(acsMesh.triangles.data)->material,acsMaterial.id),"accessory face attributes resolve to material IDs");
#if !MMD_ORIGINAL_PROFILE
    if (hasTextureFixture) CheckToonEdits(*app, api, object.object);
#endif
    MmsSnapshotV1 settled{};Check(api.acquire(api.context,&query,&settled)==MMS_OK,"publish restored binding");
    query.channels=MMS_CHANNEL_BONES;MmsSnapshotV1 minimal{};
    Check(api.acquire(api.context,&query,&minimal)==MMS_OK && minimal.sceneRevision==settled.sceneRevision &&
          minimal.structureRevision==settled.structureRevision,"channel selection preserves edit and bind revisions");
    api.release(api.context,settled.handle);
    api.release(api.context,minimal.handle);query.channels=511;
    const auto oldCount=model.indexCount;model.indexCount=1;
    query.objects={&accessory.object,1,sizeof(MmsObjectRef),1};MmsSnapshotV1 filtered{};
    Check(api.acquire(api.context,&query,&filtered)==MMS_OK,"object filter avoids unrelated unavailable geometry");
    api.objects(api.context,filtered.handle,&objects);Check(objects.count==1 && Same(static_cast<const MmsObjectV1*>(objects.data)->object,accessory.object),"filtered geometry has only the requested object");
    api.release(api.context,filtered.handle);query.objects={};MmsSnapshotV1 rejected{};rejected.handle=12345;
    Check(api.acquire(api.context,&query,&rejected)==MMS_E_FAILED && rejected.handle==12345,"invalid topology cannot publish a partial snapshot");
    model.indexCount=oldCount;
    if(pmx) {
        const auto type=model.morphs[0].type;model.morphs[0].type=11;
        Check(api.acquire(api.context,&query,&rejected)==MMS_E_UNSUPPORTED && rejected.handle==12345,"unsupported morph kinds cannot masquerade as empty data");
        model.morphs[0].type=type;
        const auto index=model.jointTable[0].rigidB;model.jointTable[0].rigidB=-1;
        Check(api.acquire(api.context,&query,&rejected)==MMS_E_NOT_READY && rejected.handle==12345,"unresolved joint cannot publish dangling body references");
        model.jointTable[0].rigidB=index;
    }
    const auto project=std::filesystem::absolute(L"geometry-identity.pmm");
    Check(SaveSceneCopy(app,project.c_str()),"save geometry element identities in real PMM");
    ResetAppState(app);wcscpy_s(app->state.envFileName,project.c_str());LoadSceneFile();
    MmsSnapshotV1 reopened{};Check(api.acquire(api.context,&query,&reopened)==MMS_OK,"reopen geometry scene");
    api.objects(api.context,reopened.handle,&objects);Check(objects.count==2,"reopened objects");
    const auto restored=static_cast<const MmsObjectV1*>(objects.data)[0];
    const auto restoredAcs=static_cast<const MmsObjectV1*>(objects.data)[1];
    const auto restoredDefinitions=Definitions(app,api,reopened.handle,restored.object,pmx);
    if(!Empty(definitionIds.flip)) {
        Check(Same(definitionIds.flip,restoredDefinitions.flip) && Same(definitionIds.impulse,restoredDefinitions.impulse),
              "PMX 2.1 definition IDs survive PMM reopen");
        CheckMorph21Values(api,snapshot.handle,object.object);
        std::puts("PASS PMX 2.1 old lease and reopened definitions");
    }
    Check(Same(definitionIds.morph,restoredDefinitions.morph) && Same(definitionIds.rigid,restoredDefinitions.rigid) && Same(definitionIds.shape,restoredDefinitions.shape) && Same(definitionIds.joint,restoredDefinitions.joint),"morph and physics definition IDs survive PMM reopen");
    const auto& newMesh=Channel<MmsMeshV1>(api,reopened.handle,restored.object,MMS_CHANNEL_MESH);
    const auto& newMaterial=Channel<MmsMaterialV1>(api,reopened.handle,restored.object,MMS_CHANNEL_MATERIALS);
    const auto& newTexture=Channel<MmsTextureV1>(api,reopened.handle,restored.object,MMS_CHANNEL_TEXTURES);
    Check(Same(vertices[0].sourceVertex,static_cast<const MmsVertexV1*>(newMesh.vertices.data)->sourceVertex) && Same(material.id,newMaterial.id) && Same(texture.id,newTexture.id),"vertex, material and texture IDs survive PMM reopen");
    const auto& newAcs=Channel<MmsMeshV1>(api,reopened.handle,restoredAcs.object,MMS_CHANNEL_MESH);
    Check(Same(static_cast<const MmsVertexV1*>(acsMesh.vertices.data)->sourceVertex,static_cast<const MmsVertexV1*>(newAcs.vertices.data)->sourceVertex),"accessory vertex ID survives PMM reopen");
    Check(mesh.vertices.count==(pmx?5u:4u) && Same(triangles[0].material,material.id) && !String(texture.path).empty(),"nested old lease arrays and strings survive scene teardown");
    pmm_extension::Document identity;SaveSceneIdentity(*app,identity);
    auto corrupt=identity;Check(!corrupt.records.empty(),"identity extension available");corrupt.records[0].value.push_back(0xff);
    LoadSceneIdentity(*app,corrupt);auto retained=corrupt;SaveSceneIdentity(*app,retained);
    Check(retained.records[0].value==corrupt.records[0].value,"malformed identity payload retained without rewriting");
    MmsSnapshotV1 afterBad{};Check(api.acquire(api.context,&query,&afterBad)==MMS_OK,"malformed identity does not disable valid snapshots");
    api.objects(api.context,afterBad.handle,&objects);
    Check(Same(static_cast<const MmsObjectV1*>(objects.data)->object,restored.object),"invalid extension does not partially replace identities");
    api.release(api.context,afterBad.handle);api.release(api.context,reopened.handle);api.release(api.context,snapshot.handle);
    ResetAppState(app);std::puts("Production bind geometry and persistence checks passed");
}
}
