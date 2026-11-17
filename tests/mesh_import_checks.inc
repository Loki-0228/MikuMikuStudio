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
    LoadAccessoryFile(abcPath.c_str());
    LoadAccessoryFile(fbxPath.c_str());
    auto checkSamples = [&](double fbxScale) {
        auto* abc = app.AccessorySlot(0);
        auto* fbx = app.AccessorySlot(1);
        Check(abc && fbx, "production accessory import added both formats");
        Check(mesh_bake_cache::Has(abc) && mesh_bake_cache::Has(fbx), "imported projects own mesh cache samples");
        std::vector<deformed_mesh_capture::Mesh> sample;
        std::string error;
        for (int i = 0; i < 4; ++i) {
            Check(mesh_bake_cache::Sample(abc, i * fbxScale / 30.0, sample, error), "sample imported Alembic");
            const std::size_t corners[] = {3, 6, 0, 3};
            Check(sample.size() == 1 && sample.front().indices.size() == corners[i],
                  "sample retains changes in triangle count and disappearance");
            if (corners[i]) {
                Check(std::abs(sample.front().positions[0][0] - 5) < 1e-5, "parent transform is applied");
                Check(sample.front().uvs.size() == corners[i] && sample.front().uvs[1][0] == 1,
                      "face-varying UVs retain their corner mapping");
            }
        }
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
    };
    checkSamples(1.0);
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
    Check(app.state.lastRegisteredFrame >= 30, "timeline includes the imported mesh animation");
    std::filesystem::rename(abcPath, output / L"source-abc-moved.abc");
    std::size_t sidecars = 0;
    for (const auto& file : std::filesystem::directory_iterator(output))
        if (file.path().filename().wstring().find(L".mdsmesh.abc") != std::wstring::npos) ++sidecars;
    Check(sidecars == 1, "only the Alembic import writes a geometry sidecar");
    LoadSceneFile();
    checkSamples(2.0);
}
