#pragma once

#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

struct EnvironmentImage {
    unsigned width = 0, height = 0;
    std::vector<std::array<float, 4>> pixels;
};

inline EnvironmentImage LoadEnvironment(const std::filesystem::path& file) {
    if (!std::filesystem::exists(file)) return {};
    std::ifstream input(file, std::ios::binary);
    const auto line = [&] {
        std::string result;
        if (!std::getline(input, result)) throw std::runtime_error("Incomplete HDR header");
        if (!result.empty() && result.back() == '\r') result.pop_back();
        return result;
    };
    const auto signature = line();
    if (signature != "#?RADIANCE" && signature != "#?RGBE")
        throw std::runtime_error("Expected a Radiance RGBE file");
    bool rgbe = false;
    for (auto field = line(); !field.empty(); field = line())
        rgbe |= field == "FORMAT=32-bit_rle_rgbe";
    EnvironmentImage image;
    std::istringstream resolution(line());
    std::string yAxis, xAxis;
    if (!rgbe || !(resolution >> yAxis >> image.height >> xAxis >> image.width) ||
        yAxis != "-Y" || xAxis != "+X" || !image.width || !image.height ||
        image.width > 8192 || image.height > 4096)
        throw std::runtime_error("Unsupported HDR format or dimensions");

    const auto byte = [&]() -> unsigned char {
        const int value = input.get();
        if (value == EOF) throw std::runtime_error("Incomplete HDR scanline");
        return static_cast<unsigned char>(value);
    };
    using Rgbe = std::array<unsigned char, 4>;
    std::vector<Rgbe> row(image.width);
    image.pixels.resize(size_t(image.width) * image.height);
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
            row[0] = header;
            for (unsigned x = 1; x < image.width; ++x)
                row[x] = {byte(), byte(), byte(), byte()};
            for (const auto& pixel : row)
                if (pixel[0] == 1 && pixel[1] == 1 && pixel[2] == 1)
                    throw std::runtime_error("Legacy HDR run encoding is unsupported");
        }
        for (unsigned x = 0; x < image.width; ++x) {
            const auto& p = row[x];
            const float scale = p[3] ? std::ldexp(1.f, int(p[3]) - 136) : 0.f;
            image.pixels[size_t(y) * image.width + x] = {p[0] * scale, p[1] * scale, p[2] * scale, 0};
        }
    }
    return image;
}
