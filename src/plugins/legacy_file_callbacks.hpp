#pragma once

#include "legacy_rewrite_owner.hpp"
#include <shellapi.h>
#include <io.h>
#include <array>
#include <functional>

namespace mikumikustudio::legacy_mmd_plugin::files {

// The SDK receives a host function, never an unguarded pointer to another DLL.
// Each operation pins its endpoints once, newest first. The single-client path
// does not allocate and a nested reset only changes subsequent operations.
enum class Entry : unsigned { Open, Read, Write, Close, CountDrop, QueryDrop, FinishDrop, Count };
using Owner = plugins::LegacyRewriteOwner;
struct Chain {
    Owner::Execution first;
    std::vector<Owner::Execution> rest;
    mutable bool failed = false;
    explicit operator bool() const noexcept { return first || failed; }
    bool Aborted() const noexcept;
};
struct Routes {
    struct Slot {
        void* owner;
        Owner::Target target;
    };
    std::array<std::vector<Slot>, static_cast<unsigned>(Entry::Count)> slots{};
    void* Bind(const Owner::Lease&, const char* module, const char* name, void* replacement, int ordinal);
    void Withdraw(void* owner) noexcept;
    Chain Enter(Entry, bool (*ready)(void*) = nullptr) const noexcept;
};

Chain Enter(Entry) noexcept;
void Failed(const Owner::Execution&) noexcept;
bool Cancelled(const Owner::Execution&) noexcept;

// Called on the session thread only. The host retains the private staging
// descriptor for extensions and atomic publication after a forwarded close.
enum class ProjectResult { Continue, Diverted, Failed };
ProjectResult WriteProject(const wchar_t* path, const unsigned char* bytes, size_t size,
                           const std::function<int()>& openStage);

// Legacy clients can expose a logical file through the host's Win32 calls
// without registering CRT endpoints. Never mix the two in a single operation.
class NativeInput {
    bool active_ = false;
public:
    enum class Kind { Model, Drop };
    NativeInput() = default;
    NativeInput(const NativeInput&) = delete;
    NativeInput& operator=(const NativeInput&) = delete;
    bool Begin(Kind kind) noexcept;
    bool Aborted() const noexcept;
    ~NativeInput();
};

class ModelInput {
    Chain open_, read_, close_;
    NativeInput operation_;
    HANDLE native_ = INVALID_HANDLE_VALUE;
    bool failed_ = false;
    struct Replay {};
    explicit ModelInput(Replay) noexcept : replay_(true) {}
    bool replay_ = false;
public:
    // A captured stream is still logical (strict reads, no geometry cache),
    // but its descriptor is now host owned. Do not acquire client callbacks.
    static ModelInput ForLoad(bool replay) noexcept {
        if (replay) return ModelInput(Replay{});
        return ModelInput();
    }
    ModelInput() noexcept : open_(Enter(Entry::Open)), read_(Enter(Entry::Read)), close_(Enter(Entry::Close)) {}
    enum class ProbeMode { Shared, Model, MissingModel };
    static bool Probe(const wchar_t* path, ProbeMode mode) noexcept;
    bool Routed() const noexcept { return open_ || read_ || close_ || native_ != INVALID_HANDLE_VALUE || replay_; }
    bool FailedRead() const noexcept { return failed_; }
    errno_t Open(int* fd, const wchar_t* path, int flags, int sharing, int mode) noexcept;
    // Offer a second source only before a parser has accepted a file format.
    // Never retry a registered callback or an already-routed stream.
    bool ReopenNative(int& fd, const wchar_t* path) noexcept;
    int Read(int fd, void* buffer, unsigned count) noexcept {
        if (!read_ && native_ == INVALID_HANDLE_VALUE) return _read(fd, buffer, count);
        return ReadCallback(fd, buffer, count);
    }
    int Close(int fd) noexcept;
private:
    struct ProbeOnly {};
    explicit ModelInput(ProbeOnly) noexcept : open_(Enter(Entry::Open)), close_(Enter(Entry::Close)) {}
    errno_t OpenNative(int* fd, const wchar_t* path, int sharing) noexcept;
    errno_t OpenCrt(int* fd, const wchar_t* path, int flags, int sharing, int mode) noexcept;
    int ReadCallback(int fd, void* buffer, unsigned count) noexcept;
};

class Drop {
    HDROP handle_;
    NativeInput operation_;
    Chain count_, query_, finish_;
public:
    explicit Drop(HDROP handle) noexcept : handle_(handle), count_(Enter(Entry::CountDrop)),
        query_(Enter(Entry::QueryDrop)), finish_(Enter(Entry::FinishDrop)) {
        if (!count_ || !query_ || !finish_) operation_.Begin(NativeInput::Kind::Drop);
    }
    UINT Count() const noexcept;
    bool Aborted() const noexcept { return operation_.Aborted() || query_.Aborted() || count_.Aborted(); }
    UINT Path(UINT index, wchar_t* destination, UINT capacity) const noexcept;
    ~Drop();
    Drop(const Drop&) = delete;
    Drop& operator=(const Drop&) = delete;
};
}
