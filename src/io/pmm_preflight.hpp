#pragma once

#include "pmm_read_buffer.hpp"
#include <algorithm>

namespace mikumikustudio::pmm_io {
// A strict, read-only pass over the descriptor the native loader will consume.
// Leave it at the original body offset, including on a declined resource picker.
class PreflightCursor {
    int fd_;
    std::int64_t start_, end_;
    ReadAhead buffer_;
    CheckedReads strict_;
    bool rewound_ = false;
public:
    explicit PreflightCursor(int fd)
        : fd_(fd), start_(Position(fd)), end_(_filelengthi64(fd)), buffer_(fd), strict_(fd) {
        if (start_ < 0 || end_ < start_) throw std::runtime_error("Cannot inspect PMM input");
    }
    ~PreflightCursor() {
        if (!rewound_) (void)Seek(fd_, start_, SEEK_SET);
    }
    void Rewind() {
        if (Seek(fd_, start_, SEEK_SET) != start_) throw std::runtime_error("Cannot rewind PMM input");
        rewound_ = true;
    }
    std::uint64_t Remaining() const {
        const auto offset = Position(fd_);
        if (offset < 0 || offset > end_) throw std::runtime_error("Invalid PMM read position");
        return static_cast<std::uint64_t>(end_ - offset);
    }
    void Skip(std::uint64_t bytes) {
        const auto remaining = Remaining();
        if (bytes > remaining) {
            throw ShortRead(Position(fd_), static_cast<unsigned>((std::min)(bytes, std::uint64_t(UINT_MAX))),
                            static_cast<int>((std::min)(remaining, std::uint64_t(INT_MAX))));
        }
        // Preserve read-ahead for nearby fields. A large, uninterpreted region
        // can be skipped using its already verified extent.
        unsigned char scratch[256];
        if (bytes <= sizeof scratch) Rd(fd_, scratch, static_cast<unsigned>(bytes));
        else if (Seek(fd_, static_cast<std::int64_t>(bytes), SEEK_CUR) < 0)
            throw std::runtime_error("Cannot advance PMM input");
    }
    template<class T> T Scalar() {
        T value{};
        Rd(fd_, &value, sizeof value);
        return value;
    }
};
}
