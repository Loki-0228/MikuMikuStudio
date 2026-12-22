#include "environment.hpp"

#define TINYEXR_IMPLEMENTATION
#include <tinyexr.h>

#include <map>
#include <string_view>

namespace environment_detail {
namespace {
struct ExrData {
    EXRHeader header{};
    EXRImage image{};
    ExrData() { InitEXRHeader(&header); InitEXRImage(&image); }
    ExrData(const ExrData&) = delete;
    ExrData& operator=(const ExrData&) = delete;
    ~ExrData() { FreeEXRImage(&image); FreeEXRHeader(&header); }
};

// Select a complete RGB triplet from a single layer, preferring unqualified channels.
std::array<int, 3> ColorChannels(EXRHeader& header) {
    struct Layer { int r = -1, g = -1, b = -1, y = -1; };
    std::map<std::string_view, Layer> layers;
    for (int i = 0; i < header.num_channels; ++i) {
        const auto& channel = header.channels[i];
        if (channel.x_sampling != 1 || channel.y_sampling != 1)
            throw std::runtime_error("Subsampled EXR channels are unsupported");
        if (channel.pixel_type == TINYEXR_PIXELTYPE_HALF)
            header.requested_pixel_types[i] = TINYEXR_PIXELTYPE_FLOAT;
        if (header.requested_pixel_types[i] != TINYEXR_PIXELTYPE_FLOAT) continue;
        const std::string_view name(channel.name);
        const auto split = name.rfind('.');
        const auto prefix = split == name.npos ? 0 : split + 1;
        if (name.size() != prefix + 1) continue;
        auto& layer = layers[name.substr(0, prefix)];
        switch (name.back()) {
        case 'r': case 'R': layer.r = i; break;
        case 'g': case 'G': layer.g = i; break;
        case 'b': case 'B': layer.b = i; break;
        case 'y': case 'Y': layer.y = i; break;
        }
    }
    for (const auto& [name, c] : layers)
        if (c.r >= 0 && c.g >= 0 && c.b >= 0) return {c.r, c.g, c.b};
    for (const auto& [name, c] : layers)
        if (c.y >= 0) return {c.y, c.y, c.y};
    throw std::runtime_error("EXR requires RGB or luminance channels");
}
} // namespace

EnvironmentImage ReadExr(std::istream& input) {
    // Inspect and decode the same bytes, preserving the Unicode path opened by the caller.
    input.seekg(0, std::ios::end);
    const std::streamoff length = input.tellg();
    if (length < 8 || length > (1LL << 30)) throw std::runtime_error("Invalid EXR size");
    std::vector<unsigned char> bytes(static_cast<size_t>(length));
    if (!input.seekg(0).read(reinterpret_cast<char*>(bytes.data()), length))
        throw std::runtime_error("Incomplete EXR file");
    ExrData data;
    EXRVersion version{};
    auto& header = data.header;
    if (ParseEXRVersionFromMemory(&version, bytes.data(), bytes.size()) != TINYEXR_SUCCESS ||
        version.multipart || version.non_image ||
        ParseEXRHeaderFromMemory(&header, &version, bytes.data(), bytes.size(), nullptr) != TINYEXR_SUCCESS)
        throw std::runtime_error("Invalid or unsupported EXR header");

    const auto& box = header.data_window;
    const int64_t width = int64_t(box.max_x) - box.min_x + 1;
    const int64_t height = int64_t(box.max_y) - box.min_y + 1;
    ValidateExtent(width, height);
    // TinyEXR decodes every channel, including unused passes and padded edge tiles.
    int64_t samples = width * height;
    if (header.tiled) {
        const int tw = header.tile_size_x, th = header.tile_size_y;
        if (tw <= 0 || th <= 0 || tw > 16384 || th > 16384)
            throw std::runtime_error("Invalid EXR tile dimensions");
        samples = ((width + tw - 1) / tw) * tw * ((height + th - 1) / th) * th;
    }
    if (header.num_channels <= 0 || header.num_channels > 64 || samples * header.num_channels > 8192LL * 4096 * 4)
        throw std::runtime_error("Oversized EXR channel data");
    const auto rgb = ColorChannels(header);
    auto& image = data.image;
    if (LoadEXRImageFromMemory(&image, &header, bytes.data(), bytes.size(), nullptr) != TINYEXR_SUCCESS ||
        image.width != width || image.height != height || image.num_channels != header.num_channels)
        throw std::runtime_error("Failed to decode EXR pixels");
    std::vector<unsigned char>().swap(bytes);
    auto output = Allocate(unsigned(width), unsigned(height));
    const auto copy = [&](unsigned char** planes, int left, int top, int w, int h, int stride) {
        if (!planes || !planes[rgb[0]] || !planes[rgb[1]] || !planes[rgb[2]])
            throw std::runtime_error("Incomplete EXR channels");
        const auto* r = reinterpret_cast<const float*>(planes[rgb[0]]);
        const auto* g = reinterpret_cast<const float*>(planes[rgb[1]]);
        const auto* b = reinterpret_cast<const float*>(planes[rgb[2]]);
        for (int y = 0; y < h; ++y) {
            auto* row = &output.pixels[size_t(top + y) * output.width + left];
            for (int x = 0; x < w; ++x) {
                const auto i = size_t(y) * stride + x;
                row[x] = {Radiance(r[i]), Radiance(g[i]), Radiance(b[i]), 0};
            }
        }
    };
    if (!header.tiled) {
        copy(image.images, 0, 0, image.width, image.height, image.width);
    } else {
        if (!image.tiles || !image.num_tiles) throw std::runtime_error("Empty EXR tile set");
        for (int i = 0; i < image.num_tiles; ++i) {
            const auto& tile = image.tiles[i];
            const auto left = int64_t(tile.offset_x) * header.tile_size_x;
            const auto top = int64_t(tile.offset_y) * header.tile_size_y;
            if (left < 0 || top < 0 || tile.width <= 0 || tile.height <= 0 ||
                tile.width > header.tile_size_x || tile.height > header.tile_size_y ||
                left + tile.width > width || top + tile.height > height)
                throw std::runtime_error("Invalid EXR tile bounds");
            copy(tile.images, int(left), int(top), tile.width, tile.height, header.tile_size_x);
        }
    }
    return output;
}
} // namespace environment_detail
