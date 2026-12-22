#pragma once
#include <array>
#include <cstdint>

namespace mikumikustudio {

// Render slots rotate per sample. Readback buffers rotate only when a complete
// output frame has been submitted, even for multi-sample export plugins.
template<class Storage>
class VideoReadbackQueue {
    struct Entry {
        Storage storage{};
        std::uint64_t fence = 0;
        unsigned output = 0;
    };
    std::array<Entry, 3> entries_{};
    unsigned head_ = 0, count_ = 0;
    unsigned Tail() const { return (head_ + count_) % entries_.size(); }
public:
    Storage* Writable() {
        return count_ == entries_.size() ? nullptr : &entries_[Tail()].storage;
    }
    void Submitted(std::uint64_t fence, unsigned output) {
        auto& entry = entries_[Tail()];
        entry.fence = fence;
        entry.output = output;
        ++count_;
    }
    // Keep the newest frame in flight. Block on an older frame only to make
    // room or flush the tail. A failed consumer never releases its buffer.
    template<class Consumer>
    bool Consume(bool drain, std::uint64_t completed, Consumer consume) {
        while (count_) {
            auto& entry = entries_[head_];
            if (!drain && (count_ == 1 || (count_ < entries_.size() && entry.fence > completed)))
                break;
            if (!consume(entry.storage, entry.fence, entry.output)) return false;
            head_ = (head_ + 1) % entries_.size();
            --count_;
        }
        return true;
    }
};
}
