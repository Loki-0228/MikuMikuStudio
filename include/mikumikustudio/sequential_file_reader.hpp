#pragma once
#include <algorithm>
#include <array>
#include <cerrno>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <io.h>

namespace mikumikustudio::fileio {
// Optional physical I/O for a single seekable descriptor. The caller retains
// the context through Close. An omitted operation uses the CRT directly.
struct DescriptorCallbacks {
    void* context = nullptr;
    int (*read)(void*, int, void*, unsigned) noexcept = nullptr;
    int (*close)(void*, int) noexcept = nullptr;
};
struct ReadStatistics {
    std::uint64_t requests=0, systemReads=0, bytes=0;
};
inline thread_local ReadStatistics readStatistics{};
// Test harnesses can compare identical parser code with buffering disabled.
inline thread_local bool bufferedReads=true;

// Owns one binary, seekable CRT descriptor from its current position onward.
// All reads and position queries must go through this object until Close().
// Bounded read-ahead avoids a syscall for every PMX scalar/index field.
class SequentialFileReader {
public:
    using ReadObserver = bool (*)(void*, const unsigned char*, unsigned) noexcept;

    explicit SequentialFileReader(int descriptor, const DescriptorCallbacks* callbacks = nullptr)
        : descriptor_(descriptor), buffered_(bufferedReads), position_(_telli64(descriptor)),
          callbacks_(callbacks ? *callbacks : DescriptorCallbacks{}) {}
    ~SequentialFileReader(){Close();}
    SequentialFileReader(const SequentialFileReader&)=delete;
    SequentialFileReader& operator=(const SequentialFileReader&)=delete;

    // Observe a contiguous run of bytes consumed by Read. Refills and Finish
    // report only consumed bytes. An incomplete read or seek invalidates the run.
    bool BeginReadObservation(ReadObserver observer, void* context) noexcept {
        if (!observer || observer_ || descriptor_ < 0 || position_ < 0) return false;
        observer_ = observer;
        observationContext_ = context;
        observedCursor_ = cursor_;
        observationFailed_ = false;
        return true;
    }
    bool FinishReadObservation() noexcept {
        if (!observer_) return false;
        if (buffered_) ObserveBuffer();
        CancelReadObservation();
        return !observationFailed_;
    }
    void CancelReadObservation() noexcept { observer_ = nullptr; }

    int Read(void* destination,unsigned count) {
        ++statistics_.requests;
        if(descriptor_<0){errno=EBADF;return -1;}
        if(!count)return 0;
        if(!destination||count>INT_MAX){observationFailed_=true;errno=EINVAL;return -1;}
        if(!buffered_) {
            const int result = ReadPhysical(destination, count);
            if(result>0){position_+=result;statistics_.bytes+=result;}
            if (result != static_cast<int>(count)) observationFailed_ = true;
            else Observe(static_cast<const unsigned char*>(destination), count);
            return result;
        }
        unsigned copied=0;
        while(copied<count) {
            if(cursor_==available_) {
                ObserveBuffer();
                const int result = ReadPhysical(buffer_.data(), static_cast<unsigned>(buffer_.size()));
                cursor_=available_=0;
                observedCursor_ = 0;
                if(result<=0){
                    observationFailed_ = true;
                    return copied?static_cast<int>(copied):result;
                }
                available_=static_cast<unsigned>(result);
            }
            const unsigned take=std::min(count-copied,available_-cursor_);
            std::memcpy(static_cast<char*>(destination)+copied,buffer_.data()+cursor_,take);
            cursor_+=take;copied+=take;position_+=take;statistics_.bytes+=take;
        }
        return static_cast<int>(copied);
    }
    std::int64_t Tell()const{return position_;}
    bool SeekAbsolute(std::int64_t position) {
        observationFailed_ = true;
        if(descriptor_<0){errno=EBADF;return false;}
        if(position<0){errno=EINVAL;return false;}
        const auto result=_lseeki64(descriptor_,position,SEEK_SET);
        if(result<0)return false;
        // A failed seek must leave the unread window available to the parser.
        position_=result;cursor_=available_=0;
        return true;
    }
    int Close() {
        CancelReadObservation();
        if(descriptor_<0)return 0;
        const int descriptor=descriptor_;descriptor_=-1;
        readStatistics.requests+=statistics_.requests;
        readStatistics.systemReads+=statistics_.systemReads;
        readStatistics.bytes+=statistics_.bytes;
        return callbacks_.close ? callbacks_.close(callbacks_.context, descriptor) : _close(descriptor);
    }
private:
    int ReadPhysical(void* destination, unsigned count) {
        ++statistics_.systemReads;
        if (!callbacks_.read) return _read(descriptor_, destination, count);
        const int result = callbacks_.read(callbacks_.context, descriptor_, destination, count);
        // Never publish a refill length outside the actual destination.
        if (result > static_cast<int>(count)) { errno = EIO; return -1; }
        return result;
    }
    void Observe(const unsigned char* bytes, unsigned count) noexcept {
        if (observer_ && !observationFailed_ && count)
            observationFailed_ = !observer_(observationContext_, bytes, count);
    }
    void ObserveBuffer() noexcept {
        if (observer_ && !observationFailed_)
            Observe(buffer_.data() + observedCursor_, cursor_ - observedCursor_);
    }

    int descriptor_;
    bool buffered_;
    std::int64_t position_;
    DescriptorCallbacks callbacks_;
    unsigned cursor_=0,available_=0;
    std::array<unsigned char,64*1024> buffer_;
    ReadStatistics statistics_{};
    ReadObserver observer_ = nullptr;
    void* observationContext_ = nullptr;
    unsigned observedCursor_ = 0;
    bool observationFailed_ = false;
};
}
