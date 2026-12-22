#if MMD_ENABLE_DX12 && !MMD_ORIGINAL_PROFILE
void CheckViewAlpha(Host& host) {
    Check(!host.app->ModelSlot(0), "camera alpha fixture owns an empty model slot");
    const LayerProbe::FixtureEdit<TransparentSortPrecision> precision(
        host.app->TransparentMaterialSortPrecision(), TransparentSortPrecision::Off);
    const LayerProbe::FixtureEdit<bool> cross(host.app->TransparentSortCrossObjects(), false);
    std::array<mdl::ModelMaterialRecord, 2> materials{};
    Geometry geometry(host);
    geometry.Set(true, false);
    const auto authored = geometry.indices;
    // Red is authored first at z=.2, blue second at z=.8. Each material
    // contains a single face, so sorting within a material cannot fix overlap.
    for (unsigned c : {0u, 2u}) {
        auto& material = materials[c / 2];
        material.faceVertexCount = 3;
        material.toonReference = 0xff;
        material.diffuse[c] = material.ambient[c] = 1.f;
        material.diffuse[3] = .5f;
    }
    geometry.record->materials = materials.data();
    geometry.record->materialCount = unsigned(materials.size());

    std::array<D3D12SceneView, 2> cameras{};
    for (unsigned i = 0; i < cameras.size(); ++i) {
        auto& camera = cameras[i];
        camera.id = i + 1;
        camera.width = 64;
        camera.height = 48;
        std::copy_n(host.World(), 16, camera.world);
        std::copy_n(host.World(), 16, camera.view);
        std::copy_n(host.World(), 16, camera.projection);
        camera.eye = {0.f, 0.f, -2.f, 30.f, true};
    }
    cameras[1].view[10] = -1.f;
    cameras[1].view[14] = 1.f;
    D3D12SceneCapture output;
    struct Probe {
        std::array<LayerProbe::CameraRow, 2> rows{};
        const D3D12SceneCapture* previous = nullptr;
        unsigned calls = 0;
    };
    const auto collect = [](void* user, const D3D12SceneImage& image) {
        auto& probe = *static_cast<Probe*>(user);
        ++probe.calls;
        auto& rows = probe.rows;
        if (!image.id || image.id > rows.size()) return false;
        if (probe.previous) {
            const auto& old = *probe.previous->images[image.id - 1];
            if (old.id != image.id || old.deviceGeneration != image.deviceGeneration ||
                image.frameSerial <= old.frameSerial || !image.previousColor ||
                image.previousColor != old.ReadyColor(image.deviceGeneration) ||
                !image.previousWorldViewProjection ||
                !std::equal(old.worldViewProjection.begin(), old.worldViewProjection.end(),
                            image.previousWorldViewProjection)) return false;
        }
        rows[image.id - 1].Record(image, image.color, image.worldViewProjection);
        return true;
    };
    const auto draw = [&](TransparentSortPrecision tier, bool recovering = false) {
        host.app->TransparentMaterialSortPrecision() = tier;
        const SettingsSnapshot settings(*host.app);
        Probe probe{};
        if (recovering) probe.previous = &output;
        const bool accepted = RenderD3D12SceneViews(host.app.get(), host.World(), cameras.data(), cameras.size(),
                                                     collect, &probe, &output);
        if (!WaitD3D12Native() || !accepted) throw std::runtime_error(D3D12NativeStatus());
        settings.Verify(*host.app);
        Check(geometry.indices == authored, "per-view ordering preserves the PMD index stream");
        Check(output.images.size() == cameras.size(), "both camera leases publish together");
        const auto& rows = probe.rows;
        Check(rows[0].pixels && rows[1].pixels && rows[0].serial == rows[1].serial &&
              rows[0].generation == rows[1].generation, "both depth orders use one GPU frame");
        for (const auto& camera : cameras) {
            const auto row = rows[camera.id - 1].Read();
            const auto pixel = row[row.size() / 2];
            const bool redNear = camera.view[10] > 0;
            // Over black, the nearest half-opacity layer contributes 1/2
            // and the far layer 1/4 unless rejected by authored depth writes.
            const int red = redNear ? 128 : 64;
            const int blue = redNear ? (tier == TransparentSortPrecision::Off ? 0 : 64) : 128;
            std::printf("camera alpha id=%llu tier=%u redNear=%d rgb=%06lx\n",
                        static_cast<unsigned long long>(camera.id), unsigned(tier), int(redNear), pixel & 0xffffff);
            Check(std::abs(int((pixel >> 16) & 255) - red) <= 2 && ((pixel >> 8) & 255) <= 2 &&
                  std::abs(int(pixel & 255) - blue) <= 2,
                  "each camera blends both materials far first when sorted and preserves author order when disabled");
        }
    };
    for (auto& camera : cameras) camera.maximumSortBytes = 0;
    draw(TransparentSortPrecision::Off);
    // Six 32-bit indices, one scratch key, two merge keys and two readback keys.
    constexpr std::uint64_t sortBytes = 6 * 4 + (1 + 2 + 2) * 8;
    for (auto& camera : cameras) camera.maximumSortBytes = sortBytes;
    draw(TransparentSortPrecision::Standard);
    for (const auto budget : {std::uint64_t(0), sortBytes - 1}) {
        const SettingsSnapshot settings(*host.app);
        const auto prior = output.images;
        cameras.back().maximumSortBytes = budget;
        cameras.back().view[12] += .125f;
        unsigned presents = 0;
        output.presentTestContext = &presents;
        output.presentFailureForTesting = [](void* context, unsigned) noexcept -> long {
            ++*static_cast<unsigned*>(context);
            return S_OK; // Observe the real primary Present without substituting its result.
        };
        Probe probe{};
        const bool accepted = RenderD3D12SceneViews(host.app.get(), host.World(), cameras.data(), cameras.size(),
                                                    collect, &probe, &output);
        output.presentFailureForTesting = nullptr;
        output.presentTestContext = nullptr;
        Check(WaitD3D12Native() && presents == 1 && !D3D12ViewportNeedsRetry(),
              "insufficient camera sort budget preserves the primary presentation");
        Check(!accepted && !probe.calls && output.images == prior && geometry.indices == authored,
              "one camera over budget rejects all auxiliary work and preserves published leases");
        settings.Verify(*host.app);
        cameras.back().maximumSortBytes = sortBytes;
        draw(TransparentSortPrecision::Standard, true);
    }
    cameras.back().view[12] = 0.f;
    std::puts("PASS DX12 camera sort budget, primary presentation and preserved camera history");
    std::swap(cameras[0].id, cameras[1].id);
    draw(TransparentSortPrecision::Standard);
    std::swap(cameras[0], cameras[1]);
    draw(TransparentSortPrecision::Maximum);
    for (auto& camera : cameras) camera.maximumSortBytes = 0;
    draw(TransparentSortPrecision::Off);
    std::puts("PASS DX12 opposite camera depths, per-view transparent material ordering and authored restoration");
}
#endif
