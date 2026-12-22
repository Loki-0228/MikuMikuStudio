#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "legacy_file_callbacks.hpp"
#include <algorithm>
#include <cerrno>
#include <type_traits>
#include <cstring>
#include <utility>
#include <fcntl.h>
#include <share.h>
#include <sys/stat.h>

namespace mikumikustudio::legacy_mmd_plugin::files {
namespace {
bool OversizedRead(int result, int, void*, unsigned count) noexcept {
    return result >= 0 && static_cast<unsigned>(result) > count;
}

void ObserveOpen(void* owner, errno_t result, int* fd, const wchar_t*, int, int, int) noexcept;

// The original is callable repeatedly inside a hook. Restore the cursor on
// each return, including nested host operations on the same thread.
template<auto Original, int Failure, class Signature = decltype(Original)> struct Endpoint;
template<auto Original, int Failure, class R, class... Args>
struct Endpoint<Original, Failure, R(*)(Args...)> {
    struct Frame {
        const Chain& chain;
        size_t next = 0;
        Frame* previous = current;
        explicit Frame(const Chain& value) : chain(value) { current = this; }
        ~Frame() { current = previous; }
    };
    inline static thread_local Frame* current = nullptr;

    static R Next(Args... args) {
        auto* frame = current;
        if (!frame) return Original(args...);
        auto& chain = frame->chain;
        if (!chain.failed) {
            if (!chain.first || frame->next > chain.rest.size()) return Original(args...);
            const auto& call = frame->next ? chain.rest[frame->next - 1] : chain.first;
            ++frame->next;
            struct Restore { Frame* frame; ~Restore() { --frame->next; } } restore{frame};
            try {
                const auto function = reinterpret_cast<R(*)(Args...)>(call.Function());
                if constexpr (std::is_same_v<Endpoint, Endpoint<_read, -1>>) {
                    // Validate each reader against its own request. A forwarding
                    // caller must not be blamed for an invalid inner result.
                    const auto result = function(args...);
                    if (!chain.failed && OversizedRead(result, args...)) {
                        chain.failed = true;
                        Failed(call);
                    }
                    return chain.failed ? Failure : result;
                } else if constexpr (std::is_same_v<decltype(Original), decltype(&_wsopen_s)>) {
                    const auto result = function(args...);
                    ObserveOpen(call.Context(), result, args...);
                    return result;
                } else {
                    return function(args...);
                }
            } catch (...) {
                chain.failed = true;
                Failed(call);
            }
        }
        if constexpr (!std::is_void_v<R>) return static_cast<R>(Failure);
    }
    static R Call(const Chain& chain, Args... args) {
        Frame frame(chain);
        return Next(args...);
    }
};

// Only the public PMM path aliases the host's private stage. A plugin can
// also use its saved originals for independent files during the callback.
struct OutputScope {
    const wchar_t* path;
    const std::function<int()>& openStage;
    int* projectFd = nullptr;
    void* virtualOwner = nullptr;
    int stage = -1;
    int descriptor = -1;
    int alternate = -1;
    bool opening = true;
    bool closed = false;
    inline static thread_local OutputScope* current = nullptr;
    OutputScope* previous = current;
    OutputScope(const wchar_t* name, const std::function<int()>& open)
        : path(name), openStage(open) { current = this; }
    ~OutputScope() {
        current = previous;
        if (descriptor >= 0 && !closed) _close(descriptor);
    }
};
// A negative descriptor is meaningful only to the client that supplied it.
// Observe returns from the inside out. Other opens (e.g. for an auxiliary
// file) use a different output location and cannot claim this stream.
void ObserveOpen(void* owner, errno_t result, int* fd, const wchar_t*, int, int, int) noexcept {
    auto* output = OutputScope::current;
    if (output && output->opening && !output->virtualOwner && fd && fd == output->projectFd &&
        !result && *fd == -1) output->virtualOwner = owner;
}

Chain TakeOwner(Chain& chain, const void* owner) noexcept {
    if (chain.first.Context() == owner) return {std::move(chain.first)};
    for (auto& call : chain.rest)
        if (call.Context() == owner) return {std::move(call)};
    return {};
}

errno_t OpenFile(int* fd, const wchar_t* path, int flags, int sharing, int mode) {
    auto* output = OutputScope::current;
    if (output && path && (flags & (_O_WRONLY | _O_RDWR | _O_TRUNC | _O_CREAT))) {
        wchar_t absolute[MAX_PATH]{};
        const auto length = GetFullPathNameW(path, MAX_PATH, absolute, nullptr);
        if (!length || length >= MAX_PATH) return EINVAL;
        if (!_wcsicmp(output->path, absolute)) {
            if (!fd || !output->opening || output->stage >= 0) return EINVAL;
            try { output->stage = output->openStage(); }
            catch (...) { return EIO; }
            if (output->stage < 0) return EIO;
            *fd = output->descriptor = _dup(output->stage);
            return *fd >= 0 ? 0 : EIO;
        }
        const auto result = _wsopen_s(fd, path, flags, sharing, mode);
        if (!result && output->opening) output->alternate = *fd;
        return result;
    }
    return _wsopen_s(fd, path, flags, sharing, mode);
}
int WriteFileBytes(int fd, const void* buffer, unsigned count) {
    if (fd < 0) { errno = EBADF; return -1; }
    return _write(fd, buffer, count);
}
int CloseFile(int fd) {
    if (fd < 0) { errno = EBADF; return -1; }
    auto* output = OutputScope::current;
    if (output && output->alternate == fd) output->alternate = -1;
    if (output && output->descriptor == fd) {
        if (output->closed) { errno = EBADF; return -1; }
        output->closed = true;
    }
    return _close(fd);
}

using OpenRoute = Endpoint<OpenFile, EIO>;
using ReadRoute = Endpoint<_read, -1>;
using WriteRoute = Endpoint<WriteFileBytes, -1>;
using CloseRoute = Endpoint<CloseFile, -1>;
using CountRoute = Endpoint<DragQueryFileA, 0>;
using QueryRoute = Endpoint<DragQueryFileW, 0>;
using FinishRoute = Endpoint<DragFinish, 0>;
struct Contract {
    Entry entry;
    const char* module;
    const char* name;
    void* next;
};
const Contract contracts[] = {
    {Entry::Open, "msvcr90.dll", "_wsopen_s", reinterpret_cast<void*>(&OpenRoute::Next)},
    {Entry::Read, "msvcr90.dll", "_read", reinterpret_cast<void*>(&ReadRoute::Next)},
    {Entry::Write, "msvcr90.dll", "_write", reinterpret_cast<void*>(&WriteRoute::Next)},
    {Entry::Close, "msvcr90.dll", "_close", reinterpret_cast<void*>(&CloseRoute::Next)},
    {Entry::CountDrop, "shell32.dll", "DragQueryFileA", reinterpret_cast<void*>(&CountRoute::Next)},
    {Entry::QueryDrop, "shell32.dll", "DragQueryFileW", reinterpret_cast<void*>(&QueryRoute::Next)},
    {Entry::FinishDrop, "shell32.dll", "DragFinish", reinterpret_cast<void*>(&FinishRoute::Next)}
};
}

void* Routes::Bind(const Owner::Lease& caller, const char* module, const char* name,
                   void* replacement, int ordinal) {
    if (!caller || ordinal != -1 || !module || !name || !replacement) return nullptr;
    for (const auto& api : contracts) {
        if (std::strcmp(api.name, name) || _stricmp(api.module, module)) continue;
        auto& clients = slots[static_cast<unsigned>(api.entry)];
        auto own = std::find_if(clients.begin(), clients.end(),
            [&](const Slot& slot) { return slot.owner == caller.Context(); });
        if (replacement == api.next) {
            // The SDK can reset twice, once explicitly and again on destruction.
            if (own != clients.end()) clients.erase(own);
            return nullptr;
        }
        if (own != clients.end()) return nullptr;
        auto target = Owner::Capture(caller, replacement);
        if (!target) return nullptr;
        clients.push_back({caller.Context(), std::move(target)});
        return api.next;
    }
    return nullptr;
}

void Routes::Withdraw(void* owner) noexcept {
    for (auto& clients : slots)
        clients.erase(std::remove_if(clients.begin(), clients.end(),
            [owner](const Slot& slot) { return slot.target.Uses(owner); }), clients.end());
}

Chain Routes::Enter(Entry entry, bool (*ready)(void*)) const noexcept {
    Chain result;
    const auto& clients = slots[static_cast<unsigned>(entry)];
    try {
        for (auto it = clients.rbegin(); it != clients.rend(); ++it) {
            if (ready && !ready(it->owner)) continue;
            auto call = it->target.Enter();
            if (!call) continue;
            if (!result.first) result.first = std::move(call);
            else result.rest.push_back(std::move(call));
        }
    } catch (...) { result.failed = true; }
    return result;
}

bool Chain::Aborted() const noexcept {
    return failed || Cancelled(first) || std::any_of(rest.begin(), rest.end(), Cancelled);
}

ProjectResult WriteProject(const wchar_t* path, const unsigned char* bytes, size_t size,
                           const std::function<int()>& openStage) {
    const auto open = Enter(Entry::Open);
    auto writers = Enter(Entry::Write), closers = Enter(Entry::Close);
    if (!open && !writers && !closers) return ProjectResult::Continue;
    if (open.Aborted() || writers.Aborted() || closers.Aborted()) return ProjectResult::Failed;
    OutputScope output(path, openStage);
    int fd = -1;
    output.projectFd = &fd;
    const auto error = OpenRoute::Call(open, &fd, path, _O_WRONLY | _O_BINARY | _O_CREAT | _O_TRUNC,
                                       _SH_DENYNO, _S_IWRITE);
    output.opening = false;
    // An original open on a different file can be an auxiliary operation,
    // or a redirect if the client returns its still-open descriptor.
    if (fd >= 0 && fd == output.alternate && output.descriptor < 0) output.descriptor = fd;
    const bool virtualStream = fd == -1 && !error && output.virtualOwner && output.descriptor < 0;
    // Keep the other clients pinned until close. The ordinary descriptor
    // path retains the complete chain, including observers without a writer.
    const auto write = virtualStream ? TakeOwner(writers, output.virtualOwner) : std::move(writers);
    const auto close = virtualStream ? TakeOwner(closers, output.virtualOwner) : std::move(closers);
    if (!virtualStream && (fd < 0 || fd != output.descriptor || output.closed)) return ProjectResult::Failed;
    const auto aborted = [&] { return open.Aborted() || write.Aborted() || close.Aborted(); };
    bool ok = !error && !aborted() && (!virtualStream || (write && close));
    for (size_t offset = 0; ok && offset < size;) {
        const auto count = static_cast<unsigned>(std::min<size_t>(size - offset, 0x40000000));
        const auto written = WriteRoute::Call(write, fd, bytes + offset, count);
        ok = written == static_cast<int>(count) && !aborted();
        offset += count;
    }
    const int result = CloseRoute::Call(close, fd);
    if (!ok || result || aborted() || (!virtualStream && !output.closed)) return ProjectResult::Failed;
    if (virtualStream || output.stage < 0) return ProjectResult::Diverted;
    if (_telli64(output.stage) != static_cast<__int64>(size) ||
        _filelengthi64(output.stage) != static_cast<__int64>(size)) return ProjectResult::Failed;
    return ProjectResult::Continue;
}

namespace {
bool CloseNativeModel(HANDLE file) noexcept {
    try { return CloseHandle(file) != FALSE; }
    catch (...) { return false; } // Ownership may already have been consumed.
}

HANDLE OpenNativeModel(NativeInput& operation, const wchar_t* path, int sharing = _SH_DENYNO) noexcept {
    if (!path || !*path || !operation.Begin(NativeInput::Kind::Model)) return INVALID_HANDLE_VALUE;
    try {
        const DWORD share = sharing == _SH_DENYWR ? FILE_SHARE_READ : FILE_SHARE_READ | FILE_SHARE_WRITE;
        const auto file = CreateFileW(path, GENERIC_READ, share, nullptr,
                                      OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE || !operation.Aborted()) return file;
        CloseNativeModel(file);
    } catch (...) {}
    return INVALID_HANDLE_VALUE;
}
}

bool ModelInput::Probe(const wchar_t* path, ProbeMode mode) noexcept {
    // Existence checks never read. Acquire just the open/close pair and keep
    // both endpoints alive even if a callback withdraws itself during open.
    ModelInput probe(ProbeOnly{});
    if (mode != ProbeMode::MissingModel || probe.open_) {
        int fd = -1;
        const auto error = probe.OpenCrt(&fd, path, _O_BINARY, _SH_DENYNO, _S_IREAD);
        if (!error) return probe.Close(fd) == 0;
        if (mode == ProbeMode::Shared || error != ENOENT || probe.Routed()) return false;
    }
    const auto file = OpenNativeModel(probe.operation_, path);
    return file != INVALID_HANDLE_VALUE && CloseNativeModel(file) && !probe.operation_.Aborted();
}

errno_t ModelInput::Open(int* fd, const wchar_t* path, int flags, int sharing, int mode) noexcept {
    const auto error = OpenCrt(fd, path, flags, sharing, mode);
    if (error != ENOENT || Routed() || flags != _O_BINARY ||
        (sharing != _SH_DENYNO && sharing != _SH_DENYWR)) return error;
    return OpenNative(fd, path, sharing);
}

bool ModelInput::ReopenNative(int& fd, const wchar_t* path) noexcept {
    if (fd < 0 || Routed() || failed_) return false;
    if (Close(std::exchange(fd, -1))) return false;
    return OpenNative(&fd, path, _SH_DENYNO) == 0;
}

errno_t ModelInput::OpenNative(int* fd, const wchar_t* path, int sharing) noexcept {
    *fd = -1;
    const auto file = OpenNativeModel(operation_, path, sharing);
    if (file == INVALID_HANDLE_VALUE) return ENOENT;

    // PMX uses CRT tell/length on the same file position. Give it a real
    // descriptor while keeping the original handle for ReadFile/CloseHandle.
    HANDLE copy = nullptr;
    if (!DuplicateHandle(GetCurrentProcess(), file, GetCurrentProcess(), &copy, 0, FALSE, DUPLICATE_SAME_ACCESS)) {
        CloseNativeModel(file);
        return EIO;
    }
    *fd = _open_osfhandle(reinterpret_cast<intptr_t>(copy), _O_RDONLY | _O_BINARY | _O_NOINHERIT);
    if (*fd < 0) {
        CloseNativeModel(copy);
        CloseNativeModel(file);
        return EIO;
    }
    native_ = file;
    return 0;
}

errno_t ModelInput::OpenCrt(int* fd, const wchar_t* path, int flags, int sharing, int mode) noexcept {
    if (!open_) return _wsopen_s(fd, path, flags, sharing, mode);
    *fd = -1;
    const auto result = OpenRoute::Call(open_, fd, path, flags, sharing, mode);
    if (!result && *fd >= 0 && !open_.Aborted()) return 0;
    // No parser guard exists yet if the client opened the descriptor and
    // subsequently returned an error, threw or requested shutdown.
    if (*fd >= 0) Close(std::exchange(*fd, -1));
    return result ? result : EIO;
}
int ModelInput::ReadCallback(int fd, void* buffer, unsigned count) noexcept {
    if (!failed_ && native_ != INVALID_HANDLE_VALUE) {
        DWORD bytes = 0;
        try {
            if (count <= INT_MAX && !operation_.Aborted() && ReadFile(native_, buffer, count, &bytes, nullptr) &&
                bytes <= count && !operation_.Aborted()) return static_cast<int>(bytes);
        } catch (...) {}
        failed_ = true;
    }
    if (!failed_) {
        const int n = ReadRoute::Call(read_, fd, buffer, count);
        if (n >= 0 && !read_.Aborted()) return n;
        failed_ = true;
    }
    errno = EIO;
    return -1;
}
int ModelInput::Close(int fd) noexcept {
    if (native_ != INVALID_HANDLE_VALUE) {
        const auto result = _close(fd);
        const bool closed = CloseNativeModel(std::exchange(native_, INVALID_HANDLE_VALUE));
        if (!closed || result || operation_.Aborted()) { failed_ = true; return -1; }
        return 0;
    }
    if (!close_) return _close(fd);
    if (!CloseRoute::Call(close_, fd) && !close_.Aborted()) return 0;
    failed_ = true;
    return -1;
}

UINT Drop::Count() const noexcept {
    try {
        if (!count_) return DragQueryFileA(handle_, UINT(-1), nullptr, 0);
        return CountRoute::Call(count_, handle_, UINT(-1), nullptr, 0);
    } catch (...) { return 0; }
}
UINT Drop::Path(UINT index, wchar_t* destination, UINT capacity) const noexcept {
    if (Aborted()) return 0;
    try {
        if (!query_) return DragQueryFileW(handle_, index, destination, capacity);
        return QueryRoute::Call(query_, handle_, index, destination, capacity);
    } catch (...) { return 0; }
}
Drop::~Drop() {
    try {
        if (!finish_) { DragFinish(handle_); return; }
        FinishRoute::Call(finish_, handle_);
    } catch (...) {} // Ownership already transferred.
}
}
