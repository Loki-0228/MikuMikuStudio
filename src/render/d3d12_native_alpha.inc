    // The scene index buffer must stay partitioned by material for shadows,
    // ray tracing and plugin lookups. Only the main color pass interleaves
    // ranges from those partitions, retaining the original vertex IDs.
    struct AlphaOrder {
        std::vector<dx12_detail::AlphaRange> ranges;
        std::vector<dx12_detail::AlphaRun> runs;
        std::vector<gpu::Bone> bones;
        std::array<float, 4> viewDepth{};
        uint64_t geometry = 0, indices = 0;
        TransparentSortPrecision precision = TransparentSortPrecision::Off;
        bool cross = false, valid = false;
        ComPtr<ID3D12Resource> readback;
    } alphaOrder;

    unsigned PrepareAlphaOrder(TransparentSortPrecision precision, bool cross, const D3DMATRIX& view,
                               bool additionalViews) {
        auto& plan = alphaOrder;
        if (plan.precision != precision || plan.cross != cross) plan.valid = false;
        plan.precision = precision;
        plan.cross = cross;
        if (precision == TransparentSortPrecision::Off) {
            plan.valid = false;
            plan.runs.clear();
            return 0;
        }
        std::vector<dx12_detail::AlphaRange> ranges;
        unsigned faces = 0;
        bool interleave = false;
        for (unsigned i = 0; i < draws.size(); ++i) {
            const auto& d = draws[i];
            if (!d.alpha || d.accessory || d.additive || d.carrierOnly || !d.count || d.materialAmbient[3] <= 0)
                continue;
            if (!ranges.empty() && (cross || ranges.back().object == d.modelSlot)) interleave = true;
            ranges.push_back({i, d.modelSlot, d.first, d.count});
            faces += d.count / 3;
        }
        if (!interleave) {
            plan.valid = false;
            plan.runs.clear();
            return 0;
        }
        const std::array<float, 4> depth{view._13, view._23, view._33, view._43};
        if (!additionalViews && plan.valid && deformerRanges.empty() && !simulatedGeometry &&
            plan.geometry == geometryRevision && plan.indices == indexRevision &&
            plan.viewDepth == depth &&
            plan.ranges == ranges && plan.bones.size() == packed.bones.size() &&
            (packed.bones.empty() || !std::memcmp(plan.bones.data(), packed.bones.data(),
                                                  packed.bones.size() * sizeof(gpu::Bone)))) return 0;
        plan.valid = false;
        plan.ranges = std::move(ranges);
        plan.runs.clear();
        plan.geometry = geometryRevision;
        plan.indices = indexRevision;
        plan.viewDepth = depth;
        return faces;
    }

    struct AlphaKey { float depth; unsigned ordinal; };
    static_assert(sizeof(AlphaKey) == 8);

    // Cross-material sorting uses the primary list. Acquire every optional
    // allocation before recording any work that references those resources.
    bool PrepareViewAlpha(Frame& frame, unsigned faces) {
        const auto bytes = UINT64(faces) * sizeof(AlphaKey);
        const auto count = frame.views.size() + 1;
        if (count > (SIZE_MAX - 65535) / bytes) return false;
        const auto scratch = std::max(1u, TransparentSortCapacity());
        try {
            for (auto& target : frame.views) {
                Buffer(target.indices, UINT64(indices.size()) * sizeof(std::uint32_t),
                    D3D12_HEAP_TYPE_DEFAULT, kSceneIndices, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
                Buffer(target.keys, (UINT64(scratch) + faces) * sizeof(AlphaKey), D3D12_HEAP_TYPE_DEFAULT,
                    D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
            }
            // Buffer resets its argument before growing. Preserve the main
            // viewport's existing readback if the larger allocation fails.
            auto candidate = alphaOrder.readback;
            if (Buffer(candidate, bytes * count, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST))
                alphaOrder.readback = std::move(candidate);
            return true;
        } catch (const std::runtime_error&) {
            Check12(Device()->GetDeviceRemovedReason(), "native camera device removed");
            return false;
        }
    }

    void RecordAlphaReadback(Frame& frame, unsigned scratch, unsigned faces, SceneViews* views,
                          const dx12_detail::ViewportMeshSource& mesh) {
        // The CPU chooses the pipeline for each run. Read only the GPU keys,
        // after post-skin deformers, never the full vertex or index buffers.
        auto& plan = alphaOrder;
        const auto bytes = size_t(faces) * sizeof(AlphaKey);
        const auto count = views ? views->cameras.size() + 1 : 1;
        if (count > (SIZE_MAX - 65535) / bytes) throw std::length_error("View depth key count");
        if (!views) Buffer(plan.readback, bytes, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
        const auto copyKeys = [&](ID3D12Resource* keys, size_t destination) {
            auto transition = Barrier(keys, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
            frame.list->ResourceBarrier(1, &transition);
            frame.list->CopyBufferRegion(plan.readback.Get(), destination, keys, size_t(scratch) * sizeof(AlphaKey), bytes);
            std::swap(transition.Transition.StateBefore, transition.Transition.StateAfter);
            frame.list->ResourceBarrier(1, &transition);
        };
        copyKeys(frame.sortKeys.Get(), 0);
        // Share the existing depth-key readback and wait. Each camera sorts
        // from author order, so exchanging two requests never changes either.
        for (size_t i = 1; i < count; ++i) {
            const auto& camera = views->cameras[i - 1];
            auto& target = frame.views[i - 1];
            const auto wv = ViewProduct(camera.world, camera.view);
            SortViewIndices(frame.list.Get(), target, mesh, wv, scratch, faces);
            copyKeys(target.keys.Get(), i * bytes);
        }
    }

    void FinishAlphaOrder(Frame& frame, unsigned faces, SceneViews* views) {
        auto& plan = alphaOrder;
        const auto bytes = size_t(faces) * sizeof(AlphaKey);
        const auto count = views ? views->cameras.size() + 1 : 1;
        std::vector<float> depths(faces);
        const D3D12_RANGE read{0, bytes * count}, noWrite{};
        void* data = nullptr;
        Check12(plan.readback->Map(0, &read, &data), "map transparent ordering");
        const auto* keys = static_cast<const AlphaKey*>(data);
        struct Unmap {
            ID3D12Resource* buffer;
            D3D12_RANGE range;
            ~Unmap() { buffer->Unmap(0, &range); }
        } unmap{plan.readback.Get(), noWrite};
        for (size_t image = 0; image < count; ++image) {
            for (unsigned i = 0; i < faces; ++i) depths[i] = keys[image * faces + i].depth;
            auto& runs = image ? frame.views[image - 1].runs : plan.runs;
            try {
                runs = dx12_detail::MergeAlphaRanges(plan.ranges, depths.data(), plan.precision, plan.cross);
            } catch (const std::bad_alloc&) {
                if (!image) throw;
                views->admitted = false;
                break;
            }
        }
        if (deformerRanges.empty() && !simulatedGeometry) {
            plan.bones = packed.bones;
            plan.valid = true;
        }
    }
