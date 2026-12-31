#pragma once
#include <dshow.h>
#include <dvdmedia.h>
#include <cstdint>
#include <limits>
#include <cstring>

// Raw formats accepted by VfW wrappers and DirectShow compressors. Source bytes
// are always the renderer's BGRA DIB; YUV samples are top-down irrespective of
// the sign of the original DIB height.
namespace dshow_pixels {
constexpr GUID rgb24 = {0xe436eb7d, 0x524f, 0x11ce, {0x9f, 0x53, 0x00, 0x20, 0xaf, 0x0b, 0xa7, 0x70}};
constexpr GUID rgb32 = {0xe436eb7e, 0x524f, 0x11ce, {0x9f, 0x53, 0x00, 0x20, 0xaf, 0x0b, 0xa7, 0x70}};
constexpr GUID videoInfo = {0x05589f80, 0xc356, 0x11ce, {0xbf, 0x01, 0x00, 0xaa, 0x00, 0x55, 0x59, 0x5a}};
constexpr DWORD Code(char a, char b, char c, char d) {
    return DWORD(a) | (DWORD(b) << 8) | (DWORD(c) << 16) | (DWORD(d) << 24);
}
constexpr DWORD yuy2 = Code('Y', 'U', 'Y', '2'), nv12 = Code('N', 'V', '1', '2'),
                yv24 = Code('Y', 'V', '2', '4');
constexpr DWORD p010 = Code('P', '0', '1', '0'), p210 = Code('P', '2', '1', '0');
constexpr DWORD b64a = Code('b', '6', '4', 'a');
inline GUID Subtype(DWORD code) {
    return {code, 0, 0x10, {0x80, 0, 0, 0xaa, 0, 0x38, 0x9b, 0x71}};
}
inline bool Format(AM_MEDIA_TYPE &type, const GUID &subtype) {
    if (!type.pbFormat || type.cbFormat != sizeof(VIDEOINFOHEADER) || type.formattype != videoInfo)
        return false;
    auto &b = reinterpret_cast<VIDEOINFOHEADER *>(type.pbFormat)->bmiHeader;
    if (b.biBitCount != 32 || b.biCompression != BI_RGB || b.biWidth <= 0 || !b.biHeight ||
        b.biHeight == (std::numeric_limits<LONG>::min)())
        return false;
    const LONG w = b.biWidth, h = b.biHeight < 0 ? -b.biHeight : b.biHeight;
    const auto pixels = static_cast<uint64_t>(w) * h;
    if (pixels > (std::numeric_limits<LONG>::max)() / 4)
        return false;
    DWORD size = 0, code = subtype.Data1;
    WORD bits = 0;
    if (subtype == rgb32) {
        type.subtype = subtype;
        return true;
    }
    if (subtype == rgb24) {
        bits = 24;
        code = BI_RGB;
        size = ((w * 3 + 3) & ~3) * h;
    } else if (subtype == Subtype(b64a)) {
        if (pixels > (std::numeric_limits<LONG>::max)() / 8)
            return false;
        bits = 64;
        size = static_cast<DWORD>(pixels * 8);
        b.biHeight = h;
    } else {
        if (subtype != Subtype(code))
            return false;
        if (code != yv24 && (w & 1))
            return false;
        if ((code == nv12 || code == p010) && (h & 1))
            return false;
        if (code == yuy2)
            bits = 16;
        else if (code == nv12)
            bits = 12;
        else if (code == yv24 || code == p010)
            bits = 24;
        else if (code == p210)
            bits = 32;
        else
            return false;
        size = static_cast<DWORD>(pixels * bits / 8);
        b.biHeight = h;
    }
    b.biBitCount = bits;
    b.biCompression = code;
    b.biSizeImage = size;
    type.lSampleSize = size;
    type.subtype = subtype;
    return true;
}
// The Pro FOURCCs do not identify a 709 matrix. Use the conventional
// untagged AVI matrix (601) unless the selected compressor specifies 709.
inline int Luma(int r, int g, int b, bool hd, bool wide) {
    const int y = hd ? 2126 * r + 7152 * g + 722 * b : 2990 * r + 5870 * g + 1140 * b;
    constexpr int denom = 255 * 10000;
    const int scale = wide ? 4 : 1;
    return 16 * scale + static_cast<int>((int64_t(y) * 219 * scale + denom / 2) / denom);
}
inline int Chroma(int r, int g, int b, int n, bool v, bool hd, bool wide) {
    const int kr = hd ? 2126 : 2990, kb = hd ? 722 : 1140, scale = wide ? 4 : 1;
    const int y = kr * r + (10000 - kr - kb) * g + kb * b;
    const int delta = (v ? r : b) * 10000 - y;
    const int denom = 255 * n * (10000 - (v ? kr : kb));
    return static_cast<int>((int64_t(128 * scale) * denom + int64_t(delta) * 112 * scale + denom / 2) /
                            denom);
}
inline void Put(BYTE *dest, int value, bool wide) {
    if (wide) {
        WORD word = static_cast<WORD>(value << 6);
        std::memcpy(dest, &word, sizeof(word));
    } else
        *dest = static_cast<BYTE>(value);
}
inline bool Convert(const BITMAPINFOHEADER &input, const BITMAPINFOHEADER &output, const BYTE *src, BYTE *dst,
                    LONG capacity, bool hd) {
    if (!src || !dst || capacity < 0 || static_cast<DWORD>(capacity) < output.biSizeImage)
        return false;
    const int w = input.biWidth, h = input.biHeight < 0 ? -input.biHeight : input.biHeight;
    const DWORD code = output.biCompression;
    if (code == b64a) {
        // QuickTime b64a: top-down, big-endian A16 R16 G16 B16.
        for (int y = 0; y < h; ++y) {
            const auto* row = src + size_t(input.biHeight > 0 ? h-1-y : y)*w*4;
            for (int x = 0; x < w; ++x, row += 4)
                for (int component = 3; component >= 0; --component) {
                    *dst++ = row[component];
                    *dst++ = row[component];
                }
        }
        return true;
    }
    if (code == BI_RGB) {
        if (output.biBitCount == 32) {
            std::memcpy(dst, src, output.biSizeImage);
            return true;
        }
        if (output.biBitCount != 24)
            return false;
        const int stride = (w * 3 + 3) & ~3;
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x)
                std::memcpy(dst + x * 3, src + x * 4, 3);
            std::memset(dst + w * 3, 0, stride - w * 3);
            src += w * 4;
            dst += stride;
        }
        return true;
    }
    const bool wide = code == p010 || code == p210;
    const int dx = code == yv24 ? 1 : 2, dy = (code == nv12 || code == p010) ? 2 : 1;
    const int bytes = wide ? 2 : 1;
    const size_t pixels = size_t(w) * h;
    for (int y = 0; y < h; y += dy) {
        for (int x = 0; x < w; x += dx) {
            int r = 0, g = 0, b = 0;
            for (int row = 0; row < dy; ++row) {
                const auto *in = src + size_t(input.biHeight > 0 ? h - 1 - y - row : y + row) * w * 4 + x * 4;
                for (int i = 0; i < dx; ++i, in += 4) {
                    r += in[2];
                    g += in[1];
                    b += in[0];
                    const size_t offset = size_t(y + row) * w + x + i;
                    Put(dst + offset * (code == yuy2 ? 2 : bytes), Luma(in[2], in[1], in[0], hd, wide), wide);
                }
            }
            const int u = Chroma(r, g, b, dx * dy, false, hd, wide),
                      v = Chroma(r, g, b, dx * dy, true, hd, wide);
            const size_t offset = size_t(y / dy) * w + x;
            if (code == yv24) {
                dst[pixels + offset] = static_cast<BYTE>(v);
                dst[pixels * 2 + offset] = static_cast<BYTE>(u);
            } else if (code == yuy2) {
                dst[offset * 2 + 1] = static_cast<BYTE>(u);
                dst[offset * 2 + 3] = static_cast<BYTE>(v);
            } else {
                auto *uv = dst + (pixels + offset) * bytes;
                Put(uv, u, wide);
                Put(uv + bytes, v, wide);
            }
        }
    }
    return true;
}
}
