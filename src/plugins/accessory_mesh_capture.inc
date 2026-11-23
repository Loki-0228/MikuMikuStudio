uint64_t AccessorySourceBytes(const mesh_data::Mesh& mesh) {
    using Budget = resource_budget::Collector;
    uint64_t bytes = sizeof(mesh) + 256;
    bytes = Budget::Sum(bytes, Budget::Product(mesh.vertices.capacity(), sizeof(mesh_data::Vertex)));
    bytes = Budget::Sum(bytes, Budget::Product(mesh.triangles.capacity(), sizeof(mesh_data::Triangle)));
    bytes = Budget::Sum(bytes, Budget::Product(mesh.materials.capacity(), sizeof(mesh_data::Material)));
    for (const auto& m : mesh.materials) {
        bytes = Budget::Sum(bytes, m.key.capacity() + m.name.capacity() + m.nameEn.capacity() + 3);
        const auto path = (m.texture.path.capacity() + m.sphere.path.capacity() + m.toon.path.capacity() + 3) * sizeof(wchar_t);
        bytes = Budget::Sum(bytes, path);
    }
    return bytes;
}

MmsResult CopyAccessoryGeometry(const mesh_data::Mesh& mesh, uint64_t limit, AccessoryMeshFrameData& data) {
    using Budget = resource_budget::Collector;
    const auto indexCount = Budget::Product(mesh.triangles.size(), 3);
    auto bytes = Budget::Product(mesh.vertices.size(), sizeof(MmsEvaluationMeshVertexV1));
    bytes = Budget::Sum(bytes, Budget::Product(indexCount, sizeof(uint32_t)));
    bytes = Budget::Sum(bytes, Budget::Product(mesh.materials.size(), sizeof(MmsEvaluationMeshMaterialV1) + sizeof(uint32_t)));
    if (bytes > limit || mesh.vertices.size() > UINT32_MAX || indexCount > UINT32_MAX ||
        mesh.materials.size() > UINT32_MAX) return MMS_E_MEMORY;
    data.vertices.resize(mesh.vertices.size());
    data.indices.resize(static_cast<std::size_t>(indexCount));
    data.materials.resize(mesh.materials.size());
    for (std::size_t i = 0; i < mesh.vertices.size(); ++i) {
        const auto& source = mesh.vertices[i];
        for (float n : source.position) if (!std::isfinite(n)) return MMS_E_FAILED;
        for (float n : source.normal) if (!std::isfinite(n)) return MMS_E_FAILED;
        for (float n : source.uv) if (!std::isfinite(n)) return MMS_E_FAILED;
        auto& v = data.vertices[i];
        v.h = Header<MmsEvaluationMeshVertexV1>();
        std::copy_n(source.position, 3, v.position);
        std::copy_n(source.normal, 3, v.normal);
        std::copy_n(source.uv, 2, v.uv);
    }
    for (const auto& tri : mesh.triangles) {
        if (tri.material >= data.materials.size()) return MMS_E_FAILED;
        for (auto v : tri.vertex) if (v >= mesh.vertices.size()) return MMS_E_FAILED;
        data.materials[tri.material].indexCount += 3;
    }
    std::vector<uint32_t> cursor(data.materials.size());
    uint32_t first = 0;
    for (std::size_t i = 0; i < data.materials.size(); ++i) {
        auto& row = data.materials[i];
        row.h = Header<MmsEvaluationMeshMaterialV1>();
        row.firstIndex = cursor[i] = first;
        first += row.indexCount;
    }
    for (const auto& tri : mesh.triangles) {
        auto& at = cursor[tri.material];
        std::copy_n(tri.vertex, 3, data.indices.data() + at);
        at += 3;
    }
    return MMS_OK;
}

MmsResult SampleFrozenAccessory(const mesh_data::Mesh& base, uint64_t baseBytes,
    const mesh_bake_cache::FrozenPlayback& playback, double seconds, const float* world,
    uint64_t limit, AccessoryMeshFrameData& out) {
    if (!playback) return CopyAccessoryGeometry(base, limit, out);
    mesh_data::Mesh geometry;
    {
        std::vector<deformed_mesh_capture::Mesh> samples;
        bool local = false;
        const auto sampled = playback(seconds, limit, local, samples);
        if (sampled == MMS_E_NOT_FOUND) return CopyAccessoryGeometry(base, limit, out);
        if (sampled != MMS_OK) return sampled;
        using Budget = resource_budget::Collector;
        auto bytes = baseBytes;
        std::size_t materialCount = base.materials.size();
        for (const auto& sample : samples) {
            bytes = Budget::Sum(bytes, Budget::Product(sample.positions.size(), sizeof(mesh_data::Vertex)));
            bytes = Budget::Sum(bytes, Budget::Product(sample.indices.size(), sizeof(mesh_data::Triangle)));
            materialCount = (std::max)(materialCount, std::size_t(native_mesh::BakedMaterialIndex(sample.name)) + 1);
        }
        bytes = Budget::Sum(bytes, Budget::Product(materialCount, sizeof(mesh_data::Material) + 128));
        if (bytes > limit) return MMS_E_MEMORY;
        geometry = base;
        native_mesh::ApplyBakedMeshSamples(samples, local, world, geometry);
    }
    return CopyAccessoryGeometry(geometry, limit, out);
}

MmsResult CaptureAccessoryGeometry(MMDApp& app, const mdl::AccessoryRecord& accessory,
    uint64_t limit, EvaluationData& data) {
    if (!accessory.mesh) return MMS_E_NOT_READY;
    if (data.retainedBytes > limit) return MMS_E_MEMORY;
    const uint64_t remaining = limit - data.retainedBytes;
    uint64_t playbackBytes = 0;
    mesh_bake_cache::FrozenPlayback playback;
    if (auto status = mesh_bake_cache::FreezeAccessoryPlayback(&accessory, remaining, playbackBytes,
        data.accessoryMeshCacheRevision, playback))
        return status;
    auto geometry = std::make_shared<const mesh_data::Mesh>(native_mesh::ReadAccessorySourceMesh(app, accessory,
        remaining - playbackBytes));
    const auto bytes = AccessorySourceBytes(*geometry);
    if (bytes > remaining - playbackBytes) return MMS_E_MEMORY;
    data.retainedBytes += bytes + playbackBytes;
    data.sampleAccessoryMesh = [geometry = std::move(geometry), playback = std::move(playback), bytes]
        (double seconds, const float* world, uint64_t cap, AccessoryMeshFrameData& out) {
        return SampleFrozenAccessory(*geometry, bytes, playback, seconds, world, cap, out);
    };
    return MMS_OK;
}
