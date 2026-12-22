// A pinned PMX triangle intersects one dynamic sphere. Translating both
// along Y changes the plane offset, never the penetration or impulse.
bool LoadContactModel(D3DRenderer& renderer, unsigned char* model, float y, bool mask) {
    std::vector<unsigned char> data{'P','M','X',' '};
    const auto put = [&](auto v) {
        const auto* bytes = reinterpret_cast<const unsigned char*>(&v);
        data.insert(data.end(), bytes, bytes + sizeof v);
    };
    const auto bytes = [&](std::initializer_list<int> values) {
        for (int v : values) put(static_cast<unsigned char>(v));
    };
    const auto floats = [&](std::initializer_list<float> values) {
        for (float v : values) put(v);
    };
    const auto names = [&] { put(1); put('A'); put(1); put('A'); };
    put(2.1f);
    bytes({8, 1, 0, 1, 1, 1, 1, 1, 1}); // UTF-8, one-byte indices
    names(); names();
    put(3);
    for (int i = 0; i < 3; ++i) {
        floats({float(i == 1), y + float(i == 2), 0, 0, 0, 1, 0, 0});
        bytes({0, 0}); put(1.f); // BDEF1 on root
    }
    put(3); bytes({0, 1, 2});
    put(0); put(1); names(); // no textures and one material
    floats({1, 1, 1, 1, 0, 0, 0, 1, .2f, .2f, .2f}); bytes({1});
    floats({0, 0, 0, 1, 1}); bytes({-1, -1, 0, 1, 0}); put(0); put(3);
    put(1); names(); floats({0, 0, 0}); bytes({-1}); put(0); put(uint16_t(0)); floats({0, 0, 0});
    put(0); put(0); // morphs and display groups
    // MMD sends the rigid mask to Bullet directly. The sphere in group 0
    // accepts cloth group 1. The PMX soft mask below names groups to ignore.
    put(1); names(); bytes({0, 0}); put(uint16_t(2)); bytes({0});
    floats({.2f, .2f, .2f, 1, y - .1f, 0, 0, 0, 0, 2, 0, 0, 0, .5f}); bytes({1});
    put(0); // joints
    put(1); names(); bytes({0, 0, 1}); put(uint16_t(mask)); bytes({0});
    put(0); put(0); put(1.f); put(.01f); put(0);
    floats({1, .01f, 0, 0, 0, 0, .2f, 0, 1, .1f, 1, .7f, .1f, 1, .5f, .5f, .5f, .5f});
    for (int i : {0, 4, 0, 4}) put(i);
    floats({1, 1, 1}); put(0); put(1); bytes({0}); // no anchors and one fixed vertex
    wchar_t path[MAX_PATH]{};
    if (!GetTempFileNameW(L".", L"p21", 0, path)) return false;
    const int fd = _wopen(path, _O_BINARY | _O_RDWR | _O_TEMPORARY);
    if (fd < 0) {
        DeleteFileW(path);
        return false;
    }
    if (_write(fd, data.data(), unsigned(data.size())) != int(data.size()) || _lseek(fd, 3, SEEK_SET) != 3) {
        _close(fd);
        return false;
    }
    PathResolutionWorkspace paths{};
    return LoadPMX(model, &renderer, 0, 1, paths, fd);
}

void CheckPmxContacts(Plugin& nedo) {
    HWND window =
        CreateWindowW(L"STATIC", L"PMX", 0, 0, 0, 64, 64, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    auto renderer = std::make_unique<D3DRenderer>();
    renderer->hwnd = window;
    renderer->d3d9 = Direct3DCreate9(D3D_SDK_VERSION);
    D3DPRESENT_PARAMETERS params{};
    params.Windowed = TRUE;
    params.SwapEffect = D3DSWAPEFFECT_DISCARD;
    params.hDeviceWindow = window;
    params.BackBufferWidth = params.BackBufferHeight = 64;
    Check(window && renderer->d3d9 &&
              SUCCEEDED(renderer->d3d9->CreateDevice(0, D3DDEVTYPE_HAL, window,
                                                     D3DCREATE_SOFTWARE_VERTEXPROCESSING | D3DCREATE_FPU_PRESERVE,
                                                     &params, &renderer->device)),
          "PMX device");
    Check(physics_solver::SelectFromHost(nedo.handle) == MMS_OK, "select NeDO for imported PMX");
    float displacement = 0.f, impulse = 0.f;
    for (float y : {5.f, -5.f})
        for (bool mask : {true, false}) {
            btSoftBodyRigidBodyCollisionConfiguration config;
            btCollisionDispatcher dispatcher{&config};
            bt32BitAxisSweep3 broadphase{btVector3(-100, -100, -100), btVector3(100, 100, 100), 1024};
            btSequentialImpulseConstraintSolver solver;
            DynamicsWorld world{&dispatcher, &broadphase, &solver, &config};
            world.setGravity(btVector3(0, 0, 0));
            world.ResetLocalTime();
            physics_backend::EngineOverride options;
            options.skipPersistedSettings = true;
            world.SetEngineOverride(options);
            PhysicsScene physics{};
            physics.world = &world;
            physics.dispatcher = &dispatcher;
            physics.broadphase = &broadphase;
            auto data = std::make_unique<mdl::ModelRecord>();
            auto* model = reinterpret_cast<unsigned char*>(data.get());
            data->scenePtr = &physics;
            const bool loaded = renderer->device && LoadContactModel(*renderer, model, y, mask);
            bool ready = loaded && data->rigidCount == 1 && data->boneCount == 1 && data->vertexCount == 3 &&
                         data->rigidTable[0].body;
            if (ready) {
                auto* matrix = data->boneTable[0].matInit;
                std::fill_n(matrix, 16, 0.f);
                for (int c = 0; c < 4; ++c)
                    matrix[5 * c] = 1;
                pmx21::SyncSoftBodies(model, true);
                ready = world.getSoftBodyArray().size() == 1 && world.getSoftBodyArray()[0]->m_nodes.size() == 3;
            }
            Check(ready, "read PMX 2.1 with sphere, triangle and fixed vertex");
            if (ready) {
                auto* rigid = static_cast<btRigidBody*>(data->rigidTable[0].body);
                auto* cloth = world.getSoftBodyArray()[0];
                const auto before = nedo.soft, rigidBefore = nedo.rigid;
                world.stepSimulation(1.f / 60.f, 1, 1.f / 60.f);
                mdl::SkinnedVertexBase out[3]{};
                mdl::EdgeVertex edges[3]{};
                pmx21::WriteSoftVertices(model, out, sizeof out[0], edges, .1f);
                const float dy = out[1].position[1] - y;
                std::printf("PMX y=%f mask=%d contacts=%u offset=%f dy=%f impulse=%f vy=%f\n", y, int(mask),
                            nedo.contacts, nedo.contactOffset, dy, nedo.impulseY, rigid->getLinearVelocity().y());
                Check(nedo.rigid == rigidBefore + 1 && nedo.firstDynamic && nedo.soft == before + 1 &&
                          nedo.contacts == unsigned(!mask) && nedo.freeY == out[1].position[1] &&
                          out[0].position[1] == y,
                      "PMX mask, pin and vertex writeback");
                Check(mask ? std::abs(dy) < .001f : (dy > .01f && dy < .3f && nedo.impulseY < 0),
                      "unmasked contact displaces the cloth away from the sphere");
                Check(std::abs(rigid->getLinearVelocity().y() - nedo.velocityY -
                               nedo.impulseY * rigid->getInvMass()) < 1e-4f,
                      "apply PMX sphere reaction once");
                if (!mask) {
                    const float invMass = cloth->m_nodes[1].m_im;
                    Check(invMass > 0.f && std::abs(dy * 60.f / invMass + nedo.impulseY) < .015f,
                          "PMX contact balances the free vertex momentum within the elastic correction");
                    if (y > 0.f) {
                        displacement = dy;
                        impulse = nedo.impulseY;
                    } else {
                        Check(std::abs(displacement - dy) < 1.e-4f && std::abs(impulse - nedo.impulseY) < .001f,
                              "translated PMX cloth and rigid receive the same correction");
                    }
                }
            }
            physics_backend::Release(world);
            ModelDispose(model);
        }
    Check(physics_solver::SelectFromHost(0) == MMS_OK, "release NeDO after PMX");
    if (renderer->device) renderer->device->Release();
    if (renderer->d3d9) renderer->d3d9->Release();
    if (window) DestroyWindow(window);
}
