#include "legacy_file_callbacks.hpp"
#include "../../src/io/pmm_v1_model_shape.hpp"
#include <vector>
#include <cerrno>
#include <cstdio>
#include <cwchar>
#include <fcntl.h>
#include <share.h>
#include <stdexcept>
#include <sys/stat.h>

namespace files = mikumikustudio::legacy_mmd_plugin::files;
namespace {
void Check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

enum class Case {
    Normal, Withdraw, OpenError, OpenThrow, OpenCancel, OpenMissing,
    ReadThrow, ReadOversize, ReadNegative, ReadCancel, CloseThrow, CloseCancel
};
constexpr int flags = _O_RDONLY | _O_BINARY;

// Use NUL unless the reader needs a seekable descriptor for PMX.
struct Client {
    inline static Client* active = nullptr;
    files::Owner owner;
    files::Routes routes;
    Case scenario;
    const std::vector<unsigned char>* payload = nullptr;
    const wchar_t* backing = nullptr;
    Client* forwarder = nullptr;
    std::vector<unsigned> requests;
    size_t position = 0;
    decltype(&_wsopen_s) open = nullptr;
    decltype(&_read) read = nullptr;
    decltype(&_close) close = nullptr;
    int fd = -1;
    unsigned opens = 0, reads = 0, closes = 0, failures = 0;
    unsigned readLeases = 0, nativeAttempts = 0;
    bool cancelled = false, badArguments = false, nativeStream = false;

    explicit Client(Case test) : scenario(test) {
        owner.Bind(this, {GetModuleHandleW(nullptr)}, nullptr, 0);
        auto lease = files::Owner::Acquire(reinterpret_cast<const void*>(&Open), this);
        Check(lease && lease.Context() == this, "caller must belong to this executable");
        open = reinterpret_cast<decltype(open)>(routes.Bind(lease, "msvcr90.dll", "_wsopen_s", reinterpret_cast<void*>(&Open), -1));
        read = reinterpret_cast<decltype(read)>(routes.Bind(lease, "msvcr90.dll", "_read", reinterpret_cast<void*>(&Read), -1));
        close = reinterpret_cast<decltype(close)>(routes.Bind(lease, "msvcr90.dll", "_close", reinterpret_cast<void*>(&Close), -1));
        Check(open && read && close, "host did not return all three original CRT entries");
        active = this;
    }
    ~Client() {
        active = nullptr;
        if (fd >= 0) _close(fd);
    }

    static errno_t __cdecl Open(int* output, const wchar_t* name, int mode, int share, int access) {
        auto& c = *active;
        ++c.opens;
        if (!output || !name || std::wcscmp(name, L"NUL") || mode != flags ||
            share != _SH_DENYNO || access != _S_IREAD || c.fd >= 0) {
            c.badArguments = true;
            return EINVAL;
        }
        const auto result = c.open(output, c.backing ? c.backing : name, mode, share, access);
        if (result) return result;
        c.fd = *output;
        if (c.scenario == Case::OpenMissing) return ENOENT;
        if (c.scenario == Case::OpenError) return EACCES;
        if (c.scenario == Case::OpenThrow) throw std::runtime_error("open after allocation");
        if (c.scenario == Case::OpenCancel) c.cancelled = true;
        return 0;
    }
    static int __cdecl Forward(int fd, void* buffer, unsigned count) {
        auto& outer = *active->forwarder;
        ++outer.reads;
        return outer.read(fd, buffer, count);
    }
    static int __cdecl Read(int descriptor, void* buffer, unsigned count) {
        auto& c = *active;
        ++c.reads;
        if (descriptor < 0 || descriptor != c.fd || !buffer || (!c.payload && count != 1)) {
            c.badArguments = true;
            return -1;
        }
        if (c.scenario == Case::ReadThrow) throw std::runtime_error("read");
        if (c.scenario == Case::ReadOversize) return int(count + 1);
        if (c.scenario == Case::ReadNegative) return -1;
        if (c.scenario == Case::ReadCancel) c.cancelled = true;
        if (c.payload) {
            c.requests.push_back(count);
            const size_t n = (std::min)(size_t(count), c.payload->size() - c.position);
            if (c.backing && _lseeki64(descriptor, n, SEEK_CUR) < 0) return -1;
            if (n) std::memcpy(buffer, c.payload->data() + c.position, n);
            c.position += n;
            return static_cast<int>(n);
        }
        if (c.read(descriptor, buffer, count) != 0) return -1;
        *static_cast<char*>(buffer) = 'M';
        return 1;
    }
    static int __cdecl Close(int descriptor) {
        auto& c = *active;
        ++c.closes;
        if (descriptor < 0 || descriptor != c.fd) {
            c.badArguments = true;
            return -1;
        }
        const int result = c.close(descriptor);
        if (!result) c.fd = -1;
        if (c.scenario == Case::CloseCancel) c.cancelled = true;
        if (c.scenario == Case::CloseThrow) throw std::runtime_error("close after release");
        return result;
    }
};
}

namespace mikumikustudio::legacy_mmd_plugin::files {
NativeInput::~NativeInput() = default;
bool NativeInput::Aborted() const noexcept { return false; }
bool NativeInput::Begin(Kind) noexcept {
    ++Client::active->nativeAttempts;
    return Client::active->nativeStream;
}
Chain Enter(Entry entry) noexcept {
    if (entry == Entry::Read) ++Client::active->readLeases;
    return Client::active->routes.Enter(entry);
}
void Failed(const Owner::Execution& call) noexcept {
    auto& client = *static_cast<Client*>(call.Context());
    ++client.failures;
    Client::active->routes.Withdraw(&client);
}
bool Cancelled(const Owner::Execution& call) noexcept {
    return call && static_cast<Client*>(call.Context())->cancelled;
}
}

namespace {
void CheckProbe(Case test, files::ModelInput::ProbeMode mode) {
    Client client(test);
    const bool ok = files::ModelInput::Probe(L"NUL", mode);
    Check(ok == (test == Case::Normal), "probe accepted a failed open or close");
    Check(!client.readLeases && !client.reads && !client.badArguments &&
          client.opens == 1 && client.closes == 1 && client.fd == -1 && client.owner.Retire(),
          "probe retained a reader, descriptor or lease");
    Check(!client.nativeAttempts, "a rejected SDK probe must not fall through to Win32");
}

void CheckDefaultInput() {
    files::ModelInput input;
    int fd = -1;
    Check(!input.Routed() && input.Open(&fd, L"NUL", flags, _SH_DENYNO, _S_IREAD) == 0,
          "new stream did not use the default CRT after withdrawal");
    char byte = 0;
    const int n = input.Read(fd, &byte, 1);
    Check(input.Close(fd) == 0 && n == 0 && !byte && !input.FailedRead(), "default NUL input or EOF");
}

void CheckNativeInput() {
    Client client(Case::Normal);
    client.routes.Withdraw(&client);
    using Mode = files::ModelInput::ProbeMode;
    CheckDefaultInput();
    Check(!files::ModelInput::Probe(L"NUL", Mode::MissingModel), "no missing-path provider");
    client.nativeStream = true;
    client.nativeAttempts = 0;
    Check(files::ModelInput::Probe(L"NUL", Mode::Shared) && !client.nativeAttempts,
          "shared probes never enter a native model stream");
    Check(files::ModelInput::Probe(L"NUL", Mode::Model) &&
          files::ModelInput::Probe(L"NUL", Mode::MissingModel) && client.nativeAttempts == 1,
          "only a missing model needs a native existence check");
    files::ModelInput input;
    int fd = -1;
    Check(input.Open(&fd, L"NUL", flags, _SH_DENYNO, _S_IREAD) == 0 && !input.Routed() &&
          client.nativeAttempts == 1, "physical input retains its cacheable reader");
    Check(input.ReopenNative(fd, L"NUL") && input.Routed() &&
          client.nativeAttempts == 2, "an existing path can also offer a native stream");
    const int nativeFd = fd;
    Check(!input.ReopenNative(fd, L"NUL") && fd == nativeFd && client.nativeAttempts == 2,
          "native input cannot be retried or replaced");
    char byte = 0;
    Check(input.Read(fd, &byte, 1) == 0 && input.Close(fd) == 0 && !input.FailedRead(),
          "native model descriptor and original handle close together");
}

void CheckReadAttribution() {
    Client inner(Case::ReadOversize), outer(Case::Normal);
    Client::active = &inner;
    inner.forwarder = &outer;
    {
        auto lease = files::Owner::Acquire(reinterpret_cast<const void*>(&Client::Forward), &outer);
        Check(lease && lease.Context() == &outer, "outer client lease");
        outer.read = reinterpret_cast<decltype(outer.read)>(inner.routes.Bind(
            lease, "msvcr90.dll", "_read", reinterpret_cast<void*>(&Client::Forward), -1));
        Check(outer.read != nullptr, "bind forwarding reader");
    }
    for (int attempt = 0; attempt < 2; ++attempt) {
        files::ModelInput input;
        int fd = -1;
        Check(input.Routed() && !input.Open(&fd, L"NUL", flags, _SH_DENYNO, _S_IREAD), "open shared reader");
        char byte = 0;
        const int result = input.Read(fd, &byte, 1);
        Check(input.Close(fd) == 0, "close shared reader");
        Check(result == (attempt ? 0 : -1) && input.FailedRead() == (attempt == 0), "routed read after failure");
        Check(inner.failures == 1 && !outer.failures && inner.reads == 1 && outer.reads == unsigned(attempt + 1),
              "only reject oversized inner client");
    }
    Check(inner.opens == 1 && inner.closes == 1 && !inner.badArguments &&
          inner.owner.Retire() && outer.owner.Retire(), "release both readers");
}

// The callback supplies the model bytes even when the backing file is blank.
// The vertex area spans a refill and the IK record has one limited link.
struct ModelWire {
    std::vector<unsigned char> data;
    void Zero(size_t n) { data.resize(data.size() + n); }
    template<class T> void Add(T v) {
        const auto* start = reinterpret_cast<const unsigned char*>(&v);
        data.insert(data.end(), start, start + sizeof v);
    }
};

void CheckV1Streams() {
    using namespace mikumikustudio::pmm_v1;
    ModelWire pmd{{'P','m','d'}};
    pmd.Add(1.f); pmd.Zero(20 + 256);
    pmd.Add(500u); pmd.Zero(500 * 38 + 8);
    pmd.Add(std::uint16_t(2)); pmd.Zero(39 * 2);
    pmd.Add(std::uint16_t(1)); pmd.Zero(4); pmd.Add(std::uint8_t(1)); pmd.Zero(8);
    pmd.Add(std::uint16_t(7));
    pmd.Zero(7 * 25 + 1 + 1 + 4); // empty morphs and display lists, no extensions
    pmd.data[3 + 4 + 20 + 256 + 4 + 500 * 38 + 8 + 2] = 'A';
    pmd.data[3 + 4 + 20 + 256 + 4 + 500 * 38 + 8 + 2 + 39] = 'B';
    ModelWire pmx{{'P','M','X',' '}};
    pmx.Add(2.f);
    for (unsigned char v : {8, 0, 0, 1, 1, 1, 1, 1, 1}) pmx.Add(v);
    pmx.Add(16400u); pmx.Zero(16400 + 12 + 16);
    pmx.Add(2u);
    for (int i = 0; i < 2; ++i) {
        pmx.Zero(8 + 12 + 1 + 4);
        pmx.Add(std::uint16_t(i ? 0x20 : 0)); pmx.Zero(12);
    }
    pmx.Zero(1 + 8); pmx.Add(1u); pmx.Zero(1); pmx.Add(std::uint8_t(1)); pmx.Zero(24);
    pmx.Add(7u);

    wchar_t dir[MAX_PATH]{}, path[MAX_PATH]{};
    Check(GetTempPathW(MAX_PATH, dir) && GetTempFileNameW(dir, L"v1m", 0, path), "create V1 fixture");
    struct Remove { const wchar_t* path; ~Remove() { DeleteFileW(path); } } remove{path};
    const auto writer = [&] {
        return CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    };
    const auto resizeBacking = [&](size_t bytes) {
        HANDLE file = writer();
        LARGE_INTEGER end{};
        end.QuadPart = bytes;
        Check(file != INVALID_HANDLE_VALUE && SetFilePointerEx(file, end, nullptr, FILE_BEGIN) &&
              SetEndOfFile(file) && CloseHandle(file), "prepare seekable PMX backing file");
    };
    const auto inspect = [&](const ModelWire& wire, Case scenario, bool expected, bool seekable = true, size_t skipTail = 0) {
        Client client(scenario);
        if (wire.data[1] == 'M' && seekable) client.backing = path;
        client.payload = &wire.data;
        ModelShape shape;
        shape.path = L"unchanged";
        bool bad = false;
        Check(ReadShape(L"NUL", shape, bad) == expected, "unexpected V1 stream result");
        Check(client.opens == 1 && client.closes == 1 && client.fd == -1 &&
              !client.badArguments && !client.nativeAttempts && client.owner.Retire(),
              "V1 preflight must release its stream exactly once without a fallback");
        if (!expected) {
            Check(shape.path == L"unchanged" && !shape.file && !shape.snapshot, "failed inspection published a V1 shape");
            return;
        }
        Check(!bad && shape.path == L"NUL" && !shape.file && shape.bones == 2 &&
              shape.ik == 1 && shape.morphs == 7, "V1 layout must come from the callback bytes");
        Check(shape.snapshot && client.position == wire.data.size() - skipTail, "capture the declared model");
        // Changing the provider after preflight must not redirect PMM tracks.
        auto changed = wire.data;
        if (wire.data[1] == 'm') {
            const size_t bone = 3 + 4 + 20 + 256 + 4 + 500 * 38 + 8 + 2;
            std::swap(changed[bone], changed[bone + 39]);
        } else {
            changed[17] ^= 1;
        }
        client.payload = &changed;
        const auto leases = client.readLeases;
        const auto reads = client.reads;
        auto replay = files::ModelInput::ForLoad(true);
        int fd = shape.snapshot->Release();
        std::vector<unsigned char> bytes(client.position);
        unsigned char end = 0;
        Check(replay.Routed() && fd >= 0 && shape.snapshot->Release() == -1 &&
              replay.Read(fd, bytes.data(), static_cast<unsigned>(bytes.size())) == static_cast<int>(bytes.size()) &&
              std::equal(bytes.begin(), bytes.end(), wire.data.begin()) &&
              replay.Read(fd, &end, 1) == 0 && replay.Close(fd) == 0 && !replay.FailedRead(),
              "replay must preserve preflight bytes and close the transferred descriptor");
        Check(client.readLeases == leases && client.reads == reads && client.opens == 1 && client.closes == 1,
              "replay must not reacquire the provider");
        Check(client.requests.size() >= 2 && client.requests[0] == 3, "model signature read boundary");
        if (wire.data[1] == 'm') {
            Check(client.requests.size() > 508 && client.requests[1] == 4 && client.requests[2] == 20 &&
                  client.requests[3] == 256 && client.requests[5] == 38 && client.requests[508] == 20,
                  "preserve PMD version, name, comment, vertex and bone boundaries");
        }
    };
    inspect(pmx, Case::Normal, false, false);
    resizeBacking(pmx.data.size() - 1);
    inspect(pmx, Case::Normal, false);
    resizeBacking(pmx.data.size());
    auto unsupported = pmx;
    unsupported.data[9] = 2;
    inspect(unsupported, Case::Normal, false);
    auto odd = pmx;
    odd.data[17] = 1;
    inspect(odd, Case::Normal, false);
    for (auto* wire : {&pmd, &pmx}) {
        inspect(*wire, Case::Normal, true);
        for (auto failure : {Case::ReadThrow, Case::ReadNegative, Case::ReadCancel, Case::ReadOversize,
                             Case::CloseThrow, Case::CloseCancel})
            inspect(*wire, failure, false);
        auto truncated = *wire;
        truncated.data.pop_back();
        inspect(truncated, Case::Normal, false);
    }

    auto extended = pmd;
    extended.Add(std::uint8_t(1));
    extended.Zero(20 + 256 + 2 * 20 + 6 * 20 + 10 * 100);
    extended.Add(1u); extended.Zero(83);
    extended.Add(1u); extended.Zero(124);
    extended.Zero(27000);
    inspect(extended, Case::Normal, true, true, 27000);
    extended.data.resize(extended.data.size() - 27001);
    inspect(extended, Case::Normal, false);
    auto longPmx = pmx;
    longPmx.Zero(131072);
    longPmx.data.back() = 9;
    resizeBacking(longPmx.data.size());
    inspect(longPmx, Case::Normal, true);
    longPmx.data.pop_back();
    inspect(longPmx, Case::Normal, false);

    // Ordinary files stay mapped during inspection and pinned against writes
    // until the real loader has acquired the corresponding model.
    Client client(Case::Normal);
    client.routes.Withdraw(&client);
    for (const auto* wire : {&pmd, &pmx}) {
        HANDLE file = writer();
        DWORD written = 0;
        Check(file != INVALID_HANDLE_VALUE && WriteFile(file, wire->data.data(),
              static_cast<DWORD>(wire->data.size()), &written, nullptr) && written == wire->data.size() &&
              SetEndOfFile(file) && CloseHandle(file), "write physical V1 model fixture");
        bool bad = false;
        ModelShape shape;
        Check(ReadShape(path, shape, bad) && shape.file && !shape.snapshot && !bad && shape.bones == 2 &&
              shape.ik == 1 && shape.morphs == 7 && !client.nativeAttempts, "mapped V1 shape");
        Check(writer() == INVALID_HANDLE_VALUE && GetLastError() == ERROR_SHARING_VIOLATION,
              "physical V1 model is pinned against writes");
        shape.file.reset();
        file = writer();
        Check(file != INVALID_HANDLE_VALUE && CloseHandle(file), "release physical V1 model pin");
    }
}

void Run(Case test) {
    Client client(test);
    {
        files::ModelInput input;
        Check(input.Routed(), "stream did not acquire the registered endpoints");
        int fd = -1;
        const auto result = input.Open(&fd, L"NUL", flags, _SH_DENYNO, _S_IREAD);
        if (test == Case::OpenError || test == Case::OpenThrow || test == Case::OpenCancel) {
            Check(result == (test == Case::OpenError ? EACCES : EIO) && fd == -1 && !client.reads,
                  "failed open returned a live descriptor or the wrong error");
        } else {
            Check(result == 0 && fd >= 0 && fd == client.fd, "routed NUL open");
            Check(!input.ReopenNative(fd, L"NUL") && fd == client.fd && !client.nativeAttempts,
                  "a registered reader cannot fall through to another provider");
            if (test == Case::Withdraw) {
                client.routes.Withdraw(&client);
                CheckDefaultInput();
            }
            char byte = 0;
            const int n = input.Read(fd, &byte, 1);
            if (test == Case::ReadThrow || test == Case::ReadOversize ||
                test == Case::ReadNegative || test == Case::ReadCancel) {
                Check(n == -1 && input.FailedRead(), "invalid read accepted");
                Check(input.Read(fd, &byte, 1) == -1, "failed stream allowed another read");
            } else {
                Check(n == 1 && byte == 'M' && !input.FailedRead(), "stream lost its original read route");
            }
            Check(client.reads == 1, "read re-entered the client after failure");
            const bool closeFailure = test == Case::CloseThrow || test == Case::CloseCancel || test == Case::ReadCancel;
            Check(input.Close(fd) == (closeFailure ? -1 : 0), "unexpected routed close result");
            Check(!closeFailure || input.FailedRead(), "close failure would publish an incomplete model");
        }
        Check(!client.owner.Retire(), "owner drained while the operation was still in scope");
    }
    Check(client.owner.Retire(), "file operation retained an execution lease");
    Check(!client.badArguments && client.opens == 1 && client.closes == 1 && client.fd == -1,
          "descriptor was leaked, misrouted or closed more than once");
    const bool fault = test == Case::OpenThrow || test == Case::ReadThrow ||
                       test == Case::ReadOversize || test == Case::CloseThrow;
    Check(client.failures == unsigned(fault), "wrong failure notification count");
}
}

int main() {
    try {
        // Ensure the owner's User32 wake API is available without creating a window.
        (void)GetQueueStatus(QS_POSTMESSAGE);
        CheckNativeInput();
        CheckV1Streams();
        CheckReadAttribution();
        using Mode = files::ModelInput::ProbeMode;
        for (auto mode : {Mode::Shared, Mode::Model, Mode::MissingModel})
            for (auto test : {Case::Normal, Case::OpenMissing, Case::OpenError, Case::OpenThrow,
                              Case::OpenCancel, Case::CloseThrow, Case::CloseCancel}) CheckProbe(test, mode);
        for (const auto test : {Case::Normal, Case::Withdraw, Case::OpenError, Case::OpenThrow, Case::OpenCancel,
                                Case::ReadThrow, Case::ReadOversize, Case::ReadNegative, Case::ReadCancel, Case::CloseThrow, Case::CloseCancel})
            Run(test);
        std::puts("PASS model input callbacks, descriptor ownership, failure isolation and withdrawal");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAIL: %s\n", error.what());
        return 1;
    }
}
