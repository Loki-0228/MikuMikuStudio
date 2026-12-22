#pragma once

#include <Windows.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

struct EnvironmentImage {
    unsigned width = 0, height = 0;
    std::vector<std::array<float, 4>> pixels;
};

namespace environment_detail {

inline void ValidateExtent(uint64_t width, uint64_t height) {
    // Keep the 8K panorama budget, also allowing square and portrait textures.
    if (!width || !height || width > 16384 || height > 16384 || width * height > 8192u * 4096u)
        throw std::runtime_error("Invalid or oversized environment image");
}

EnvironmentImage ReadExr(std::istream& input);

inline EnvironmentImage Allocate(unsigned width, unsigned height) {
    ValidateExtent(width, height);
    EnvironmentImage image{width, height, {}};
    image.pixels.resize(size_t(width) * height);
    return image;
}

inline std::string HeaderLine(std::istream& input) {
    char line[4096];
    if (!input.getline(line, sizeof(line))) throw std::runtime_error("Invalid environment image header");
    std::string text(line);
    if (!text.empty() && text.back() == '\r') text.pop_back();
    return text;
}

inline EnvironmentImage ReadRgbe(std::istream& input) {
    const auto signature = HeaderLine(input);
    if (signature != "#?RADIANCE" && signature != "#?RGBE")
        throw std::runtime_error("Expected a Radiance RGBE file");
    bool rgbe = false;
    for (auto field = HeaderLine(input); !field.empty(); field = HeaderLine(input))
        rgbe |= field == "FORMAT=32-bit_rle_rgbe";
    std::istringstream resolution(HeaderLine(input));
    resolution.imbue(std::locale::classic());
    unsigned width, height;
    std::string yAxis, xAxis;
    if (!rgbe || !(resolution >> yAxis >> height >> xAxis >> width) ||
        (yAxis != "-Y" && yAxis != "+Y") || (xAxis != "+X" && xAxis != "-X"))
        throw std::runtime_error("Unsupported HDR format or dimensions");
    auto image = Allocate(width, height);
    const bool flipX = xAxis == "-X", flipY = yAxis == "+Y";

    const auto byte = [&]() -> unsigned char {
        const int value = input.get();
        if (value == EOF) throw std::runtime_error("Incomplete HDR scanline");
        return static_cast<unsigned char>(value);
    };
    using Rgbe = std::array<unsigned char, 4>;
    std::vector<Rgbe> row(image.width);
    for (unsigned y = 0; y < image.height; ++y) {
        const Rgbe header{byte(), byte(), byte(), byte()};
        if (image.width >= 8 && header[0] == 2 && header[1] == 2 && !(header[2] & 128)) {
            if ((unsigned(header[2]) << 8 | header[3]) != image.width)
                throw std::runtime_error("Invalid HDR scanline width");
            for (unsigned channel = 0; channel < 4; ++channel) {
                for (unsigned x = 0; x < image.width;) {
                    const unsigned packet = byte();
                    const bool repeated = packet > 128;
                    const unsigned count = repeated ? packet - 128 : packet;
                    if (!count || count > image.width - x)
                        throw std::runtime_error("Invalid HDR packet");
                    if (repeated) {
                        const auto value = byte();
                        for (unsigned i = 0; i < count; ++i) row[x++][channel] = value;
                    } else {
                        for (unsigned i = 0; i < count; ++i) row[x++][channel] = byte();
                    }
                }
            }
        } else {
            // Flat RGBE and legacy RLE share a stream. Consecutive markers encode
            // the repeat count in little-endian bytes, including zero low bytes.
            unsigned shift = 0;
            for (unsigned x = 0; x < width;) {
                const auto pixel = x ? Rgbe{byte(), byte(), byte(), byte()} : header;
                if (pixel[0] == 1 && pixel[1] == 1 && pixel[2] == 1) {
                    if (!x || shift >= 16) throw std::runtime_error("Invalid HDR repeat marker");
                    const unsigned count = unsigned(pixel[3]) << shift;
                    if (count > width - x) throw std::runtime_error("Invalid HDR repeat count");
                    std::fill_n(row.begin() + x, count, row[x - 1]);
                    x += count;
                    shift += 8;
                } else {
                    row[x++] = pixel;
                    shift = 0;
                }
            }
        }
        for (unsigned x = 0; x < image.width; ++x) {
            const auto& p = row[x];
            const float scale = p[3] ? std::ldexp(1.f, int(p[3]) - 136) : 0.f;
            const size_t index = size_t(flipY ? height - y - 1 : y) * width + (flipX ? width - x - 1 : x);
            image.pixels[index] = {p[0] * scale, p[1] * scale, p[2] * scale, 0};
        }
    }
    return image;
}

inline float Radiance(float value) {
    if (!std::isfinite(value)) throw std::runtime_error("Non-finite environment pixel");
    return std::max(value, 0.f);
}

inline EnvironmentImage ReadPfm(std::istream& input) {
    const auto signature = HeaderLine(input);
    std::istringstream dimensions(HeaderLine(input)), factor(HeaderLine(input));
    dimensions.imbue(std::locale::classic());
    factor.imbue(std::locale::classic());
    unsigned width, height;
    float scale;
    if ((signature != "PF" && signature != "Pf") || !(dimensions >> width >> height) ||
        !(factor >> scale) || !std::isfinite(scale) || scale == 0)
        throw std::runtime_error("Invalid PFM image");
    auto image = Allocate(width, height);
    const unsigned channels = signature == "PF" ? 3 : 1;
    const float gain = std::abs(scale);
    std::vector<float> row(size_t(width) * channels);
    // PFM stores the bottom scanline first. A positive scale denotes big endian samples.
    for (unsigned y = height; y-- > 0;) {
        if (!input.read(reinterpret_cast<char*>(row.data()), row.size() * sizeof(float)))
            throw std::runtime_error("Incomplete PFM scanline");
        for (float& sample : row) {
            if (scale > 0) {
                auto* bytes = reinterpret_cast<unsigned char*>(&sample);
                std::reverse(bytes, bytes + sizeof(float));
            }
            sample = Radiance(sample * gain);
        }
        for (unsigned x = 0; x < width; ++x) {
            const auto* src = &row[size_t(x) * channels];
            image.pixels[size_t(y) * width + x] = {src[0], src[channels == 1 ? 0 : 1], src[channels - 1], 0};
        }
    }
    return image;
}

template<class Sample>
inline void ReadSrgb(IWICBitmapSource* source, EnvironmentImage& image) {
    // WIC integer RGB is display encoded. Keep 16-bit PNG/TIFF precision through the transfer curve.
    static const auto linear = [] {
        const unsigned maximum = sizeof(Sample) == 1 ? 255 : 65535;
        std::vector<float> values(maximum + 1);
        for (unsigned i = 0; i <= maximum; ++i) {
            const float c = float(i) / maximum;
            values[i] = c <= .04045f ? c / 12.92f : std::pow((c + .055f) / 1.055f, 2.4f);
        }
        return values;
    }();
    std::vector<std::array<Sample, 4>> row(image.width);
    const UINT stride = UINT(image.width * sizeof(row[0]));
    for (unsigned y = 0; y < image.height; ++y) {
        WICRect rect{0, INT(y), INT(image.width), 1};
        if (FAILED(source->CopyPixels(&rect, stride, stride, reinterpret_cast<BYTE*>(row.data()))))
            throw std::runtime_error("Incomplete environment scanline");
        for (unsigned x = 0; x < image.width; ++x) {
            const auto& p = row[x];
            image.pixels[size_t(y) * image.width + x] = {linear[p[0]], linear[p[1]], linear[p[2]], 0};
        }
    }
}

inline EnvironmentImage ReadWic(const std::filesystem::path& file) {
    struct Apartment {
        HRESULT status = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        ~Apartment() { if (SUCCEEDED(status)) CoUninitialize(); }
    } apartment;
    // The settings dialog may run in an existing STA.
    if (FAILED(apartment.status) && apartment.status != RPC_E_CHANGED_MODE)
        throw std::runtime_error("Failed to initialize image decoder");

    using Microsoft::WRL::ComPtr;
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    WICPixelFormatGUID format{};
    UINT width, height;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) ||
        FAILED(factory->CreateDecoderFromFilename(file.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder)) ||
        FAILED(decoder->GetFrame(0, &frame)) || FAILED(frame->GetSize(&width, &height)) || FAILED(frame->GetPixelFormat(&format)))
        throw std::runtime_error("Unsupported environment image");

    auto image = Allocate(width, height);
    ComPtr<IWICComponentInfo> component;
    ComPtr<IWICPixelFormatInfo2> info;
    WICPixelFormatNumericRepresentation numeric{};
    UINT bits = 0, channels = 0;
    if (SUCCEEDED(factory->CreateComponentInfo(format, &component)) && SUCCEEDED(component.As(&info))) {
        info->GetNumericRepresentation(&numeric);
        info->GetBitsPerPixel(&bits);
        info->GetChannelCount(&channels);
    }
    const bool floating = numeric == WICPixelFormatNumericRepresentationFloat ||
        numeric == WICPixelFormatNumericRepresentationFixed || format == GUID_WICPixelFormat32bppRGBE;
    const bool highDepth = channels && bits > 8 * channels;
    const auto& target = floating ? GUID_WICPixelFormat128bppRGBAFloat :
                         highDepth ? GUID_WICPixelFormat64bppRGBA : GUID_WICPixelFormat32bppRGBA;
    ComPtr<IWICBitmapSource> source;
    if (FAILED(WICConvertBitmapSource(target, frame.Get(), &source)))
        throw std::runtime_error("Unsupported environment pixel format");
    if (floating) {
        const UINT stride = UINT(width * sizeof(image.pixels[0]));
        if (FAILED(source->CopyPixels(nullptr, stride, stride * height, reinterpret_cast<BYTE*>(image.pixels.data()))))
            throw std::runtime_error("Incomplete floating point environment image");
        for (auto& p : image.pixels) p = {Radiance(p[0]), Radiance(p[1]), Radiance(p[2]), 0};
    } else if (highDepth) {
        ReadSrgb<uint16_t>(source.Get(), image);
    } else {
        ReadSrgb<uint8_t>(source.Get(), image);
    }
    return image;
}

} // namespace environment_detail

inline EnvironmentImage LoadEnvironment(const std::filesystem::path& file) {
    if (!std::filesystem::exists(file)) return {};
    std::ifstream input(file, std::ios::binary);
    char magic[4];
    if (!input.read(magic, sizeof(magic)) || !input.seekg(0))
        throw std::runtime_error("Cannot read environment image");
    if (std::memcmp(magic, "\x76\x2f\x31\x01", 4) == 0) return environment_detail::ReadExr(input);
    if (magic[0] == '#' && magic[1] == '?') return environment_detail::ReadRgbe(input);
    if (magic[0] == 'P' && (magic[1] == 'F' || magic[1] == 'f')) return environment_detail::ReadPfm(input);
    input.close();
    return environment_detail::ReadWic(file);
}
