#include "../src/plugins/scene_geometry.hpp"

void ObjImportRoundtrip(MMDApp& app, const std::filesystem::path& output) {
    const auto source = (output / L"道具.OBJ").make_preferred();
    const auto materialDirectory = (output / L"材质").make_preferred();
    const auto texture = materialDirectory / L"漫反射.bmp";
    std::filesystem::create_directories(materialDirectory);
    {
        std::ofstream obj(source, std::ios::binary);
        obj << u8R"OBJ(mtllib 材质/颜色.mtl
o Concave
v 0 0 1
v 2 0 1
v 2 2 1
v 1 1 1
v 0 2 1
vt 0.25 0.75
vn 0 0 1
usemtl Painted
f -5/1/1 -4/1/1 -3/1/1 -2/1/1 -1/1/1
o Bare
v 3 0 1
v 4 0 1
v 3 1 1
usemtl Solid
f 6 7 8
)OBJ";
        Check(bool(obj), "write OBJ fixture");
        std::ofstream mtl(materialDirectory / L"颜色.mtl", std::ios::binary);
        mtl << u8"newmtl Painted\nKd 0.4 0.2 0.1\nd 0.6\nmap_Kd 漫反射.bmp\n"
               "newmtl Solid\nKd 0.1 0.2 0.8\nTr 0.25\n";
        Check(bool(mtl), "write MTL fixture");
        BITMAPFILEHEADER file{};
        BITMAPINFOHEADER bitmap{};
        const char pixel[4] = {24, 48, 96, 0};
        file.bfType = 0x4d42;
        file.bfOffBits = sizeof(file) + sizeof(bitmap);
        file.bfSize = file.bfOffBits + sizeof(pixel);
        bitmap.biSize = sizeof(bitmap);
        bitmap.biWidth = bitmap.biHeight = 1;
        bitmap.biPlanes = 1;
        bitmap.biBitCount = 24;
        std::ofstream image(texture, std::ios::binary);
        image.write(reinterpret_cast<const char*>(&file), sizeof(file));
        image.write(reinterpret_cast<const char*>(&bitmap), sizeof(bitmap));
        image.write(pixel, sizeof(pixel));
        Check(bool(image), "write BMP fixture");
    }
    const auto inspect = [&](const mdl::AccessoryRecord* record) {
        Check(record && record->mesh && record->materialCount == 2, "OBJ has two drawable material subsets");
        Check(record->sourcePath == source.native(), "OBJ keeps original source path");
        Check(!mesh_bake_cache::Has(record), "OBJ geometry is owned directly by the accessory");
        const auto* materials = static_cast<const D3DMATERIAL9*>(record->materials);
        Check(std::abs(materials[0].Ambient.r - .4f) < 1e-5f &&
              std::abs(materials[0].Diffuse.a - .6f) < 1e-5f &&
              std::abs(materials[1].Ambient.b - .8f) < 1e-5f &&
              std::abs(materials[1].Diffuse.a - .75f) < 1e-5f, "MTL colors and opacity keep subset mapping");
        Check(reinterpret_cast<const wchar_t*>(record->texturePaths[0]) == texture.native(),
              "map_Kd resolves relative to the MTL directory");
        void* mesh = record->mesh;
        const auto faces = d3dx::MeshMethod<DWORD(WINAPI*)(void*), 4>(mesh)(mesh);
        const auto vertices = d3dx::MeshMethod<DWORD(WINAPI*)(void*), 5>(mesh)(mesh);
        Check(faces == 4 && vertices == 8, "triangulate concave polygon and reuse duplicate corners");
        struct Vertex { float x, y, z, nx, ny, nz, u, v; };
        const Vertex* vb = nullptr;
        const uint32_t* ib = nullptr;
        const DWORD* attributes = nullptr;
        Check(d3dx::MeshMethod<HRESULT(WINAPI*)(void*, DWORD, const Vertex**), 15>(
            mesh)(mesh, D3DLOCK_READONLY, &vb) >= 0, "read OBJ vertices");
        Check(d3dx::MeshMethod<HRESULT(WINAPI*)(void*, DWORD, const uint32_t**), 17>(
            mesh)(mesh, D3DLOCK_READONLY, &ib) >= 0, "read OBJ indices");
        Check(d3dx::MeshMethod<HRESULT(WINAPI*)(void*, DWORD, const DWORD**), 24>(
            mesh)(mesh, D3DLOCK_READONLY, &attributes) >= 0, "read OBJ subset IDs");
        float area = 0;
        for (size_t face = 0; face < faces; ++face) {
            Check(attributes[face] == (face < 3 ? 0u : 1u), "triangles retain their material ID");
            const auto& a = vb[ib[face * 3]];
            const auto& b = vb[ib[face * 3 + 1]];
            const auto& c = vb[ib[face * 3 + 2]];
            const float crossZ = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
            Check(crossZ < 0 && a.z == -1 && a.nz == -1, "OBJ winding and normals match MMS coordinates");
            if (face < 3) {
                area -= crossZ * .5f;
                Check(a.u == .25f && a.v == .25f, "OBJ flips V for Direct3D textures");
            }
        }
        Check(std::abs(area - 3.f) < 1e-5f, "concave triangulation preserves polygon area");
        d3dx::MeshMethod<HRESULT(WINAPI*)(void*), 25>(mesh)(mesh);
        d3dx::MeshMethod<HRESULT(WINAPI*)(void*), 18>(mesh)(mesh);
        d3dx::MeshMethod<HRESULT(WINAPI*)(void*), 16>(mesh)(mesh);
    };
    {
        accessory_import::Prepared prepared;
        import_texture_cache::Preparation textures(*app.Renderer());
        Check(accessory_import::Prepare(app, source.c_str(), textures, prepared) == accessory_import::Result::Ready,
              "history-aware accessory importer accepts OBJ");
        inspect(prepared.Object());
        Check(!app.AccessorySlot(0) && !FindTextureResource(app.Renderer(), texture.c_str()),
              "private OBJ import defers object and texture publication");
    }
    const auto pathBytes = (source.native().size() + 1) * sizeof(wchar_t);
    const HGLOBAL drop = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, sizeof(DROPFILES) + pathBytes + sizeof(wchar_t));
    Check(drop != nullptr, "allocate OBJ drop message");
    auto* header = static_cast<DROPFILES*>(GlobalLock(drop));
    Check(header != nullptr, "write OBJ drop message");
    header->pFiles = sizeof(DROPFILES);
    header->fWide = TRUE;
    std::memcpy(header + 1, source.c_str(), pathBytes);
    GlobalUnlock(drop);
    SendMessageW(app.MainWindow(), WM_DROPFILES, reinterpret_cast<WPARAM>(drop), 0);
    inspect(app.AccessorySlot(0));
    Check(FindTextureResource(app.Renderer(), texture.c_str()) != nullptr, "diffuse texture loads into MMS cache");
    Frame(app);
    const auto project = output / L"obj-project.pmm";
    wcscpy_s(app.EnvFileName(), 256, project.c_str());
    SaveSceneFile(&app);
    Check(LoadSceneFile(project.c_str()), "reload PMM with OBJ source");
    inspect(app.AccessorySlot(0));
    Frame(app);
    const auto invalid = output / L"invalid.obj";
    std::ofstream(invalid) << "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 99\n";
    accessory_import::Prepared rejected;
    import_texture_cache::Preparation textures(*app.Renderer());
    Check(accessory_import::Prepare(app, invalid.c_str(), textures, rejected) == accessory_import::Result::InvalidMesh &&
          !rejected.Object() && !app.AccessorySlot(1), "reject invalid polygon indices without publishing an accessory");
}

void MeshImportRoundtrip(MMDApp& app, const std::filesystem::path& output) {
    const auto abcPath = output / L"changing.abc";
    {
        Abc::OArchive archive(Alembic::AbcCoreOgawa::WriteArchive(), abcPath.string());
        const auto sampling = archive.addTimeSampling(Abc::TimeSampling(1.0 / 30, 2.0));
        Geom::OXform parent(archive.getTop(), "offset", sampling);
        Geom::XformSample transform;
        transform.setTranslation(Abc::V3d(5, 0, 0));
        parent.getSchema().set(transform);
        Geom::OPolyMesh mesh(parent, "changing", sampling);
        const Abc::V3f vertices[] = {{0,0,0}, {1,0,0}, {1,1,0}, {0,1,0}};
        const std::int32_t faces[] = {0,1,2, 0,2,3};
        const std::int32_t counts[] = {3,3};
        const Abc::V2f uv[] = {{0,0}, {1,0}, {1,1}, {0,0}, {1,1}, {0,1}};
        auto write = [&](int verticesCount, int faceCount) {
            Geom::OPolyMeshSchema::Sample sample(Abc::P3fArraySample(vertices, verticesCount),
                Abc::Int32ArraySample(faces, 3 * faceCount),
                Abc::Int32ArraySample(counts, faceCount));
            sample.setUVs({Abc::V2fArraySample(uv, 3 * faceCount), Geom::kFacevaryingScope});
            mesh.getSchema().set(sample);
        };
        write(3, 1);
        write(4, 2);
        write(0, 0);
        write(3, 1);

        Geom::OPolyMesh painted(parent, "painted", sampling);
        const Abc::V3f points[] = {{10,0,0}, {11,0,0}, {10,1,0}, {20,0,0}, {21,0,0}, {20,1,0}};
        const std::int32_t indices[] = {0,1,2,3,4,5};
        painted.getSchema().set(Geom::OPolyMeshSchema::Sample(
            Abc::P3fArraySample(points, 6), Abc::Int32ArraySample(indices, 6),
            Abc::Int32ArraySample(counts, 2)));
        const std::int32_t faceIds[] = {0, 1};
        auto writeFaceSet = [&](const char* name, int firstFace) {
            auto& faceSet = painted.getSchema().createFaceSet(name).getSchema();
            faceSet.setTimeSampling(sampling);
            for (int face : {firstFace, 1 - firstFace})
                faceSet.set(Geom::OFaceSetSchema::Sample(Abc::Int32ArraySample(faceIds + face, 1)));
        };
        writeFaceSet(u8"材质_2", 0);
        writeFaceSet(u8"材质_10", 1);
    }
    const auto fbxPath = output / L"triangle.fbx";
    {
        std::ofstream fixture(fbxPath);
        fixture << R"FBX(; FBX 7.4.0 project file
FBXHeaderExtension: {
    FBXHeaderVersion: 1003
    FBXVersion: 7400
}
Objects: {
    Geometry: 1000, "Geometry::Triangle", "Mesh" {
        Vertices: *9 { a: 0,0,0,1,0,0,0,1,0 }
        PolygonVertexIndex: *3 { a: 0,1,-3 }
    }
    Model: 2000, "Model::Triangle", "Mesh" {
        Version: 232
        Shading: T
        Culling: "CullingOff"
    }
    AnimationStack: 3000, "AnimStack::Move", "" {
        Properties70: {
            P: "LocalStart", "KTime", "Time", "",0
            P: "LocalStop", "KTime", "Time", "",46186158000
        }
    }
    AnimationLayer: 3100, "AnimLayer::Base", "" {}
    AnimationCurveNode: 3200, "AnimCurveNode::T", "" {
        Properties70: {
            P: "d|X", "Number", "", "A",0
            P: "d|Y", "Number", "", "A",0
            P: "d|Z", "Number", "", "A",0
        }
    }
    AnimationCurve: 3300, "AnimCurve::X", "" {
        Default: 0
        KeyVer: 4008
        KeyTime: *2 { a: 0,46186158000 }
        KeyValueFloat: *2 { a: 0,4 }
        KeyAttrFlags: *2 { a: 4,4 }
        KeyAttrDataFloat: *8 { a: 0,0,0,0,0,0,0,0 }
        KeyAttrRefCount: *2 { a: 1,1 }
    }
}
Connections: {
    C: "OO",1000,2000
    C: "OO",2000,0
    C: "OO",3100,3000
    C: "OO",3200,3100
    C: "OP",3200,2000,"Lcl Translation"
    C: "OP",3300,3200,"d|X"
}
)FBX";
        Check(bool(fixture), "write FBX fixture");
    }
    const auto window = app.MainWindow();
    const auto command = [&](int id) {
        SendMessageW(window, WM_COMMAND, MAKEWPARAM(id, BN_CLICKED),
                     reinterpret_cast<LPARAM>(GetDlgItem(window, id)));
    };
    const auto registeredBeforeImport = app.state.lastRegisteredFrame;
    accessory_import::LoadFromEditor(abcPath.c_str());
    auto* importedAbc = app.AccessorySlot(0);
    Check(importedAbc && mesh_bake_cache::Has(importedAbc), "editor imports the Alembic into the first slot");
    using AcsMatNum = int (__cdecl*)(int);
    auto materialCount = reinterpret_cast<AcsMatNum>(GetProcAddress(GetModuleHandleW(nullptr), "ExpGetAcsMatNum"));
    Check(materialCount && materialCount(0) == 3, "MME can enumerate Alembic material slots before rendering");
    accessory_import::LoadFromEditor(fbxPath.c_str());
    auto* importedFbx = app.AccessorySlot(1);
    const int importedEnd = mesh_bake_cache::LastPlaybackFrame();
    Check(importedFbx && mesh_bake_cache::Has(importedFbx) && importedEnd >= 30 &&
          image_sequence::SceneEndFrame(&app) == importedEnd &&
          app.state.lastRegisteredFrame == registeredBeforeImport,
          "editor imports the FBX and derives its playback range from the cache");
    const auto checkAlembicSamples = [](const void* abc, double scale) {
        Check(mesh_bake_cache::Has(abc), "imported Alembic owns mesh cache samples");
        const auto names = mesh_bake_cache::ImportedMaterialNames(abc);
        Check(names && *names == std::vector<std::wstring>{L"changing", L"材质_2", L"材质_10"},
              "Alembic object and face set names retain their authored slot order");
        plugins::SceneIdentity ids;
        plugins::SceneData data;
        plugins::SceneData::Channels channels;
        plugins::GeometryDigests digests;
        Check(plugins::CaptureBindGeometry(ids, data, channels, abc, MMS_OBJECT_ACCESSORY,
              MMS_CHANNEL_MATERIALS, digests) == MMS_OK, "capture DXFX bind materials for Alembic");
        const auto& span = channels.values.at(MMS_CHANNEL_MATERIALS);
        Check(span.count == 3 && span.stride == sizeof(MmsMaterialV1), "DXFX receives all Alembic slots");
        const auto* materials = static_cast<const MmsMaterialV1*>(span.data);
        const char* expectedNames[] = {"changing", u8"材质_2", u8"材质_10"};
        for (uint32_t slot = 0; slot < span.count; ++slot) {
            const auto& mat = materials[slot];
            const auto expectedId = ids.Element(abc, MMS_CHANNEL_MATERIALS, slot);
            Check(mat.id.lo == expectedId.lo && mat.id.hi == expectedId.hi &&
                  std::string_view(mat.name.data, mat.name.bytes) == expectedNames[slot],
                  "DXFX receives each authored name with its own material ID");
        }
        std::vector<deformed_mesh_capture::Mesh> sample;
        std::string error;
        for (int i = 0; i < 4; ++i) {
            Check(mesh_bake_cache::Sample(abc, i * scale / 30.0, sample, error), "sample imported Alembic");
            const std::size_t corners[] = {3, 6, 0, 3};
            Check(sample.size() == 3 && sample.front().indices.size() == corners[i],
                  "sample retains changes in triangle count and disappearance");
            for (int slot = 1; slot <= 2; ++slot) {
                const auto& part = sample[slot];
                const float expectedX = ((i == 0) == (slot == 1)) ? 15.f : 25.f;
                Check(part.name == "accessory_0_material_" + std::to_string(slot) + "_shader_0_pass_0" &&
                      part.indices.size() == 3 && part.positions.size() == 3 &&
                      std::abs(part.positions[0][0] - expectedX) < 1e-5f,
                      "animated face sets keep distinct material IDs and the correct geometry");
            }
            if (corners[i]) {
                Check(std::abs(sample.front().positions[0][0] - 5) < 1e-5, "parent transform is applied");
                Check(sample.front().uvs.size() == corners[i] && sample.front().uvs[1][0] == 1,
                      "face-varying UVs retain their corner mapping");
            }
        }
    };
    auto checkSamples = [&](double fbxScale) {
        auto* abc = app.AccessorySlot(0);
        auto* fbx = app.AccessorySlot(1);
        Check(abc && fbx, "production accessory import added both formats");
        checkAlembicSamples(abc, fbxScale);
        std::vector<deformed_mesh_capture::Mesh> sample;
        std::string error;
        Check(mesh_bake_cache::Sample(fbx, 0, sample, error) && sample.size() == 1 &&
              sample.front().indices.size() == 3, "sample imported FBX triangle");
        const float firstX = sample.front().positions[0][0];
        mesh_bake_cache::EntryInfo info;
        Check(mesh_bake_cache::Info(fbx, info) && info.liveSource, "FBX uses a live source");
        Check(mesh_bake_cache::Sample(fbx, 0.513 * fbxScale, sample, error) &&
              std::abs(sample.front().positions[0][0] - firstX - 2.052) < 1e-5,
              "evaluate FBX at a subframe without a baked timeline grid");
        app.CurrentFrame() = 1;
        app.state.messageSeen = 1;
        FrameSceneOutputScope outputScope(&app);
        Check(outputScope.Ready(), "test has a valid viewport");
        native_mesh::SetBakeCapture(true);
        RenderFrameScene(&app);
        const bool captured = native_mesh::ReadBakeCapture(sample, error);
        if (!captured) std::printf("Native mesh error: %s\n", error.c_str());
        native_mesh::SetBakeCapture(false);
        Check(captured, "native mesh evaluation succeeded");
        Check(native_mesh::RenderAccessory(abc) != abc && native_mesh::RenderAccessory(fbx) != fbx,
              "renderer uses both imported mesh proxies");
        Check(materialCount(0) == 3, "MME retains all Alembic material slots after rendering");
        auto* proxy = native_mesh::RenderAccessory(abc);
        Check(proxy->mesh && proxy->materialCount == 3, "Alembic draw mesh exposes all three subsets");
        void* mesh = proxy->mesh;
        const auto faceCount = d3dx::MeshMethod<DWORD(WINAPI*)(void*), 4>(mesh)(mesh);
        const DWORD* attributes = nullptr;
        Check(d3dx::MeshMethod<HRESULT(WINAPI*)(void*, DWORD, const DWORD**), 24>(
            mesh)(mesh, D3DLOCK_READONLY, &attributes) >= 0, "read Alembic draw subset IDs");
        unsigned facesPerSlot[3]{};
        for (DWORD face = 0; face < faceCount; ++face) {
            Check(attributes[face] < 3, "Alembic face references a published subset");
            ++facesPerSlot[attributes[face]];
        }
        d3dx::MeshMethod<HRESULT(WINAPI*)(void*), 25>(mesh)(mesh);
        Check(facesPerSlot[0] >= 1 && facesPerSlot[1] == 1 && facesPerSlot[2] == 1,
              "renderer assigns both face sets and the separate mesh to their own draw subsets");
    };
    checkSamples(1.0);

    command(panel::kUndoButton);
    Check(app.AccessorySlot(0) == importedAbc && !app.AccessorySlot(1) &&
          !mesh_bake_cache::Has(importedFbx) && mesh_bake_cache::LastPlaybackFrame() < importedEnd,
          "undo of the second import removes the FBX and its playback range");
    checkAlembicSamples(importedAbc, 1.0);
    command(panel::kUndoButton);
    Check(!app.AccessorySlot(0) && !app.AccessorySlot(1) && mesh_bake_cache::Empty() &&
          mesh_bake_cache::LastPlaybackFrame() == 0 && image_sequence::SceneEndFrame(&app) == 0 &&
          app.state.lastRegisteredFrame == registeredBeforeImport,
          "undo of the first import leaves the scene without either accessory or cached range");

    const auto readFixture = [](const std::filesystem::path& path) {
        std::ifstream fixture(path, std::ios::binary);
        std::string bytes{std::istreambuf_iterator<char>(fixture), std::istreambuf_iterator<char>()};
        Check(!fixture.bad() && !bytes.empty(), "back up the generated mesh input");
        return bytes;
    };
    const auto writeFixture = [](const std::filesystem::path& path, std::string_view bytes) {
        std::ofstream fixture(path, std::ios::binary | std::ios::trunc);
        fixture.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        fixture.close();
        Check(bool(fixture), "write the generated mesh input in the isolated test output");
    };
    const auto abcBytes = readFixture(abcPath);
    const auto fbxBytes = readFixture(fbxPath);
    writeFixture(abcPath, "Invalid Alembic after undoing its import\n");
    writeFixture(fbxPath, "Invalid FBX after undoing its import\n");
    std::string diagnostic;
    Check(plugins::ImportAccessoryWithHistory(&app, abcPath.c_str(), &diagnostic) == MMS_E_ARGUMENT &&
          !diagnostic.empty() && mesh_bake_cache::Empty() && !app.AccessorySlot(0),
          "a failed Alembic import leaves scene and redo history intact");

    command(panel::kRedoButton);
    Check(app.AccessorySlot(0) == importedAbc && !app.AccessorySlot(1) && !mesh_bake_cache::Has(importedFbx),
          "redo of the first import restores only the original Alembic object");
    checkAlembicSamples(importedAbc, 1.0);
    command(panel::kRedoButton);
    Check(app.AccessorySlot(0) == importedAbc && app.AccessorySlot(1) == importedFbx &&
          mesh_bake_cache::LastPlaybackFrame() == importedEnd && image_sequence::SceneEndFrame(&app) == importedEnd &&
          app.state.lastRegisteredFrame == registeredBeforeImport,
          "redo of the second import restores the original FBX object and cache playback range");
    checkSamples(1.0);
    writeFixture(abcPath, abcBytes);
    writeFixture(fbxPath, fbxBytes);
    std::puts("PASS: editor mesh imports undo and redo in order with retained animated geometry");

    mesh_bake_cache::TimeScalePlanPtr timing;
    std::size_t count = 0;
    std::string error;
    Check(mesh_bake_cache::PrepareTimeScale(2.0, timing, count, error) && count == 2 &&
          mesh_bake_cache::CommitTimeScale(timing, error), "retime live FBX and Alembic");
    checkSamples(2.0);
    const auto project = output / L"imported.pmm";
    wcscpy_s(app.EnvFileName(), 256, project.c_str());
    SaveSceneFile(&app);
    Check(app.SceneModified() == 0, "save imported project and mesh sidecars");
    Check(mesh_bake_cache::LastPlaybackFrame() >= 60, "timeline includes the retimed imported mesh animation");
    writeFixture(abcPath, "Invalid Alembic after saving the project sidecar\n");
    std::size_t sidecars = 0;
    for (const auto& file : std::filesystem::directory_iterator(output))
        if (file.path().filename().wstring().find(L".mdsmesh.abc") != std::wstring::npos) ++sidecars;
    Check(sidecars == 1, "only the Alembic import writes a geometry sidecar");
    LoadSceneFile();
    checkSamples(2.0);

    auto* fbx = app.AccessorySlot(1);
    auto* abc = app.AccessorySlot(0);
    const auto deleteSelectedAccessory = [&] {
        acceptAccessoryDeletion = true;
        command(473);
        acceptAccessoryDeletion = false;
    };
    const auto select = SendDlgItemMessageW(window, panel::kAccessoryCombo, CB_SETCURSEL, fbx->order, 0);
    const int installedEnd = mesh_bake_cache::LastPlaybackFrame();
    Check(select == fbx->order && installedEnd >= 60, "select FBX with a retimed playback range");
    deleteSelectedAccessory();
    Check(acceptedAccessoryDeletions == 1 && !app.AccessorySlot(1) && app.AccessorySlot(0) == abc,
          "the ordinary delete command removes only the selected FBX");
    std::vector<deformed_mesh_capture::Mesh> deleted;
    Check(!mesh_bake_cache::Has(fbx) && !mesh_bake_cache::Sample(fbx, 0, deleted, error) &&
          mesh_bake_cache::LastPlaybackFrame() < installedEnd,
          "the deleted FBX no longer contributes geometry or playback range to the live cache");
    writeFixture(fbxPath, "Invalid FBX after the initial import and reload\n");
    command(panel::kUndoButton);
    Check(app.AccessorySlot(1) == fbx && mesh_bake_cache::LastPlaybackFrame() == installedEnd,
          "ordinary undo restores the same FBX and its retimed range");
    checkSamples(2.0);
    command(panel::kRedoButton);
    Check(!app.AccessorySlot(1) && !mesh_bake_cache::Has(fbx) && mesh_bake_cache::LastPlaybackFrame() < installedEnd,
          "ordinary redo detaches the FBX after another render and subframe sample");

    const auto alembicSelection = SendDlgItemMessageW(window, panel::kAccessoryCombo, CB_SETCURSEL, abc->order, 0);
    Check(alembicSelection == abc->order && mesh_bake_cache::ActiveAt(abc, 0.0),
          "select the remaining Alembic geometry source");
    const auto checkAlembicDetached = [&](const char* reason) {
        Check(!app.AccessorySlot(0) && !app.AccessorySlot(1) && mesh_bake_cache::Empty() &&
              !mesh_bake_cache::ActiveAt(abc, 0.0) &&
              !mesh_bake_cache::Sample(abc, 0, deleted, error) && mesh_bake_cache::LastPlaybackFrame() == 0,
              reason);
    };
    const auto checkAlembicRestored = [&] {
        Check(app.AccessorySlot(0) == abc && !app.AccessorySlot(1) && mesh_bake_cache::ActiveAt(abc, 0.0),
              "ordinary undo restores the same Alembic object and its active cache");
        checkAlembicSamples(abc, 2.0);
    };
    deleteSelectedAccessory();
    Check(acceptedAccessoryDeletions == 2, "the ordinary delete command confirms Alembic deletion");
    checkAlembicDetached("deleting Alembic detaches its animated geometry");
    command(panel::kUndoButton);
    checkAlembicRestored();
    command(panel::kRedoButton);
    checkAlembicDetached("redo detaches Alembic again after sampling its restored geometry");
    command(panel::kUndoButton);
    checkAlembicRestored();

    command(panel::kUndoButton);
    checkSamples(2.0);
    writeFixture(abcPath, abcBytes);
    std::puts("PASS: FBX deletion, undo and redo preserve retimed subframe geometry without reopening the source");
    std::puts("PASS: Alembic deletion, undo and redo preserve retimed changing geometry from the saved cache");
}
