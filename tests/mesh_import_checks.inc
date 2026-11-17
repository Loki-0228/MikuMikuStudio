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
