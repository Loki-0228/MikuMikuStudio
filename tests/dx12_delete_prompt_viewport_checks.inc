namespace dx12_delete_prompt {
std::filesystem::path captureDirectory;
HWND sceneWindow = nullptr;
bool modelFixture = false;
std::vector<unsigned char> baselineTriangle;

void Enable(MMDApp* app) {
    const bool warp = std::getenv("MMS_TEST_DELETE_DX12_WARP") != nullptr;
    std::printf("DX12 delete viewport adapter policy: %s\n", warp ? "WARP" : "main renderer");
    EnableD3D12Cpu(warp);
    EnableD3D12Native(true, true);
    app->state.blackBackgroundEnabled = 0;
}

void CheckCapture(MMDApp* app, const std::wstring& filename, bool dark, bool baseline = false) {
    const HWND current = FindWindowExW(app->MainWindow(), nullptr, viewport_presentation_windows::kNativeScene, nullptr);
    Check(sceneWindow && current == sceneWindow && IsWindowVisible(current),
          "keep the original native DX12 presentation child visible");
    const auto path = captureDirectory / filename;
    Check(ValidateD3D12Native(path.c_str()), "read back the submitted native DX12 frame");
    // The .hud.bmp contains the final display surface after composition.
    std::ifstream file(std::filesystem::path(path.wstring() + L".hud.bmp"), std::ios::binary);
    BITMAPFILEHEADER header{};
    BITMAPINFOHEADER info{};
    file.read(reinterpret_cast<char*>(&header), sizeof(header));
    file.read(reinterpret_cast<char*>(&info), sizeof(info));
    Check(file.good() && header.bfType == 0x4d42 && info.biWidth > 0 && info.biHeight < 0 &&
          info.biBitCount == 32 && info.biCompression == BI_RGB, "read a top-down BGRA swap-chain image");
    file.seekg(header.bfOffBits);
    const int width = info.biWidth, height = -info.biHeight;
    std::vector<unsigned char> row(size_t(width) * 4);
    std::vector<unsigned char> triangle;
    size_t matching = 0, sampled = 0;
    for (int y = 0; y < height; ++y) {
        file.read(reinterpret_cast<char*>(row.data()), row.size());
        if (y < height / 4 || y >= height * 3 / 4) continue;
        for (int x = width / 4; x < width * 3 / 4; ++x) {
            const auto* p = &row[size_t(x) * 4];
            matching += dark ? (std::max)({p[0], p[1], p[2]}) < 16 : (std::min)({p[0], p[1], p[2]}) > 239;
            // The PMX fixture has a blue triangle in the center, clear of the HUD.
            if (modelFixture && !dark) triangle.push_back(p[0] > (std::max)(p[1], p[2]) + 30);
            ++sampled;
        }
    }
    std::printf("DX12 %ls expected=%s matching=%zu sampled=%zu\n", filename.c_str(), dark ? "black" : "white", matching, sampled);
    Check(file.good() && sampled && matching > sampled / 2, "displayed pixels match this frame's clear color");
    if (modelFixture && !dark) {
        const size_t blue = std::count(triangle.begin(), triangle.end(), 1);
        std::printf("DX12 %ls blue model pixels=%zu\n", filename.c_str(), blue);
        Check(blue > sampled / 200, "the model's blue triangle is visible above the grid");
        if (baseline) {
            baselineTriangle = std::move(triangle);
        } else {
            Check(baselineTriangle.size() == sampled, "sample the same viewport region as the baseline");
            size_t overlap = 0;
            for (size_t i = 0; i < sampled; ++i) overlap += triangle[i] && baselineTriangle[i];
            const size_t original = std::count(baselineTriangle.begin(), baselineTriangle.end(), 1);
            Check(overlap > original * 9 / 10 && overlap > blue * 9 / 10,
                  "the triangle still covers the same part of the viewport");
        }
    }
}

void CaptureBaseline(MMDApp* app, const wchar_t* path) {
    captureDirectory = std::filesystem::path(path).parent_path();
    std::printf("DX12 delete viewport status: %s\n", D3D12NativeStatus());
    sceneWindow = FindWindowExW(app->MainWindow(), nullptr, viewport_presentation_windows::kNativeScene, nullptr);
    if (!sceneWindow) {
        const auto& actual = processor::ActualRenderer();
        std::printf("Main D3D9 ordinal=%u luid=%016llx name=%ls\n",
                    actual.adapterOrdinal, actual.adapterId, actual.adapterName.c_str());
        for (const auto& adapter : processor::RendererAdapters())
            std::printf("D3D9 ordinal=%u luid=%016llx name=%ls\n",
                        adapter.ordinal, adapter.adapterId, adapter.adapterName.c_str());
        for (const auto& adapter : processor::ComputeAdapters()) {
            std::printf("D3D12 luid=%016llx name=%ls\n", adapter.adapterId, adapter.adapterName.c_str());
            for (auto alias : adapter.aliases) std::printf("  alias=%016llx\n", alias);
        }
    }
    modelFixture = std::filesystem::path(path).extension() == L".pmx";
    CheckCapture(app, L"baseline.bmp", false, true);
}

}
