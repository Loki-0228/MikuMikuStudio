#include "../src/render/viewport_model_pose.hpp"
#include <cstdio>
#include <memory>

int ViewportModelPoseChecks() {
    using namespace mikumikustudio;
    int failures = 0;
    const auto expect = [&](bool ok, const char* message) {
        if (!ok) {
            std::fprintf(stderr, "FAIL viewport pose %s\n", message);
            ++failures;
        }
    };
    ViewportModelPose frozen, next;
    const float* matrix = nullptr;
    float weight = 0.f;
    constexpr wchar_t original[] = L"\u9aa8\u683c-long-PMX-caption-beyond-20-bytes";
    {
        auto model = std::make_unique<mdl::ModelRecord>();
        std::array<mdl::BoneRecord, 2> bones{};
        std::array<mdl::MorphRecord, 2> morphs{};
        model->boneTable = bones.data();
        model->boneCount = static_cast<std::uint32_t>(bones.size());
        model->morphs = morphs.data();
        model->morphCount = static_cast<std::uint32_t>(morphs.size());
        std::wstring caption = original;
        wchar_t shared[] = L"shared", mood[] = L"mood";
        bones[0].jpText = caption.data();
        bones[0].enText = shared;
        std::memcpy(bones[0].name, "mirror", 6);
        bones[0].matInit[12] = -11.f;
        std::memcpy(bones[1].name, "shared", 6);
        std::memcpy(bones[1].nameEn, "abcdefghijklmnopqrst", sizeof(bones[1].nameEn));
        morphs[0].jpText = mood;
        morphs[0].enText = shared;
        morphs[0].value = .75f;
        std::memcpy(morphs[1].name, "\x83\x65\x83\x58\x83\x67", 6); // CP932
        std::memcpy(morphs[1].nameEn, "mood", 4);
        morphs[1].value = .25f;
        {
            display_preview::State preview;
            preview.model = model.get();
            preview.bones.resize(bones.size());
            auto& posed = preview.bones[0];
            posed.position[0] = 2.f;
            posed.position[1] = 3.f;
            posed.position[2] = -1.f;
            posed.matInit[1] = 2.f;
            posed.matInit[4] = -3.f;
            posed.matInit[10] = 4.f;
            posed.matInit[12] = 10.f;
            posed.matInit[13] = 20.f;
            posed.matInit[14] = 30.f;
            posed.matInit[15] = 1.f;
            struct RestorePreview {
                const display_preview::State* previous = display_preview::drawing;
                ~RestorePreview() { display_preview::drawing = previous; }
            } restore;
            display_preview::drawing = &preview;
            frozen.Capture(*model);
            next.Capture(*model);
            posed.matInit[12] = -100.f;
            preview.bones.pop_back();
            bool rejected = false;
            try { next.Capture(*model); }
            catch (const std::runtime_error&) { rejected = true; }
            expect(rejected, "reject mismatched preview palette");
        }
        caption[0] = L'X';
        bones[1].nameEn[19] = 'Y';
        morphs[0].value = .5f;
        next.Capture(*model);
        expect(!next.Find(original, matrix, weight) && next.Find(caption, matrix, weight) &&
               matrix && matrix[12] == -11.f, "in-place PMX rename and restored live transform");
        expect(!next.Find(L"abcdefghijklmnopqrst", matrix, weight) &&
               next.Find(L"abcdefghijklmnopqrsY", matrix, weight) && matrix == next.Matrix(1),
               "in-place rename at end of full legacy field");
        expect(next.Find(L"mood", matrix, weight) && !matrix && weight == .5f,
               "unchanged names and changed first morph");
        bones[0].jpText = bones[0].enText = nullptr;
        model->boneCount = 1;
        model->morphCount = 0;
        next.Capture(*model);
        expect(next.Find(L"mirror", matrix, weight) && !next.Find(caption, matrix, weight) &&
               !next.Matrix(1) && !next.Find(L"mood", matrix, weight), "legacy fallback and shorter tables");
    }
    // The original tables, preview and PMX backing strings are gone.
    const auto* first = frozen.Matrix(0);
    expect(first && first[1] == 2.f && first[4] == -3.f && first[10] == 4.f &&
           first[12] == 1.f && first[13] == 24.f && first[14] == 26.f && first[15] == 1.f,
           "row-major translated preview transform");
    expect(frozen.Find(original, matrix, weight) && matrix == first &&
           !frozen.Find(L"mirror", matrix, weight), "long source name overrides PMX mirror");
    expect(frozen.Find(L"shared", matrix, weight) && matrix == first,
           "earlier English bone before native bone and morph");
    expect(frozen.Find(L"abcdefghijklmnopqrst", matrix, weight) && matrix == frozen.Matrix(1),
           "bounded legacy bone name");
    expect(frozen.Find(L"mood", matrix, weight) && !matrix && weight == .75f,
           "first duplicate morph retained");
    expect(frozen.Find(L"\u30c6\u30b9\u30c8", matrix, weight) && !matrix && weight == .25f,
           "CP932 morph retained");
    expect(!frozen.Matrix(2) && !frozen.Find(L"Shared", matrix, weight) &&
           !frozen.Find(L"", matrix, weight), "missing index and exact name");
    return failures;
}

#include "../src/render/viewport_geometry_frame.hpp"
#include <new>

int ViewportObjectFrameChecks() {
    using namespace mikumikustudio;
    int failures = 0;
    const auto expect = [&](bool ok, const char* message) {
        if (!ok) {
            std::fprintf(stderr, "FAIL viewport frame %s\n", message);
            ++failures;
        }
    };
    constexpr wchar_t project[] = L"D:\\scene\\\u6d4b\u8bd5.pmm";
    constexpr wchar_t source[] = L"D:\\scene\\long-model-path.pmx";
    constexpr wchar_t prop[] = L"hat.x";
    std::array<std::shared_ptr<const ViewportObjectFrame>, 4> readers;
    std::uint64_t generation = 0, revision = 0;
    ViewportObjectFrames store;
    {
        auto app = std::make_unique<MMDApp>();
        ::new (&app->state) MMDAppState{};
        wcscpy_s(app->state.envFileName, project);
        app->AdvanceSceneGeneration();
        app->SceneModified() = 1;
        app->SceneModified() = 1;
        generation = app->SceneGeneration();
        revision = app->SceneRevision();
        app->SceneLight() = {};
        app->SceneLight().Direction.y = -1.f;
        app->SceneLight().Diffuse.r = .75f;

        auto model = std::make_unique<mdl::ModelRecord>();
        wcscpy_s(model->path, source);
        model->materialCount = 2;
        text_encoding::SetMaterialNames(*model, {{L"First", L"A"}, {L"", L"English fallback"}});
        mdl::BoneRecord bone{};
        bone.matInit[0] = bone.matInit[5] = bone.matInit[10] = bone.matInit[15] = 1.f;
        bone.matInit[12] = 10.f;
        bone.position[0] = 2.f;
        model->boneTable = &bone;
        model->boneCount = model->loadComplete = model->comboSelIndex = 1;
        app->ModelSlot(7) = reinterpret_cast<unsigned char*>(model.get());
        app->state.accessoryRenderSplitOrder = 1;
        mdl::AccessoryRecord hat{}, hidden{};
        wcscpy_s(hat.sourcePath, prop);
        hat.visible = 1;
        hat.parentModel = 7;
        hat.parentBone = 0;
        hat.position[0] = 1.f;
        hat.rotation[1] = .125f;
        hat.scale = .25f;
        hat.opacity = .5f;
        hidden.parentModel = hidden.parentBone = -1;
        hidden.order = 1;
        app->AccessorySlot(2) = &hat;
        app->AccessorySlot(19) = &hidden;
        app->PlaybackActive() = 1;
        app->PlaybackCursorSeconds() = 12.75 / 30;
        app->PlaybackPhysicsClock().step = 26;
        const auto firstTime = ViewportFrameTime::Sample(*app);
        auto change = firstTime;
        change.seconds = 12.25 / 30;
        expect(!change.ContinuousDeformation(firstTime) && change.ResetsPhysics(firstTime),
               "backwards within one authored frame invalidates GPU history");
        change = firstTime;
        change.resetPending = true;
        expect(!change.ContinuousDeformation(firstTime), "pending reset breaks time continuity");
        change = firstTime;
        ++change.reset;
        expect(!change.ContinuousDeformation(firstTime), "completed reset breaks time continuity");
        change = firstTime;
        change.frame = INT32_MIN;
        change.seconds = double(INT32_MIN) / 30;
        expect(!firstTime.ContinuousDeformation(change), "large frame deltas never overflow");
        double output = -1.25 / 30;
        const auto preroll = ViewportFrameTime::Sample(*app, &output);
        expect(preroll.frame == -2 && preroll.seconds == output,
               "video time overrides the editing playhead and floors negative fractions");
        bool rejected = false;
        output = (std::numeric_limits<double>::infinity)();
        try { (void)ViewportFrameTime::Sample(*app, &output); }
        catch (const std::runtime_error&) { rejected = true; }
        expect(rejected, "invalid frame rejected before publishing objects");
        readers.fill(store.Capture(*app, firstTime));
        if (!readers.front()) return 1;
        text_encoding::SetMaterialNames(*model, {{L"Changed", L"B"}, {L"Second", L""}});
        expect(app->SceneGeneration() == generation && app->SceneRevision() == revision,
               "capture preserves project identity and revision");

        wcscpy_s(app->state.envFileName, L"next.pmm");
        wcscpy_s(model->path, L"new.pmx");
        wcscpy_s(hat.sourcePath, L"new.x");
        bone.position[0] = 6.f;
        hat.position[0] = -2.f;
        hat.rotation[1] = hat.opacity = 0.f;
        app->AccessorySlot(19) = nullptr;
        app->SceneLight().Diffuse.r = .125f;
        app->AdvanceSceneGeneration();
        app->SceneModified() = 1;
        app->PlaybackCursorSeconds() = 12.25 / 30;
        const auto reversed = ViewportFrameTime::Sample(*app);
        expect(!reversed.ContinuousDeformation(readers[0]->time), "new scene breaks deformation history");
        auto next = store.Capture(*app, reversed);
        if (!next) return 1;
        text_encoding::ForgetMaterialNames(*model);
        expect(std::wstring_view(next->MaterialIdentity(false, 7, 0).materialName) == L"Changed",
               "same-address material rename publishes a new table");
        const auto* pose = next->Model(7);
        const auto* placed = next->Accessory(2);
        expect(next != readers.front() && next->projectPath == L"next.pmm" &&
               next->time.scene == app->SceneGeneration() && next->time.revision == app->SceneRevision() &&
               next->light.Diffuse.r == .125f && next->objects.size() == 2 && !next->Accessory(19) &&
               pose && pose->Matrix(0) && pose->Matrix(0)[12] == 16.f && placed && placed->world[12] == 14.f,
               "second publication reflects edits without replacing leased frame");
        store.Reset();
        expect(next->projectPath == L"next.pmm" && next->objects.size() == 2 &&
               next->objects[1].sourcePath && std::wstring_view(next->objects[1].sourcePath) == L"new.x",
               "reset keeps second lease readable");
    }
    const std::weak_ptr<const ViewportObjectFrame> lifetime = readers.front();
    {
        // Opaque identities only. Hardware recording is covered by --layers-hardware.
        std::uint64_t tokens[5]{};
        const auto resource = [&](unsigned i) { return reinterpret_cast<ID3D12Resource*>(&tokens[i]); };
        const dx12_detail::ViewportMeshSource mesh{7, 9, generation, revision, 4, 5, 6, 3, 1,
            {21, 2, 6}, resource(0), resource(1), 6};
        const auto rejected = [](auto&& call) {
            try { call(); } catch (const std::runtime_error&) { return true; }
            return false;
        };
        dx12_detail::ViewportMeshLease lease(mesh, readers[0]);
        const auto stale = [&](auto change) {
            auto candidate = mesh;
            change(candidate);
            return rejected([&] { lease.Read(candidate); });
        };
        expect(stale([](auto& m) { ++m.device; }) && stale([](auto& m) { ++m.serial; }) &&
               stale([](auto& m) { ++m.slot; }) && stale([](auto& m) { ++m.scene; }) &&
               stale([](auto& m) { ++m.revision; }) && stale([](auto& m) { ++m.geometry; }) &&
               stale([](auto& m) { ++m.topology; }) && stale([](auto& m) { ++m.textures; }) &&
               stale([](auto& m) { ++m.allocation; }) && stale([](auto& m) { ++m.ticket.fence; }) &&
               stale([](auto& m) { ++m.ticket.slot; }) && stale([](auto& m) { ++m.ticket.count; }) &&
               stale([](auto& m) { m.vertices = nullptr; }) && stale([](auto& m) { m.authoredIndices = nullptr; }) &&
               stale([](auto& m) { ++m.count; }), "reject stale slots, project, ticket and resource revisions");
        auto invalid = mesh;
        invalid.ticket.fence = UINT64_MAX;
        expect(!invalid.Valid(), "device removal is not a ready fence");
        invalid = mesh;
        invalid.count = UINT32_MAX / 4 + 1;
        expect(!invalid.Valid(), "index bytes must fit a D3D12 index view");
        invalid = mesh;
        ++invalid.scene;
        expect(rejected([&] { dx12_detail::ViewportMeshLease different(invalid, readers[0]); }),
               "do not combine geometry and poses from different projects");

        dx12_detail::ViewportDrawTable scratch;
        scratch.Prepare(1);
        scratch.materials.push_back({0, 6});
        scratch.styles.push_back({});
        scratch.shadows.push_back({});
        scratch.identities.push_back(lease.Objects()->MaterialIdentity(false, 7, 0));
        const auto* original = scratch.materials.data();
        {
            const dx12_detail::ViewportDrawFrame first(scratch, resource(2));
            scratch.Prepare(0);
            const dx12_detail::ViewportDrawFrame second(scratch, resource(3));
            MmsDx12ViewportFrameV1 a{}, b{};
            a.deviceGeneration = b.deviceGeneration = mesh.device;
            a.slot = b.slot = mesh.slot;
            second.Describe(b, lease.Read(mesh), resource(3));
            first.Describe(a, lease.Read(mesh), resource(2));
            expect(a.vertices == b.vertices && a.vertexCount == 6 && a.indices != b.indices &&
                   a.indices != mesh.authoredIndices && a.materials == original && a.materialCount == 1 &&
                   b.materialCount == 0 && std::wstring_view(a.materialIdentities[0].materialName) == L"First" &&
                   first.Table().Styles().count == 1 && first.Table().Shadows().count == 1,
                   "cameras keep independent index and material tables over one vertex stream");
            expect(rejected([&] { first.Describe(a, mesh, resource(4)); }) && a.indices == resource(2),
                   "do not publish replaced camera indices");
        }
        expect(scratch.materials.data() == original, "recycle material storage after the last draw");
    }
    for (auto& frame : readers) {
        const auto material = frame->MaterialIdentity(false, 7, 0);
        expect(frame->drawCounts[0] == 2 && frame->assignmentCounts[0] == 2 &&
               material.modelSlot == 7 && material.materialIndex == 0 &&
               std::wstring_view(material.modelPath) == source && std::wstring_view(material.materialName) == L"First" &&
               std::wstring_view(frame->MaterialIdentity(false, 7, 1).materialName) == L"English fallback" &&
               !*frame->MaterialIdentity(false, 7, 2).materialName,
               "draw identity, fallback and old material names survive model disposal");
        MmsDx12ViewportFrameV1 view{};
        frame->Describe(view);
        expect(view.timelineFrame == 12 && view.timelineSeconds == 12.75 / 30 && frame->time.physicsStep == 26,
               "leased views preserve fractional display time and the shared simulation step");
        expect(frame->time.scene == generation && frame->time.revision == revision && frame->projectPath == project &&
               frame->light.Direction.y == -1.f && frame->light.Diffuse.r == .75f,
               "original project and light survive source release");
        expect(!frame->Model(0) && !frame->Accessory(0), "sparse slots remain empty");
        const auto* pose = frame->Model(7);
        const auto* hat = frame->Accessory(2);
        expect(pose && pose->Matrix(0) && pose->Matrix(0)[12] == 12.f &&
               hat && hat->position[0] == 1.f && hat->rotation[1] == .125f && hat->scale == .25f &&
               hat->opacity == .5f && hat->world[5] == 2.5f && hat->world[12] == 13.f,
               "pose and parented accessory remain synchronized");
        const auto& objects = frame->objects;
        expect(objects.size() == 3 && objects[0].kind == MMS_DX12_OBJECT_MODEL && objects[0].slot == 7 &&
               objects[0].order == 2 && objects[0].sourcePath && std::wstring_view(objects[0].sourcePath) == source &&
               objects[0].flags == MMS_DX12_OBJECT_VISIBLE && objects[1].kind == MMS_DX12_OBJECT_ACCESSORY &&
               objects[1].slot == 2 && objects[1].sourcePath && std::wstring_view(objects[1].sourcePath) == prop &&
               objects[1].order == 1 && objects[1].parentModel == 7 && objects[1].parentBone == 0 &&
               objects[1].flags == MMS_DX12_OBJECT_VISIBLE && objects[2].slot == 19 &&
               objects[2].order == 3 && !objects[2].flags, "owned paths, placement, order and visibility");
        frame.reset();
    }
    expect(lifetime.expired(), "storage released at last reader");
    return failures;
}
