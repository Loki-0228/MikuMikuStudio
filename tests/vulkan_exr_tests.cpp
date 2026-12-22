#include "core/image_exr.hpp"
#include <tinyexr.h>

#include <charconv>
#include <iostream>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string_view>

using namespace mikumikustudio::core;

namespace {
using File = std::unique_ptr<std::FILE, int (*)(std::FILE*)>;

void Check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

struct Decoded {
    EXRHeader header{};
    EXRImage image{};
    Decoded() { InitEXRHeader(&header); InitEXRImage(&image); }
    Decoded(const Decoded&) = delete;
    Decoded& operator=(const Decoded&) = delete;
    ~Decoded() { FreeEXRImage(&image); FreeEXRHeader(&header); }
};

void Verify(std::FILE* in, int width, int height, const Image* reference = nullptr) {
    Check(in && std::fseek(in, 0, SEEK_END) == 0, "cannot open or seek EXR");
    const auto size = std::ftell(in);
    Check(size > 0 && std::fseek(in, 0, SEEK_SET) == 0, "invalid EXR size");
    std::vector<unsigned char> bytes(static_cast<std::size_t>(size));
    Check(std::fread(bytes.data(), 1, bytes.size(), in) == bytes.size(), "short EXR read");
    EXRVersion version{};
    Check(ParseEXRVersionFromMemory(&version, bytes.data(), bytes.size()) == TINYEXR_SUCCESS &&
          !version.multipart && !version.tiled && !version.non_image, "expected a single scanline EXR");
    Decoded decoded;
    auto& header = decoded.header;
    auto& image = decoded.image;
    Check(ParseEXRHeaderFromMemory(&header, &version, bytes.data(), bytes.size(), nullptr) == TINYEXR_SUCCESS,
          "cannot decode EXR header");
    for (const auto& window : {header.data_window, header.display_window})
        Check(window.min_x == 0 && window.min_y == 0 && window.max_x == width - 1 && window.max_y == height - 1,
              "wrong EXR dimensions");
    Check(header.num_channels == 5 && header.compression_type == TINYEXR_COMPRESSIONTYPE_ZIP,
          "unexpected EXR format");
    constexpr std::string_view names = "RGBAZ";
    std::array<const float*, 5> planes{};
    Check(LoadEXRImageFromMemory(&image, &header, bytes.data(), bytes.size(), nullptr) == TINYEXR_SUCCESS &&
          image.width == width && image.height == height && image.num_channels == 5, "cannot decode EXR");
    for (int i = 0; i < header.num_channels; ++i) {
        const auto& channel = header.channels[i];
        const auto c = names.find(channel.name[0]);
        Check(c != names.npos && !channel.name[1] && !planes[c] && image.images[i] &&
              header.pixel_types[i] == TINYEXR_PIXELTYPE_FLOAT && channel.x_sampling == 1 && channel.y_sampling == 1,
              "invalid EXR channel name, type or sampling");
        planes[c] = reinterpret_cast<const float*>(image.images[i]);
    }
    std::size_t coverage = 0, depthWrites = 0;
    for (std::size_t p = 0; p < std::size_t(width) * height; ++p) {
        coverage += planes[3][p] > 0;
        depthWrites += planes[4][p] < 1;
        for (std::size_t c = 0; c < planes.size(); ++c) {
            const float value = planes[c][p];
            Check(value >= 0 && value <= 1, "EXR channel outside [0,1]");
            if (c < 3) Check(value <= planes[3][p], "unassociated EXR color");
            if (reference)
                Check(value == (c == 4 ? reference->depth[p] : reference->rgba[4 * p + c] / 255.f),
                      "EXR channel value or row order changed");
        }
    }
    if (!reference) std::cout << "covered=" << coverage << " depth_pixels=" << depthWrites << '\n';
}

void RoundTrip(const Image& image) {
    File file(std::tmpfile(), std::fclose);
    Check(bool(file), "cannot create temporary EXR");
    WriteExr(file.get(), image);
    Verify(file.get(), image.width, image.height, &image);
}

void Rejections() {
    File file(std::tmpfile(), std::fclose);
    Check(bool(file), "cannot create scratch file");
    const auto reject = [](std::FILE* out, const Image& image) {
        try { WriteExr(out, image); }
        catch (const std::invalid_argument&) { return; }
        throw std::runtime_error("invalid EXR input accepted");
    };
    const Image pixel{1, 1, {15, 13, 3, 17}, {0.2f}};
    reject(nullptr, pixel);
    reject(file.get(), {0, 1, {}, {}});
    reject(file.get(), {1, 0, {}, {}});
    reject(file.get(), {UINT32_MAX, UINT32_MAX, {}, {}});
    reject(file.get(), {1, 1, {1, 2, 3}, {0}});
    reject(file.get(), {1, 1, pixel.rgba, {0, 1}});
    for (float z : {-0.01f, 1.01f, std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()})
        reject(file.get(), {1, 1, pixel.rgba, {z}});
    Check(std::ftell(file.get()) == 0, "invalid input wrote part of a file");
#ifdef __linux__
    File full(std::fopen("/dev/full", "wb"), std::fclose);
    Check(bool(full), "cannot open /dev/full");
    try { WriteExr(full.get(), pixel); }
    catch (const std::runtime_error&) {
        Check(std::ferror(full.get()) != 0, "unexpected EXR failure before write");
        return;
    }
    throw std::runtime_error("EXR write to full device succeeded");
#endif
}

int Dimension(std::string_view s) {
    int value = 0;
    const auto end = s.data() + s.size();
    const auto result = std::from_chars(s.data(), end, value);
    Check(result.ec == std::errc{} && result.ptr == end && value > 0, "invalid expected dimension");
    return value;
}
} // namespace

int main(int argc, char** argv) try {
    if (argc == 4) {
        File input(std::fopen(argv[1], "rb"), std::fclose);
        Verify(input.get(), Dimension(argv[2]), Dimension(argv[3]));
        std::cout << "PASS EXR dimensions and RGBAZ channels\n";
        return 0;
    }
    Check(argc == 1, "usage: vulkan_exr_tests [path width height]");
    RoundTrip({2, 2, {0, 0, 0, 0, 64, 13, 126, 128, 255, 15, 0, 255, 0, 1, 1, 1},
               {1.f, 0.1234567f, 0.f, 0.75f}});
    RoundTrip({3, 17, std::vector<std::uint8_t>(3 * 17 * 4), std::vector<float>(3 * 17, 1.f)});
    Rejections();
    std::cout << "PASS EXR premultiplied RGBA, device depth, transparent frame and rejection checks\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
