#include "image_exr.hpp"

#define TINYEXR_IMPLEMENTATION
#include <tinyexr.h>

#include <array>
#include <cstdlib>
#include <limits>
#include <memory>
#include <stdexcept>
#include <vector>

namespace mikumikustudio::core {

void WriteExr(std::FILE* out, const Image& image) {
    constexpr std::array<char, 5> names{'A', 'B', 'G', 'R', 'Z'};
    // TinyEXR ZIP packs 16 scanlines into a chunk with a signed byte count.
    constexpr auto pixelBytes = names.size() * sizeof(float);
    constexpr auto maxWidth = std::numeric_limits<int>::max() / (16 * pixelBytes);
    const auto pixels = std::uint64_t(image.width) * image.height;
    if (!out || !pixels || image.width > maxWidth || image.height > TINYEXR_DIMENSION_THRESHOLD ||
        pixels > std::numeric_limits<std::size_t>::max() / pixelBytes ||
        image.rgba.size() != pixels * 4 || image.depth.size() != pixels)
        throw std::invalid_argument("invalid EXR output, image dimensions or readback size");

    const auto count = static_cast<std::size_t>(pixels);
    std::vector<float> planes(count * names.size());
    for (std::size_t i = 0; i < count; ++i) {
        const float z = image.depth[i];
        if (!(z >= 0 && z <= 1)) throw std::invalid_argument("invalid EXR device depth");
        // scene.frag premultiplies before blending. Only unpack the UNORM values.
        for (std::size_t c = 0; c < 4; ++c)
            planes[c * count + i] = image.rgba[4 * i + (3 - c)] / 255.f;
        planes[4 * count + i] = z;
    }

    std::array<EXRChannelInfo, names.size()> channels{};
    std::array<int, names.size()> types{};
    std::array<unsigned char*, names.size()> data{};
    for (std::size_t c = 0; c < names.size(); ++c) {
        channels[c].name[0] = names[c];
        channels[c].x_sampling = channels[c].y_sampling = 1;
        types[c] = channels[c].pixel_type = TINYEXR_PIXELTYPE_FLOAT;
        data[c] = reinterpret_cast<unsigned char*>(planes.data() + c * count);
    }

    EXRHeader header;
    InitEXRHeader(&header);
    header.compression_type = TINYEXR_COMPRESSIONTYPE_ZIP;
    header.num_channels = static_cast<int>(names.size());
    header.channels = channels.data();
    header.pixel_types = header.requested_pixel_types = types.data();
    EXRImage exr;
    InitEXRImage(&exr);
    exr.width = static_cast<int>(image.width);
    exr.height = static_cast<int>(image.height);
    exr.num_channels = header.num_channels;
    exr.images = data.data();

    unsigned char* encoded = nullptr;
    const char* error = nullptr;
    const auto size = SaveEXRImageToMemory(&exr, &header, &encoded, &error);
    std::unique_ptr<unsigned char, decltype(&std::free)> bytes(encoded, std::free);
    std::unique_ptr<const char, decltype(&FreeEXRErrorMessage)> message(error, FreeEXRErrorMessage);
    if (message || !bytes || !size)
        throw std::runtime_error(message ? message.get() : "failed to encode EXR image");
    if (std::fwrite(bytes.get(), 1, size, out) != size || std::fflush(out) || std::ferror(out))
        throw std::runtime_error("failed to write EXR image");
}

} // namespace mikumikustudio::core
