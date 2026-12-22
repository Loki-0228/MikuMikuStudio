    // Included inside LayerProbe. Render the real primary and three cameras.
    // Only the failed Present return value is substituted, after submission.
    void CheckViewPresent(Host& host, PlaybackClocks& times, std::array<D3D12SceneView, 3> views) {
        for (auto& camera : views) camera.id += 10; // No history from the preceding camera tests.
        const auto step = fixture.PlaybackPhysicsClock().step;
        D3D12SceneCapture output;
        output.readback = true;
        struct Attempt {
            HRESULT result;
            unsigned calls = 0, cameras = 0;
            UINT flags = 0;
            std::array<CameraRow, 3> current, previous;
            std::array<ID3D12Resource*, 3> previousColor{};
        };
        const auto present = [](void* context, UINT flags) noexcept -> HRESULT {
            auto& attempt = *static_cast<Attempt*>(context);
            ++attempt.calls;
            attempt.flags = flags;
            return attempt.result;
        };
        const auto collect = [](void* context, const D3D12SceneImage& image) {
            auto& attempt = *static_cast<Attempt*>(context);
            const auto index = attempt.cameras++;
            if (index >= attempt.current.size() || bool(image.previousColor) != bool(image.previousWorldViewProjection))
                return false;
            attempt.current[index].Record(image, image.color, image.worldViewProjection);
            if (image.previousColor) {
                attempt.previousColor[index] = image.previousColor;
                attempt.previous[index].Record(image, image.previousColor, image.previousWorldViewProjection);
            }
            return true;
        };
        const auto draw = [&](double frame, HRESULT failure, bool expectHistory) {
            const auto before = output.images;
            std::array<std::vector<std::uint8_t>, 3> saved;
            for (size_t i = 0; i < before.size(); ++i)
                Check(before[i]->CopyBgra(saved[i]), "snapshot the last presented camera image");
            const auto seconds = frame / 30.;
            fixture.PlaybackCursorSeconds() = seconds;
            Attempt attempt{failure};
            const bool busy = failure == DXGI_ERROR_WAS_STILL_DRAWING;
            output.nonblocking = busy;
            output.presentFailureForTesting = present;
            output.presentTestContext = &attempt;
            bool accepted = false;
            const auto deadline = GetTickCount64() + 10000;
            for (;;) {
                times = {};
                accepted = RenderD3D12SceneViews(&fixture, host.World(), views.data(), views.size(),
                                                 collect, &attempt, &output);
                if (attempt.calls || accepted || !busy || !D3D12ViewportNeedsRetry()) break;
                // Interactive index/geometry preparation may yield before any
                // list is recorded. That is not the Present rejection under test.
                Check(!attempt.cameras && output.images == before && GetTickCount64() < deadline,
                      "deferred preparation must preserve camera outputs until submission");
                Sleep(1);
            }
            output.presentTestContext = nullptr;
            output.presentFailureForTesting = nullptr;
            output.nonblocking = false;
            if (attempt.calls != 1 || attempt.cameras != views.size())
                throw std::runtime_error(std::string("missing camera submission or Present: ") + D3D12NativeStatus());
            Check(attempt.flags == (busy ? DXGI_PRESENT_DO_NOT_WAIT : 0) &&
                  accepted == SUCCEEDED(failure) && D3D12ViewportNeedsRetry() == busy,
                  "only a nonblocking busy Present requests another frame");
            Check(times.deformer.Matches(12, seconds) && times.layer.Matches(12, seconds) &&
                  times.viewport.Matches(12, seconds) && fixture.CurrentFrame() == 71 &&
                  fixture.PlaybackPhysicsClock().step == step && fixture.PlaybackCursorSeconds() == seconds,
                  "a failed Present does not advance playback or replay the solver");
            if (FAILED(failure)) {
                Check(output.images == before, "a rejected Present cannot publish new external camera leases");
                for (size_t i = 0; i < views.size(); ++i) {
                    std::vector<std::uint8_t> bytes;
                    Check(output.images[i]->CopyBgra(bytes) && bytes == saved[i],
                          "a rejected Present leaves the previous leased image byte-for-byte intact");
                }
            }
            if (failure == E_FAIL) {
                Check(std::strstr(D3D12NativeStatus(), "native present: 0x80004005") != nullptr,
                      "hard Present failure reports the original HRESULT");
                return;
            }
            Check(WaitD3D12Native(), "wait for submitted camera lists including a rejected Present");
            for (size_t i = 0; i < views.size(); ++i) {
                const auto& current = attempt.current[i];
                const auto& previous = attempt.previous[i];
                Check(bool(previous.pixels) == expectHistory, "camera history follows successful Presents only");
                if (expectHistory) {
                    const auto& old = *before[i];
                    const auto row = previous.Read();
                    Check(current.generation == old.deviceGeneration && current.serial > old.frameSerial &&
                          attempt.previousColor[i] == old.ReadyColor(current.generation) &&
                          previous.matrix == old.worldViewProjection &&
                          !std::memcmp(row.data(), saved[i].data() + old.width * 4 * (old.height / 2), old.width * 4),
                          "history retains the exact last successful GPU image, matrix and pixels");
                    if (busy) Check(current.matrix != previous.matrix && current.Read() != row,
                                    "the rejected camera really rendered a distinct view before Present");
                } else if (!before.empty()) {
                    Check(current.generation != before[i]->deviceGeneration &&
                          !before[i]->ReadyColor(current.generation),
                          "the rebuilt renderer cannot borrow any previous-generation resource");
                }
                if (accepted) {
                    Check(output.images.size() == views.size() && output.images[i]->id == views[i].id &&
                          output.images[i]->frameSerial == current.serial &&
                          output.images[i]->deviceGeneration == current.generation &&
                          output.images[i]->worldViewProjection == current.matrix &&
                          output.images[i]->ReadyColor(current.generation),
                          "a successful Present publishes the new complete camera group");
                }
            }
        };
        draw(12.25, S_OK, false);
        for (auto& camera : views) camera.view[12] += .125f;
        draw(12.5, DXGI_ERROR_WAS_STILL_DRAWING, true);
        draw(12.5, S_OK, true);
        for (auto& camera : views) camera.view[12] -= .25f;
        draw(12.75, E_FAIL, true);
        draw(12.75, S_OK, false);
        draw(12.75, S_OK, true);
        std::puts("PASS DX12 multi-view Present rejection, history, unchanged leases and generation recovery");
    }
