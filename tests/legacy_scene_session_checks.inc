// Included after the scene fixtures; compiled against the actual reference SDK.
// Synthetic layouts do not require a native Facade client. Keep their capture
// explicit instead of weakening production service requirements.
LegacySceneSession::Capture SyntheticSessionCapture(MMDApp& app, LegacyMmdLayout layout = {}) {
    return [&app, layout] {
        LegacyMemoryCapacities caps;
        for (unsigned slot = 0; slot < kModelSlotCount; ++slot) {
            if (const auto* model = mdl::Mdl(app.ModelSlot(slot)))
                caps.models[slot] = {mdl::BoneKeyCapacity(*model), mdl::MorphKeyCapacity(*model),
                    mdl::KeyPoolCapacity(model->displayKeys), mdl::BoneKeyPoolIdentity(model->boneKeys),
                    mdl::MorphKeyPoolIdentity(model->morphKeys)};
            caps.accessories[slot] = mdl::KeyPoolCapacity(app.AccessoryKeyTracks()[slot]);
        }
        caps.camera = mdl::KeyPoolCapacity(app.CameraKeys());
        caps.light = mdl::KeyPoolCapacity(static_cast<mdl::LightKey*>(app.state.lightKeyTrack));
        caps.lightIdentity = mdl::KeyPoolIdentity(app.LightKeys());
        caps.shadow = mdl::KeyPoolCapacity(static_cast<mdl::SelfShadowKey*>(app.state.selfShadowKeyTrack));
        caps.gravity = mdl::KeyPoolCapacity(static_cast<mdl::GravityKey*>(app.state.gravityKeyTrack));
        const auto revision = app.SceneRevision();
        return std::make_unique<LegacySceneMemory>(app.state, legacy_test::ModelMarks{app.state, revision, SceneObjectIdentity}.Bind(caps),
            app.SceneGeneration(), revision, true, &app.SceneLight(), true, nullptr, layout);
    };
}

void SessionKeyboardInput() {
    Scene f;
    f.binding.reset();
    auto& app = *f.app;
    // Use the ordinary journal without loading plugins from the developer's installation.
    const auto empty = std::filesystem::temp_directory_path() /
        (L"mms-camera-input-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64())) / L"PLUGINS";
    Check(!std::filesystem::exists(empty), "unexpected keyboard test package directory");
    struct Runtime {
        MMDApp* previous = g_Block;
        HWND window = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 16, 16, nullptr, nullptr, nullptr, nullptr);
        std::wstring pluginsPath;
        ~Runtime() {
            plugins::Shutdown();
            g_Block = previous;
            if (window) DestroyWindow(window);
            SetEnvironmentVariableW(L"MMS_PLUGIN_TEST_DIR", pluginsPath.empty() ? nullptr : pluginsPath.c_str());
        }
    } runtime;
    const auto size = GetEnvironmentVariableW(L"MMS_PLUGIN_TEST_DIR", nullptr, 0);
    if (size) {
        runtime.pluginsPath.resize(size);
        runtime.pluginsPath.resize(GetEnvironmentVariableW(L"MMS_PLUGIN_TEST_DIR", runtime.pluginsPath.data(), size));
    }
    Check(runtime.window && SetEnvironmentVariableW(L"MMS_PLUGIN_TEST_DIR", empty.c_str()), "isolate keyboard host");
    app.MainWindow() = runtime.window;
    g_Block = &app;
    plugins::Initialize(&app);
    auto* history = NativeHistory(&app);
    using Mode = SharedHistory::RecordingMode;
    Check(history && !BoundNativePoseHistory(&app) && history->Configure(Mode::AllOperations, 8, 1 << 20) == MMS_OK,
          "ordinary camera input journal");
    auto capture = SyntheticSessionCapture(app);
    unsigned captures = 0;
    LegacySceneSession session(app, *history, LegacySceneSession::Scope::Ordinary, [&] { ++captures; return capture(); });
    Check(session.Begin() == MMS_OK, "camera constructor begin");
    auto owner = session.Acquire();
    auto* cached = static_cast<Reference*>(owner.get());
    Check(cached && session.End().result == MMS_OK && captures == 1, "constructor caches one scene root");

    app.CurrentFrame() = 17;
    app.CameraPositionZ() = 11;
    std::array<unsigned char, 4 * sizeof(mdl::CameraKey)> keys{};
    std::memcpy(keys.data(), app.CameraKeys(), keys.size());
    auto input = [&](bool allow = true) {
        Check(session.Begin() == MMS_OK, "keyboard callback begin");
        session.PrepareKeyboardInput(allow);
        Check(cached->camera_pos.z == app.CameraPositionZ(), "keyboard borrows current position at the cached address");
        cached->camera_pos.z += 4;
    };
    auto rejected = [&](LegacySceneSession::Result outcome, MmsResult expected) {
        Check(outcome.result == expected && !outcome.committed && app.CameraPositionZ() == 11 &&
              !history->UndoCount() && cached->camera_pos.z == 3 && captures == 1,
              "rejected input restores cached bytes without capture, writeback or history");
    };
    input(false);
    rejected(session.End(), MMS_OK);
    input();
    const auto width = cached->output_width;
    cached->output_width ^= 1;
    rejected(session.End(), MMS_E_UNSUPPORTED);
    Check(cached->output_width == width, "old camera distance offset must not overwrite output width");
    input();
    ++app.CurrentFrame();
    rejected(session.End(), MMS_E_STALE);
    --app.CurrentFrame();
    input();
    Check(session.Begin() == MMS_OK && session.End(false).result == MMS_E_FAILED, "cancel nested input");
    rejected(session.End(), MMS_E_FAILED);
    input();
    rejected(session.End(false), MMS_E_FAILED);
    input();
    failAfter = 0;
    const auto failed = session.End();
    failAfter = -1;
    rejected(failed, MMS_E_MEMORY);

    input();
    Check(session.Acquire().get() == cached && cached->camera_pos.z == 11 && captures == 2,
          "fresh getter replaces keyboard projection with a read-only scene");
    cached->camera_pos.z = 80;
    Check(!session.End().committed && app.CameraPositionZ() == 11 && !history->UndoCount(), "getter write stays private");
    input();
    Check(session.End().committed && app.CameraPositionZ() == 15 && history->UndoCount() == 1, "keyboard move");
    input();
    Check(session.End().committed && app.CameraPositionZ() == 19 && history->UndoCount() == 2 && captures == 2,
          "next movement starts at the published position without recapturing geometry");
    Check(history->History(false) == MMS_OK && app.CameraPositionZ() == 15, "ordinary keyboard undo");
    input(false);
    Check(!session.End().committed && history->RedoCount() == 1 && history->History(true) == MMS_OK &&
          app.CameraPositionZ() == 19, "HC_NOREMOVE preserves redo");
    Check(history->Reset() == MMS_OK && history->SetMode(Mode::ExplicitOnly) == MMS_OK, "disable recording adjustments");
    input();
    Check(session.End().committed && app.CameraPositionZ() == 23 && !history->UndoCount() && captures == 2 &&
          app.CurrentFrame() == 17 && mdl::KeyPoolCapacity(app.CameraKeys()) == 4 &&
          !std::memcmp(keys.data(), app.CameraKeys(), keys.size()), "keyboard respects recording preference and leaves keys intact");
    using Action = LegacySceneSession::MouseAction;
    const auto sample = [&](Action action) {
        Check(session.Begin() == MMS_OK && session.PrepareMouseInput(action), "prepare camera mouse input");
    };
    const auto press = [&] {
        sample(Action::Press);
        Check(session.End().result == MMS_OK && session.CameraDragCurrent(), "start mouse gesture");
    };
    const auto distance = cached->camera_distance;
    const auto baselineWidth = cached->output_width;
    Check(history->SetMode(Mode::AllOperations) == MMS_OK, "record camera drags");
    app.CameraDistance() = -31;
    Check(!session.CameraDragCurrent() && session.Begin() == MMS_OK &&
          !session.PrepareMouseInput(Action::Press, false) && !cached->camera_mode,
          "a rejected press cannot arm camera controls via a cached pointer");
    session.End(false);
    Check(cached->camera_mode && !session.CameraDragCurrent(), "restore camera mode after a rejected press");
    press();
    sample(Action::Move);
    Check(cached->camera_distance == -31 && cached->output_width == baselineWidth, "reference distance projection");
    cached->camera_distance = -15;
    cached->output_width ^= 1;
    Check(session.End().result == MMS_E_UNSUPPORTED && !session.CameraDragCurrent() &&
        app.CameraDistance() == -31 && cached->output_width == baselineWidth, "reject mixed output width");
    const auto preview = [&] {
        press();
        sample(Action::Move);
        cached->camera_distance = 0;
        cached->camera_pos.z = -8;
        const auto moved = session.End();
        Check(!moved.result && !moved.committed && session.CameraDragCurrent() && !history->UndoCount() &&
              app.CameraPositionZ() == -8 && app.CameraDistance() == 0 && cached->output_width == baselineWidth,
              "preview does not append history or leave the distance in the output width");
    };
    preview();
    sample(Action::Release);
    failAfter = 0;
    const auto aborted = session.End();
    failAfter = -1;
    Check(aborted.result == MMS_E_MEMORY && !history->UndoCount() && app.CameraPositionZ() == 23 &&
          app.CameraDistance() == -31 && !session.CameraDragCurrent(), "failed release restores the initial pose");
    preview();
    sample(Action::Move);
    cached->camera_pos.z = std::numeric_limits<float>::infinity();
    Check(session.End().result != MMS_OK && !session.CameraDragCurrent() &&
          app.CameraPositionZ() == 23 && app.CameraDistance() == -31, "nonfinite second sample cancels the drag");
    preview();
    app.CameraPositionZ() = 101;
    ++app.CurrentFrame();
    session.CancelCameraDrag();
    Check(app.CameraPositionZ() == 101 && !history->UndoCount(), "cancellation cannot overwrite another frame");
    --app.CurrentFrame();
    app.CameraPositionZ() = 23; app.CameraDistance() = -31;
    press();
    sample(Action::Move);
    cached->camera_distance = -9;
    Check(session.End().result == MMS_OK && app.CameraDistance() == -9, "preview reference distance");
    sample(Action::Release);
    Check(session.End().committed && history->UndoCount() == 1 && captures == 2 &&
          cached->output_width == baselineWidth && cached->camera_distance == distance &&
          !std::memcmp(keys.data(), app.CameraKeys(), keys.size()), "one reference-layout drag preserves keys and cached fields");
    Check(session.Retire(), "retire ordinary camera session");
    Check(history->History(false) == MMS_OK && app.CameraDistance() == -31 &&
          history->History(true) == MMS_OK && app.CameraDistance() == -9, "drag replays after session retirement");
    Check(history->Reset() == MMS_OK, "clear recorded camera gesture");

    const LegacyMmdLayout v926{LegacyMmdVersion::V926};
    app.RenderWidth() = 1600;
    app.CameraDistance() = -31;
    app.CameraFov() = 45;
    app.CameraKeys()[0].parentModel = -1;
    app.CameraKeys()[0].fov = 45;
    LegacySceneSession oldSession(app, *history, LegacySceneSession::Scope::Ordinary, SyntheticSessionCapture(app, v926));
    Check(oldSession.Begin() == MMS_OK, "9.26 constructor");
    auto oldStorage = oldSession.Acquire();
    auto* oldRoot = static_cast<unsigned char*>(oldStorage.get());
    Check(oldRoot && !oldSession.End().result, "9.26 getter");
    const auto oldPose = [&] {
        float value;
        std::memcpy(&value, oldRoot + 0xA18F8, sizeof(value));
        return value;
    };
    int output = 0;
    std::memcpy(&output, oldRoot + 0xA18F0, sizeof(output));
    Check(output == 1600 && oldPose() == -31, "9.26 dimensions and distance are visible before any input");
    Check(oldSession.Begin(SharedHistory::NativeIntent::ExplicitCommit) == MMS_OK &&
          oldSession.Acquire().get() == oldRoot, "command uses the same 9.26 root");
    const float requested = -37;
    std::memcpy(oldRoot + 0xA18F8, &requested, sizeof(requested));
    const auto command = oldSession.End();
    if (!command.committed) std::cerr << "9.26 camera command result " << command.result << '\n';
    Check(command.committed && app.CameraDistance() == requested && app.RenderWidth() == 1600,
          "command and input use the same 9.26 distance");
    Check(oldSession.Begin() == MMS_OK && oldSession.PrepareMouseInput(Action::Press) && !oldSession.End().result &&
          oldSession.Begin() == MMS_OK && oldSession.PrepareMouseInput(Action::Move) && oldPose() == requested,
          "9.26 input reads the latest command");
    oldRoot[0xA18F0] ^= 1;
    std::memset(oldRoot + 0xA18F8, 0, sizeof(float));
    Check(oldSession.End().result == MMS_E_UNSUPPORTED && app.CameraDistance() == requested &&
          app.RenderWidth() == 1600 && history->UndoCount() == 1, "9.26 rejects mixed width and distance");
    Check(oldSession.Begin() == MMS_OK && oldSession.PrepareMouseInput(Action::Press) &&
          oldSession.Acquire().get() == oldRoot && !oldSession.End().result &&
          oldSession.Begin() == MMS_OK && oldSession.PrepareMouseInput(Action::Move), "two mouse observers");
    std::memset(oldRoot + 0xA18F8, 0, sizeof(float));
    Check(oldSession.Acquire().get() == oldRoot && oldPose() == 0 && oldSession.Acquire().get() == oldRoot &&
          !oldSession.End().result && app.CameraDistance() == 0 && oldSession.CameraDragCurrent(),
          "a later observer reading the getter keeps the earlier observer's edit");
    oldSession.CancelCameraDrag();
    Check(app.CameraDistance() == requested && history->UndoCount() == 1, "cancel shared preview");
    Check(oldSession.Retire() && history->History(false) == MMS_OK && app.CameraDistance() == -31 &&
          !history->Reset(), "9.26 command history remains independent of layout lifetime");

    // Exercise both the active key and the last byte of a large unused pool.
    // Report input latency without imposing a hardware-dependent threshold.
    constexpr size_t capacity = 262144;
    mdl::KeyPoolDestroy(app.CameraKeys());
    app.CameraKeys() = mdl::KeyPoolCreate<mdl::CameraKey>(capacity);
    LegacySceneSession large(app, *history, LegacySceneSession::Scope::Ordinary, SyntheticSessionCapture(app));
    Check(large.Begin() == MMS_OK, "large camera getter");
    auto storage = large.Acquire();
    auto* root = static_cast<Reference*>(storage.get());
    Check(root && !large.End().result, "large camera projection");
    const auto begin = [&](Action action) {
        Check(large.Begin() == MMS_OK && large.PrepareMouseInput(action), "large drag");
    };
    begin(Action::Press);
    Check(!large.End().result, "large press");
    LARGE_INTEGER frequency{}, start{}, stop{};
    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&start);
    constexpr int moves = 100;
    for (int i = 0; i < moves; ++i) {
        begin(Action::Move);
        root->camera_pos.z += 1;
        Check(!large.End().result, "large move");
    }
    QueryPerformanceCounter(&stop);
    std::cout << "Camera input " << capacity * sizeof(mdl::CameraKey) << " bytes, " << moves << " moves, "
              << (stop.QuadPart-start.QuadPart)*1e6/(moves*frequency.QuadPart) << " us/move\n";
    Check(app.CameraPositionZ() == 23 + moves, "large preview position");
    begin(Action::Move);
    auto* bytes = reinterpret_cast<unsigned char*>(static_cast<MMDAppState*>(storage.get())->cameraKeyTrack);
    bytes[capacity * sizeof(mdl::CameraKey)-1] = 1;
    Check(large.End().result == MMS_E_UNSUPPORTED && app.CameraPositionZ() == 23 &&
          !bytes[capacity * sizeof(mdl::CameraKey)-1] && !history->UndoCount(), "a distant tail write cancels all samples");
    begin(Action::Press);
    Check(!large.End().result, "restart after rejected tail write");
    begin(Action::Move);
    bytes[0] ^= 1;
    Check(large.End().result == MMS_E_UNSUPPORTED && !history->UndoCount(), "reject a change to an active camera key");
}

void SessionMeshes(const wchar_t* fixturePath) {
    Scene f;
    struct Resources {
        HWND window = nullptr;
        HMODULE module = nullptr;
        IDirect3D9* d3d = nullptr;
        IDirect3DDevice9* device = nullptr;
        ID3DXMesh* mesh = nullptr;
        ~Resources() {
            if (mesh) mesh->Release(); if (device) device->Release(); if (d3d) d3d->Release();
            if (module) FreeLibrary(module); if (window) DestroyWindow(window);
        }
    } resources;
    resources.window = CreateWindowExW(0, L"STATIC", L"scene-mesh", WS_POPUP, 0, 0, 64, 64, nullptr, nullptr, nullptr, nullptr);
    resources.d3d = Direct3DCreate9(D3D_SDK_VERSION);
    Check(resources.window && resources.d3d, "scene mesh window/device factory");
    D3DPRESENT_PARAMETERS parameters{};
    parameters.Windowed = TRUE; parameters.SwapEffect = D3DSWAPEFFECT_DISCARD; parameters.hDeviceWindow = resources.window;
    parameters.BackBufferWidth = parameters.BackBufferHeight = 64;
    Check(SUCCEEDED(resources.d3d->CreateDevice(0, D3DDEVTYPE_HAL, resources.window,
        D3DCREATE_SOFTWARE_VERTEXPROCESSING | D3DCREATE_MULTITHREADED, &parameters, &resources.device)), "scene mesh device");
    wchar_t system[MAX_PATH]; Check(GetSystemDirectoryW(system, MAX_PATH) != 0, "scene mesh system directory");
    resources.module = LoadLibraryW((std::wstring(system) + L"\\d3dx9_43.dll").c_str());
    Check(resources.module != nullptr, "scene mesh implementation");
    const auto create = reinterpret_cast<decltype(&D3DXCreateMeshFVF)>(GetProcAddress(resources.module, "D3DXCreateMeshFVF"));
    Check(create && SUCCEEDED(create(1, 3, D3DXMESH_MANAGED, D3DFVF_XYZ, resources.device, &resources.mesh)), "scene source mesh");
    const float vertices[9]{0, 0, 0, 1, 0, 0, 0, 1, 0}; const WORD indices[3]{0, 1, 2};
    void* data = nullptr; DWORD* attributes = nullptr;
    Check(SUCCEEDED(resources.mesh->LockVertexBuffer(0, &data)), "scene mesh vertex lock"); std::memcpy(data, vertices, sizeof(vertices));
    Check(SUCCEEDED(resources.mesh->UnlockVertexBuffer()) && SUCCEEDED(resources.mesh->LockIndexBuffer(0, &data)), "scene mesh index lock");
    std::memcpy(data, indices, sizeof(indices));
    Check(SUCCEEDED(resources.mesh->UnlockIndexBuffer()) && SUCCEEDED(resources.mesh->LockAttributeBuffer(0, &attributes)), "scene mesh attribute lock");
    attributes[0] = 0; Check(SUCCEEDED(resources.mesh->UnlockAttributeBuffer()), "scene mesh attribute unlock");
    const auto original = LegacyMeshImage::Capture(*resources.mesh);
    struct Attachment {
        MMDApp& app;
        mdl::AccessoryRecord record{};
        explicit Attachment(MMDApp& value) : app(value) { app.state.objectSlots[0] = &record; }
        ~Attachment() { app.state.objectSlots[0] = nullptr; }
    } attachment(*f.app);
    attachment.record.mesh = resources.mesh;
    LegacySceneSession session(*f.app, f.history, SyntheticSessionCapture(*f.app));
    struct ReferenceModule { HMODULE handle; ~ReferenceModule() { if (handle) FreeLibrary(handle); } } reference{LoadLibraryW(fixturePath)};
    Check(reference.handle != nullptr, "load reference mesh DLL");
    const auto readMesh = reinterpret_cast<void*(*)(unsigned)>(GetProcAddress(reference.handle, "ReferenceAccessoryMesh"));
    Check(readMesh != nullptr, "reference mesh export");
    LegacyMainDataBinding getter(reference.handle);
    getter.SetResolver([&] { return session.Acquire(); });
    Check(!readMesh(0), "reference mesh getter open outside callback");
    Check(session.Begin() == MMS_OK, "mesh session begin");
    auto lease = session.Acquire(); Check(bool(lease), "mesh session getter");
    auto* root = static_cast<Reference*>(lease.get());
    auto* accessory = static_cast<mmp::MMDAccessoryData*>(root->object_list[0]);
    auto* mesh = static_cast<ID3DXMesh*>(accessory->mesh);
    Check(mesh && mesh != resources.mesh && readMesh(0) == mesh && !readMesh(254) && !readMesh(255) &&
        original.SameContent(LegacyMeshImage::Capture(*mesh)), "reference header mesh publication");
    root->camera_pos.x = 42;
    Check(SUCCEEDED(mesh->LockVertexBuffer(0, &data)), "callback mesh write"); static_cast<float*>(data)[0] = 9.f;
    Check(SUCCEEDED(mesh->UnlockVertexBuffer()), "callback mesh unlock");
    const auto failed = session.End();
    Check(failed.result == MMS_E_UNSUPPORTED && !failed.committed && f.app->CameraPositionX() == 1 && !f.history.UndoCount() &&
        original.SameContent(LegacyMeshImage::Capture(*resources.mesh)) && original.SameContent(LegacyMeshImage::Capture(*mesh)),
        "unsupported mesh edit silently committed or partially changed the camera");
    Check(session.Begin() == MMS_OK && session.Acquire().get() == root &&
        static_cast<mmp::MMDAccessoryData*>(root->object_list[0])->mesh == mesh, "mesh rejection poisoned the next callback");
    root->camera_pos.x = 7;
    const auto committed = session.End();
    Check(committed.result == MMS_OK && committed.committed && f.history.UndoCount() == 1 && f.app->CameraPositionX() == 7,
        "read-only mesh prevented supported camera publication");
    Check(f.history.History(false) == MMS_OK && session.Begin() == MMS_OK && session.Acquire().get() == root && root->camera_pos.x == 1,
        "mesh view interfered with camera undo and refresh");
    Check(SUCCEEDED(mesh->LockVertexBuffer(0, &data)), "cancelled mesh write"); static_cast<float*>(data)[0] = 8.f;
    Check(SUCCEEDED(mesh->UnlockVertexBuffer()) && session.Cancel(), "mesh callback cancel");
    const auto cancelled = session.End();
    Check(cancelled.result == MMS_E_FAILED && !cancelled.committed && original.SameContent(LegacyMeshImage::Capture(*mesh)) &&
        original.SameContent(LegacyMeshImage::Capture(*resources.mesh)), "mesh cancellation failed to restore isolated storage");
    Check(session.Retire() && !session.Acquire() && !readMesh(0) && getter.Unbind(), "mesh session retirement");
    std::cout << "PASS reference mesh session: read, whole-edit rejection, recovery, camera undo and cancellation\n";
}

void SessionDll(const wchar_t* firstPath, const wchar_t* secondPath) {
    BoneScene f;
    struct Module { HMODULE handle; ~Module() { if (handle) FreeLibrary(handle); } } first{LoadLibraryW(firstPath)}, second{LoadLibraryW(secondPath)};
    Check(first.handle && second.handle, "load session reference modules");
    const auto root = reinterpret_cast<void*(*)()>(GetProcAddress(first.handle, "ReferenceRoot"));
    const auto peer = reinterpret_cast<void*(*)()>(GetProcAddress(second.handle, "ReferenceRoot"));
    const auto write = reinterpret_cast<bool(*)(unsigned, unsigned, const float*, int)>(GetProcAddress(first.handle, "ReferenceWriteBone"));
    const auto writePeer = reinterpret_cast<bool(*)(const float*)>(GetProcAddress(second.handle, "ReferenceWriteCamera"));
    Check(root && peer && write && writePeer, "session reference exports");
    LegacySceneSession session(*f.app, f.history, SyntheticSessionCapture(*f.app));
    LegacyMainDataBinding a(first.handle), b(second.handle);
    a.SetResolver([&] { return session.Acquire(); }); b.SetResolver([&] { return session.Acquire(); });
    Check(!root() && !peer(), "getter was open outside callback");
    Check(session.Begin() == MMS_OK && SceneCloseBlocked(*f.app), "session begin/scene close guard");
    auto* original = static_cast<Reference*>(root());
    Check(original && peer() == original, "modules did not share one callback view");
    auto* bones = original->model_data[1]->bone_current_data;
    const float pose[7]{2, 3, 4, .1f, .2f, .3f, .9f};
    const float camera[7]{11, 12, 13, .6f, .7f, .8f, -57.1f};
    Check(write(1, 0, pose, 1) && session.Begin() == MMS_OK && writePeer(camera), "nested DLL edits");
    auto nested = session.End();
    Check(nested.result == MMS_OK && !nested.committed && f.Unchanged() && root() == original && SceneCloseBlocked(*f.app),
          "nested end published early or released close guard");
    auto outer = session.End();
    Check(outer.result == MMS_OK && outer.committed && outer.physicsReset && outer.effects == HistoryEffects::All &&
          f.history.UndoCount() == 1 && f.first.bones[0].trans[0] == 2 && f.first.dirty[0] == 1 &&
          f.app->CameraPositionX() == 11 && !SceneCloseBlocked(*f.app) && !root(), "outer callback transaction");
    PublishBoundHistoryEffects(*f.app, f.history, outer.effects, outer.physicsReset);
    Check(session.Begin() == MMS_OK && root() == original && peer() == original &&
          original->model_data[1]->bone_current_data == bones && bones[0].keyframe_position.x == 2,
          "callback refresh moved same-generation pointers or lost committed pose");
    Check(!session.End().committed && f.history.UndoCount() == 1, "read-only callback created history");
    Check(f.history.History(false) == MMS_OK, "session common undo");
    Check(session.Begin() == MMS_OK && root() == original && bones[0].keyframe_position.x == 0 &&
          original->camera_pos.x == 1 && original->model_data[1]->bone_edited[0] == 0,
          "next callback did not reconcile undo");
    Check(!session.End().committed && f.history.RedoCount() == 1, "callback read destroyed redo");
    Check(f.history.History(true) == MMS_OK, "session common redo");
    f.app->AdvanceSceneGeneration();
    Check(session.Begin() == MMS_OK && root() == original && original->model_data[1]->bone_current_data != bones &&
          original->model_data[1]->bone_current_data[0].keyframe_position.x == 2,
          "scene replacement did not retain root and retire nested pointers");
    Check(!session.End().committed && session.Retire() && !root() && !peer() && session.Begin() == MMS_E_NOT_READY,
          "session retirement left getter open");
    Check(a.Unbind() && b.Unbind(), "session getter unbind");
}
void SessionCancellation() {
    for (int kind = 0; kind < 6; ++kind) {
        BoneScene f; LegacySceneSession session(*f.app, f.history, SyntheticSessionCapture(*f.app));
        Check(session.Begin() == MMS_OK, "cancellation begin");
        auto owner = session.Acquire(); Check(bool(owner), "cancellation acquire");
        auto* root = static_cast<Reference*>(owner.get()); root->camera_pos.x = 9;
        if (kind == 0) ++root->now_frame;
        if (kind == 1) { Check(session.Begin() == MMS_OK, "nested cancellation begin"); Check(session.End(false).result == MMS_E_FAILED, "nested abort"); }
        if (kind == 2) f.app->CurrentFrame() = 1;
        if (kind == 3) Check(f.history.Reset() == MMS_OK, "interleaved native history reset");
        if (kind == 4) Check(!session.Retire() && !session.Acquire(), "retirement did not defer or withdraw acquisition");
        const auto ended = session.End(kind != 5);
        const auto expected = kind == 0 ? MMS_E_UNSUPPORTED : kind == 1 || kind == 5 ? MMS_E_FAILED : kind == 4 ? MMS_E_NOT_READY : MMS_E_STALE;
        Check(ended.result == expected && !ended.committed && f.Unchanged() && !SceneCloseBlocked(*f.app),
              "failed callback changed authoring or held close guard");
        Check(root->camera_pos.x == 1, "cancellation did not restore private baseline");
        if (kind != 4) {
            Check(session.Begin() == MMS_OK, "failed callback recovery begin");
            auto next = session.Acquire(); Check(next && static_cast<Reference*>(next.get())->now_frame == f.app->CurrentFrame(), "failed callback recovery refresh");
            Check(session.End().result == MMS_OK, "read-only recovery end");
        }
        Check(session.Retire(), "drained session retirement retry");
    }
    BoneScene f; LegacySceneSession session(*f.app, f.history, SyntheticSessionCapture(*f.app));
    Check(session.Begin() == MMS_OK, "foreign-thread session fixture");
    MmsResult begin = MMS_OK, end = MMS_OK; bool retired = true, acquired = true;
    std::thread worker([&] { begin = session.Begin(); end = session.End().result; retired = session.Retire(); acquired = bool(session.Acquire()); });
    worker.join();
    Check(begin == MMS_E_THREAD && end == MMS_E_THREAD && !retired && !acquired, "foreign-thread session access");
    auto owner = session.Acquire(); Check(owner && session.End().result == MMS_OK, "owner session damaged by foreign calls");
    static_cast<Reference*>(owner.get())->camera_pos.x = 42;
    Check(session.Begin() == MMS_E_STALE && f.Unchanged(), "unscoped cached-pointer write was silently consumed");
    Check(session.Retire(), "unscoped-edit retirement");
    BoneScene busy; LegacySceneSession gated(*busy.app, busy.history, SyntheticSessionCapture(*busy.app));
    busy.app->sceneRecoveryPending = true;
    Check(gated.Begin() == MMS_E_BUSY && !SceneCloseBlocked(*busy.app), "recovery scene admitted to callback session");
    busy.app->sceneRecoveryPending = false;
    {
        ScopedSceneMutation mutation(*busy.app);
        Check(gated.Begin() == MMS_E_BUSY, "partly replaced scene admitted to callback session");
    }
    busy.Root().camera_pos.x = 9; auto pending = busy.Prepare();
    Check(gated.Begin() == MMS_E_BUSY, "callback admitted during a pending native transaction");
    pending.reset();
    Check(gated.Begin() == MMS_OK, "callback failed after reservation cancellation");
    auto value = gated.Acquire(); Check(bool(value), "binding change fixture acquire");
    static_cast<Reference*>(value.get())->camera_pos.x = 9;
    { NativePoseTestBinding nested(*busy.app, busy.history); }
    Check(gated.End().result == MMS_E_STALE && busy.Unchanged(), "temporary binding replacement accepted pending callback writes");
    Check(gated.Retire(), "busy fixture retirement");
}
std::unique_ptr<LegacySceneMemory> SessionSnapshot(BoneScene& f) {
    LegacyMemoryCapacities caps; caps.camera = mdl::KeyPoolCapacity(f.app->CameraKeys());
    for (unsigned slot = 0; slot < kModelSlotCount; ++slot) if (auto* m = mdl::Mdl(f.app->ModelSlot(slot)))
        caps.models[slot] = {mdl::BoneKeyCapacity(*m), mdl::MorphKeyCapacity(*m), mdl::KeyPoolCapacity(m->displayKeys), mdl::BoneKeyPoolIdentity(m->boneKeys), mdl::MorphKeyPoolIdentity(m->morphKeys)};
    const auto revision = f.app->SceneRevision();
    return std::make_unique<LegacySceneMemory>(f.app->state, legacy_test::ModelMarks{f.app->state, revision, SceneObjectIdentity}.Bind(caps),
                                              f.app->SceneGeneration(), revision);
}
void SessionFailureRecovery() {
    for (const auto mode : {SharedHistory::RecordingMode::AllOperations, SharedHistory::RecordingMode::ExplicitOnly})
        for (const auto intent : {SharedHistory::NativeIntent::Adjustment, SharedHistory::NativeIntent::ExplicitCommit}) {
            BoneScene policy; Check(policy.history.SetMode(mode) == MMS_OK, "session recording mode");
            LegacySceneSession session(*policy.app, policy.history, SyntheticSessionCapture(*policy.app));
            Check(session.Begin(intent) == MMS_OK, "session recording intent");
            auto owner = session.Acquire(); Check(bool(owner), "session recording acquire");
            static_cast<Reference*>(owner.get())->camera_pos.x = 9;
            Check(session.Begin(SharedHistory::NativeIntent::ExplicitCommit) == MMS_OK && !session.End().committed,
                  "nested explicit callback committed before outer boundary");
            const auto result = session.End();
            const auto recorded = mode == SharedHistory::RecordingMode::AllOperations || intent == SharedHistory::NativeIntent::ExplicitCommit;
            Check(result.result == MMS_OK && result.committed && policy.app->CameraPositionX() == 9 &&
                  policy.history.UndoCount() == (recorded ? 1 : 0), "session bypassed outer recording policy");
            Check(session.Retire(), "policy session retirement");
        }
    BoneScene f; int captures = 0;
    LegacySceneSession* active = nullptr; bool recurse = false;
    LegacySceneSession session(*f.app, f.history, [&] {
        ++captures;
        if (recurse) Check(!active->Acquire() && active->Begin() == MMS_E_BUSY && active->End().result == MMS_E_NOT_READY,
                           "capture reentry was allowed");
        if (captures == 2) throw std::bad_alloc();
        return SessionSnapshot(f);
    });
    active = &session; recurse = true;
    failAfter = 0; const auto failedBegin = session.Begin(); failAfter = -1;
    Check(failedBegin == MMS_E_MEMORY && !SceneCloseBlocked(*f.app) && f.Unchanged(), "begin allocation failure leaked scope");
    Check(session.Begin() == MMS_OK, "retry begin");
    auto owner = session.Acquire(); Check(bool(owner), "session recovery acquire");
    static_cast<Reference*>(owner.get())->camera_pos.x = 7;
    const auto committed = session.End();
    Check(committed.committed && committed.result == MMS_E_MEMORY && !committed.physicsReset &&
          committed.effects == HistoryEffects::All && f.app->CameraPositionX() == 7 && f.history.UndoCount() == 1,
          "post-publication refresh failure was confused with rejected commit");
    PublishBoundHistoryEffects(*f.app, f.history, committed.effects, committed.physicsReset);
    Check(session.Begin() == MMS_OK, "post-commit refresh retry");
    owner = session.Acquire();
    Check(owner && static_cast<Reference*>(owner.get())->camera_pos.x == 7, "retry did not project committed source");
    Check(session.End().result == MMS_OK && f.history.UndoCount() == 1 && captures == 3, "retry duplicated committed operation");
    Check(session.Begin() == MMS_OK, "prepare failure begin");
    owner = session.Acquire(); static_cast<Reference*>(owner.get())->camera_pos.x = 11;
    failAfter = 0; const auto failedEnd = session.End(); failAfter = -1;
    Check(failedEnd.result == MMS_E_MEMORY && !failedEnd.committed && f.app->CameraPositionX() == 7 &&
          f.history.UndoCount() == 1 && !SceneCloseBlocked(*f.app), "pre-publication allocation failure changed host");
    Check(session.Retire(), "failure fixture retirement");
    LegacySceneSession* closing = nullptr;
    LegacySceneSession retireDuringCapture(*f.app, f.history, [&] {
        Check(!closing->Retire(), "in-flight capture retirement was not deferred");
        return SessionSnapshot(f);
    });
    closing = &retireDuringCapture;
    Check(closing->Begin() == MMS_OK && !closing->Acquire(), "retiring capture published a getter root");
    Check(closing->End().result == MMS_E_NOT_READY && closing->Retire() && !SceneCloseBlocked(*f.app), "capture retirement did not drain");
    for (int retireAt = 1; retireAt <= 3; ++retireAt) {
        BoneScene gateFixture;
        StorageStore storage; int gates = 0; LegacySceneSession* retiring = nullptr;
        SharedHistory journal(storage, [&] {
            if (++gates == retireAt) Check(!retiring->Retire(), "journal-gate retirement was not deferred");
            return MMS_OK;
        });
        NativePoseTestBinding binding(*gateFixture.app, journal);
        LegacySceneSession guarded(*gateFixture.app, journal, SyntheticSessionCapture(*gateFixture.app)); retiring = &guarded;
        Check(guarded.Begin() == MMS_OK, "guarded session begin");
        auto lease = guarded.Acquire(); Check(bool(lease), "guarded session acquire");
        static_cast<Reference*>(lease.get())->camera_pos.x = 17;
        const auto result = guarded.End();
        Check(gates == retireAt && result.result == MMS_E_NOT_READY && !result.committed &&
              gateFixture.app->CameraPositionX() == 1 && journal.UndoCount() == 0 && guarded.Retire(),
              "retirement in journal admission gate allowed publication");
    }
    // History belongs to the scene, not the plugin/session that authored it.
    Check(f.history.History(false) == MMS_OK && f.app->CameraPositionX() == 1 &&
          f.history.History(true) == MMS_OK && f.app->CameraPositionX() == 7,
          "session retirement disabled retained undo/redo");
    {
        BoneScene allocation; StorageStore storage; int gates = 0;
        SharedHistory journal(storage, [&] { if (++gates == 3) failAfter = 0; return MMS_OK; });
        NativePoseTestBinding binding(*allocation.app, journal);
        LegacySceneSession noAlloc(*allocation.app, journal, SyntheticSessionCapture(*allocation.app));
        Check(noAlloc.Begin() == MMS_OK, "no-allocation publication begin");
        auto lease = noAlloc.Acquire(); Check(bool(lease), "no-allocation publication acquire");
        static_cast<Reference*>(lease.get())->camera_pos.x = 27;
        const auto result = noAlloc.End(); failAfter = -1;
        Check(result.committed && result.result == MMS_E_MEMORY && allocation.app->CameraPositionX() == 27 &&
              journal.UndoCount() == 1, "publication allocated after final gate or lost committed refresh failure");
        Check(noAlloc.Retire(), "no-allocation session retire");
        Check(journal.History(false) == MMS_OK && allocation.app->CameraPositionX() == 1, "guarded publication undo after retirement");
    }
}

void Batch2ScalarSessionEndChecks() {
    Scene f;
    f.app->LightKeys() = mdl::KeyPoolCreate<mdl::LightKey>(4);
    f.app->ShadowKeys() = mdl::KeyPoolCreate<mdl::SelfShadowKey>(4);
    struct GlobalPoolGuard {
        MMDApp* app;
        SharedHistory* history;
        ~GlobalPoolGuard() {
            history->Reset();
            mdl::KeyPoolDestroy(app->LightKeys());
            app->LightKeys() = nullptr;
            mdl::KeyPoolDestroy(app->ShadowKeys());
            app->ShadowKeys() = nullptr;
        }
    } poolGuard{f.app.get(), &f.history};
    f.app->state.selfShadowMode = 0;
    f.app->ShadowDistance() = 0.01125f;
    f.app->state.cameraPerspective = 0;
    f.app->state.cameraFov = 30.0f;
    f.app->LightColor()[0] = 0.6f; f.app->LightColor()[1] = 0.6f; f.app->LightColor()[2] = 0.6f;
    f.app->LightDirection()[0] = -0.5f; f.app->LightDirection()[1] = -1.0f; f.app->LightDirection()[2] = 0.5f;
    f.app->CameraPositionX() = 0.0f; f.app->CameraPositionY() = 10.0f; f.app->CameraPositionZ() = 0.0f;
    f.app->CameraPitch() = 0.0f; f.app->CameraYaw() = 0.0f; f.app->CameraRoll() = 0.0f;
    f.app->CameraDistance() = -45.0f;

    LegacySceneSession session(*f.app, f.history, SyntheticSessionCapture(*f.app));
    auto runStep = [&](auto mutate, auto verifyAfter, auto verifyUndo, const char* label) {
        const auto undoBefore = f.history.UndoCount();
        Check(session.Begin() == MMS_OK, label);
        {
            auto lease = session.Acquire();
            Check(bool(lease), label);
            mutate(*static_cast<Reference*>(lease.get()));
        }
        const auto end = session.End();
        Check(end.result == MMS_OK && end.committed && f.history.UndoCount() == undoBefore + 1, label);
        verifyAfter();
        Check(f.history.History(false) == MMS_OK && f.history.UndoCount() == undoBefore && f.history.RedoCount() == 1, label);
        verifyUndo();
        Check(f.history.History(true) == MMS_OK && f.history.UndoCount() == undoBefore + 1 && !f.history.RedoCount(), label);
        verifyAfter();
    };

    runStep([](Reference& r) { r.self_shadow_mode = 2; },
            [&] { Check(f.app->state.selfShadowMode == 2, "session e2e self_shadow_mode applied"); },
            [&] { Check(f.app->state.selfShadowMode == 0, "session e2e self_shadow_mode undone"); },
            "session e2e self_shadow_mode");
    runStep([](Reference& r) { r.self_shadow_param = 0.025f; },
            [&] { Check(f.app->ShadowDistance() == 0.025f, "session e2e self_shadow_param applied"); },
            [&] { Check(f.app->ShadowDistance() == 0.01125f, "session e2e self_shadow_param undone"); },
            "session e2e self_shadow_param");
    runStep([](Reference& r) { r.is_orthographic = true; },
            [&] { Check(f.app->state.cameraPerspective == 1, "session e2e is_orthographic applied"); },
            [&] { Check(f.app->state.cameraPerspective == 0, "session e2e is_orthographic undone"); },
            "session e2e is_orthographic");
    runStep([](Reference& r) { r.fov = 45.0f; },
            [&] { Check(f.app->state.cameraFov == 45.0f, "session e2e fov applied"); },
            [&] { Check(f.app->state.cameraFov == 30.0f, "session e2e fov undone"); },
            "session e2e fov");
    runStep([](Reference& r) { r.light_direction.x = 0.25f; r.light_direction.y = -0.75f; },
            [&] { Check(f.app->LightDirection()[0] == 0.25f && f.app->LightDirection()[1] == -0.75f, "session e2e light_direction applied"); },
            [&] { Check(f.app->LightDirection()[0] == -0.5f && f.app->LightDirection()[1] == -1.0f, "session e2e light_direction undone"); },
            "session e2e light_direction");
    runStep([](Reference& r) { r.camera_pos.x = 2.5f; r.camera_rot_y = 0.25f; r.camera_distance = -60.0f; },
            [&] { Check(f.app->CameraPositionX() == 2.5f && f.app->CameraYaw() == 0.25f && f.app->CameraDistance() == -60.0f, "session e2e camera pose applied"); },
            [&] { Check(f.app->CameraPositionX() == 0.0f && f.app->CameraYaw() == 0.0f && f.app->CameraDistance() == -45.0f, "session e2e camera pose undone"); },
            "session e2e camera pose");

    // No-op writeback through LegacySceneSession::End commits nothing.
    {
        const auto undoBefore = f.history.UndoCount();
        Check(session.Begin() == MMS_OK, "session e2e no-op begin");
        {
            auto lease = session.Acquire();
            Check(bool(lease), "session e2e no-op acquire");
            static_cast<Reference*>(lease.get())->self_shadow_mode = 2;
        }
        const auto end = session.End();
        Check(end.result == MMS_OK && !end.committed && f.history.UndoCount() == undoBefore,
              "session e2e unchanged self_shadow_mode is no-op");
    }
    Check(session.Retire(), "batch2 session e2e retire");
    std::cout << "PASS Batch-2 scalar writeback LegacySceneSession::End end-to-end checks\n";
}
