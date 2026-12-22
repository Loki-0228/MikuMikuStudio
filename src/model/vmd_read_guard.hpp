#pragma once

#include "../core/vmd_bytes.hpp"
#include "mikumikustudio/original_import.hpp"
#include <io.h>

namespace mikumikustudio::vmd_read {

class Input : public ByteInput {
public:
    bool Load(int fd) {
        std::vector<std::uint8_t> bytes;
        const auto length = _filelengthi64(fd);
        if (length < 0 || static_cast<std::uint64_t>(length) > bytes.max_size()) return false;
        bytes.resize(static_cast<std::size_t>(length));
        std::size_t done = 0;
        while (done < bytes.size()) {
            const auto chunk = static_cast<unsigned>((std::min)(bytes.size() - done, std::size_t(1024 * 1024)));
            const int read = _read(fd, bytes.data() + done, chunk);
            if (read <= 0) return false;
            done += static_cast<std::size_t>(read);
        }
        return LoadBytes(std::move(bytes));
    }

    // Called only after Validate established all record boundaries. Inspect
    // every name before any key or undo record is applied to the scene.
    bool OriginalNamesFit() const {
        const auto name = [&](std::size_t offset, std::size_t size) {
            return original_import::Legacy(reinterpret_cast<const char*>(Data(offset)), size, size);
        };
        std::size_t at = 30, size = version == 1 ? 10 : 20;
        if (!name(at, size)) return false;
        at += size + 4;
        for (std::uint32_t i = 0; i < boneCount; ++i, at += 111)
            if (!name(at, 15)) return false;
        at += 4;
        for (std::uint32_t i = 0; i < morphCount; ++i, at += 23)
            if (!name(at, 15)) return false;
        if (displayOffset == absent) return true;
        at = displayOffset + 4;
        for (std::uint32_t i = 0; i < displayCount; ++i) {
            std::uint32_t count = 0;
            std::memcpy(&count, Data(at + 5), 4);
            at += 9;
            for (std::uint32_t j = 0; j < count; ++j, at += 21)
                if (!name(at, 20)) return false;
        }
        return true;
    }
};

} // namespace mikumikustudio::vmd_read
