#include "environment.hpp"

#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

namespace {
namespace fs = std::filesystem;
using namespace std::string_view_literals;

void Check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

struct Fixtures {
    fs::path dir = fs::temp_directory_path() /
        (L"MMS-环境贴图-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));

    Fixtures() { Check(fs::create_directory(dir), "create fixture directory"); }
    ~Fixtures() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }

    fs::path Write(const wchar_t* name, std::string_view bytes) const {
        const auto file = dir / name;
        std::ofstream out(file, std::ios::binary);
        out.write(bytes.data(), std::streamsize(bytes.size()));
        out.close();
        Check(bool(out), "write fixture");
        return file;
    }
};

void CheckRgb(const EnvironmentImage& image, size_t index, float r, float g, float b, const char* message) {
    Check(image.pixels.size() == size_t(image.width) * image.height && index < image.pixels.size(), message);
    const auto& p = image.pixels[index];
    Check(std::abs(p[0] - r) < 0.00002f && std::abs(p[1] - g) < 0.00002f &&
          std::abs(p[2] - b) < 0.00002f, message);
}

void CheckRejected(const fs::path& path) {
    try { LoadEnvironment(path); }
    catch (const std::runtime_error&) { return; }
    throw std::runtime_error("accepted invalid environment");
}

// One uncompressed row, with channel planes in file order. The Windows
// x64 scalar representation matches OpenEXR's little-endian wire format.
template<class T>
std::string ExrRow(std::string_view names, const std::vector<T>& samples, bool tiled = false) {
    const auto bytes = [](auto value) { return std::string(reinterpret_cast<const char*>(&value), sizeof(value)); };
    std::string file = bytes(20000630u) + bytes(tiled ? 0x202u : 2u);
    const auto attribute = [&](const char* name, const char* type, std::string_view value) {
        file.append(name).push_back('\0');
        file.append(type).push_back('\0');
        file += bytes(uint32_t(value.size()));
        file.append(value);
    };
    std::string channels;
    for (char name : names) {
        channels += name;
        channels += '\0';
        channels += bytes(sizeof(T) == 2 ? 1u : 2u) + bytes(0u) + bytes(1u) + bytes(1u);
    }
    channels += '\0';
    const uint32_t width = uint32_t(samples.size() / names.size());
    const auto window = bytes(0u) + bytes(0u) + bytes(width - 1u) + bytes(0u);
    attribute("channels", "chlist", channels);
    attribute("compression", "compression", "\0"sv);
    attribute("dataWindow", "box2i", window);
    attribute("displayWindow", "box2i", window);
    attribute("lineOrder", "lineOrder", "\0"sv);
    attribute("pixelAspectRatio", "float", bytes(1.f));
    attribute("screenWindowCenter", "v2f", bytes(0.f) + bytes(0.f));
    attribute("screenWindowWidth", "float", bytes(1.f));
    if (tiled) attribute("tiles", "tiledesc", bytes(width + 1) + bytes(2u) + '\0');
    file += '\0';
    file += bytes(uint64_t(file.size() + sizeof(uint64_t)));
    const size_t size = samples.size() * sizeof(T);
    file += bytes(0u);
    if (tiled) file += bytes(0u) + bytes(0u) + bytes(0u); // tile Y, level X and level Y
    file += bytes(uint32_t(size));
    file.append(reinterpret_cast<const char*>(samples.data()), size);
    return file;
}

void CheckExr(const Fixtures& tmp) {
    const auto halfPath = tmp.Write(L"浮点全景.png", ExrRow<uint16_t>("ABGR", {
        0x3400, 0x0000, 0x3800, 0x4000, 0x3c00, 0x3400, 0x4400, 0x4200}));
    const auto rgba = LoadEnvironment(halfPath);
    Check(rgba.width == 2 && rgba.height == 1, "EXR dimensions");
    CheckRgb(rgba, 0, 4.f, 1.f, .5f, "EXR HALF channels");
    CheckRgb(rgba, 1, 3.f, .25f, 2.f, "EXR ignores transparent alpha");
    fs::resize_file(halfPath, fs::file_size(halfPath) - 1);
    CheckRejected(halfPath);

    constexpr float precise = 1.f + 1.f / 4096.f;
    const auto rgb = LoadEnvironment(tmp.Write(L"日光.exr",
        ExrRow<float>("BGR", {.375f, 2.f, .125f, .25f, precise, 8.f})));
    CheckRgb(rgb, 0, precise, .125f, .375f, "EXR FLOAT precision and linear RGB");
    CheckRgb(rgb, 1, 8.f, .25f, 2.f, "EXR FLOAT range");
    CheckRgb(LoadEnvironment(tmp.Write(L"灰度.exr", ExrRow<float>("Y", {3.5f}))),
             0, 3.5f, 3.5f, 3.5f, "EXR luminance");
    const auto tile = LoadEnvironment(tmp.Write(L"分块.exr",
        ExrRow<float>("BGR", {1.f, 2.f, 3.f, 4.f, 5.f, 6.f}, true)));
    Check(tile.width == 2 && tile.height == 1, "EXR edge tile dimensions");
    CheckRgb(tile, 1, 6.f, 4.f, 2.f, "EXR edge tile channels");
    CheckRejected(tmp.Write(L"oversized.exr", ExrRow<float>("Y", std::vector<float>(16385))));
}
}

int main() try {
    const Fixtures tmp;
    Check(LoadEnvironment(tmp.dir / L"missing.hdr").pixels.empty(), "missing optional environment");
    CheckExr(tmp);

    // A 1x1 PNG with straight RGBA (128,64,255,64), deliberately named .hdr.
    const auto png = tmp.Write(L"半透明.hdr",
        "\x89\x50\x4e\x47\x0d\x0a\x1a\x0a\x00\x00\x00\x0d\x49\x48\x44\x52"
        "\x00\x00\x00\x01\x00\x00\x00\x01\x08\x06\x00\x00\x00\x1f\x15\xc4"
        "\x89\x00\x00\x00\x0d\x49\x44\x41\x54\x78\x9c\x63\x68\x70\xf8\xef"
        "\x00\x00\x05\x03\x02\x00\xee\xb8\xac\x0e\x00\x00\x00\x00\x49\x45"
        "\x4e\x44\xae\x42\x60\x82"sv);
    CheckRgb(LoadEnvironment(png), 0, .2158605f, .05126946f, 1.f, "PNG sRGB or alpha");
    fs::resize_file(png, 24);
    CheckRejected(png);

    // Two different 16-bit values have the same high byte (0x8000 and 0x80ff).
    const auto png16 = tmp.Write(L"高精度.png",
        "\x89\x50\x4e\x47\x0d\x0a\x1a\x0a\x00\x00\x00\x0d\x49\x48\x44\x52"
        "\x00\x00\x00\x01\x00\x00\x00\x01\x10\x02\x00\x00\x00\xc0\xe7\x8f"
        "\x9d\x00\x00\x00\x0f\x49\x44\x41\x54\x78\x9c\x63\x68\x60\x68\xf8"
        "\xcf\xc5\x00\x00\x08\x18\x02\x0a\x22\x63\xca\x74\x00\x00\x00\x00"
        "\x49\x45\x4e\x44\xae\x42\x60\x82"sv);
    CheckRgb(LoadEnvironment(png16), 0, .2140482f, .21766745f, .00302346f, "16-bit PNG precision");

    const auto bmp = tmp.Write(L"普通图片.bmp",
        "BM\x3a\0\0\0\0\0\0\0\x36\0\0\0\x28\0\0\0\x01\0\0\0\x01\0\0\0\x01\0\x18\0"
        "\0\0\0\0\x04\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\xff\x80\0\0"sv);
    CheckRgb(LoadEnvironment(bmp), 0, 0.f, .2158605f, 1.f, "BMP BGR order");

    const auto hdr = tmp.Write(L"日光.hdr",
        "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 1 +X 8\n"
        "\x02\x02\x00\x08\x88\x80\x88\x40\x88\x20\x88\x82"sv);
    CheckRgb(LoadEnvironment(hdr), 7, 2.f, 1.f, .5f, "RGBE run and intensity");
    fs::resize_file(hdr, fs::file_size(hdr) - 1);
    CheckRejected(hdr);
    const auto reversed = LoadEnvironment(tmp.Write(L"旧式.rgbe",
        "#?RGBE\r\nFORMAT=32-bit_rle_rgbe\r\n\r\n+Y 2 -X 3\r\n"
        "\x80\0\0\x81\x01\x01\x01\x02"
        "\0\x80\0\x81\x01\x01\x01\x01\0\0\x80\x81"sv));
    CheckRgb(reversed, 0, 0, 0, 1, "RGBE reversed X");
    CheckRgb(reversed, 1, 0, 1, 0, "RGBE legacy run");
    CheckRgb(reversed, 3, 1, 0, 0, "RGBE reversed Y");
    CheckRejected(tmp.Write(L"invalid-run.hdr",
        "#?RGBE\nFORMAT=32-bit_rle_rgbe\n\n-Y 1 +X 3\n\x80\0\0\x81\x01\x01\x01\x03"sv));

    const auto pfm = LoadEnvironment(tmp.Write(L"纵向.pfm",
        "PF\n1 2\n-1.0\n"
        "\0\0\x80\x3f\0\0\0\x40\0\0\x80\x40"
        "\0\0\x40\x40\0\0\0\x3f\0\0\0\0"sv));
    Check(pfm.width == 1 && pfm.height == 2, "portrait dimensions");
    CheckRgb(pfm, 0, 3.f, .5f, 0.f, "PFM upper row");
    CheckRgb(pfm, 1, 1.f, 2.f, 4.f, "PFM lower row");
    CheckRgb(LoadEnvironment(tmp.Write(L"灰度.pfm", "Pf\n1 1\n1.0\n\x40\x60\0\0"sv)),
             0, 3.5f, 3.5f, 3.5f, "big-endian grayscale PFM");
    CheckRejected(tmp.Write(L"short.pfm", "PF\n1 1\n-1.0\n\0"sv));
    CheckRejected(tmp.Write(L"invalid.pfm", "Pf\n1 1\n-1.0\n\0\0\x80\x7f"sv));
    CheckRejected(tmp.Write(L"oversized.pfm", "PF\n16384 16384\n-1.0\n"sv));

    std::puts("Path tracing environment decoding passed");
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "Path tracing environment decoding failed: %s\n", error.what());
    return 1;
}
