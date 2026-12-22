#pragma once

#include <Windows.h>
#include <objbase.h>
#include <fcntl.h>
#include <io.h>
#include <iterator>
#include <string>
#include <utility>

namespace mikumikustudio::project_model {
// Keep the exact bytes from a logical input across scene replacement. Only
// the descriptor survives preflight. The public model path never changes.
class InputSnapshot {
    int fd_ = -1;
public:
    InputSnapshot() = default;
    InputSnapshot(const InputSnapshot&) = delete;
    InputSnapshot& operator=(const InputSnapshot&) = delete;
    ~InputSnapshot() { if (fd_ >= 0) _close(fd_); }

    bool Create() {
        wchar_t directory[MAX_PATH + 1]{}, name[39]{};
        GUID id{};
        const auto n = GetTempPathW(static_cast<DWORD>(std::size(directory)), directory);
        if (fd_ >= 0 || !n || n >= std::size(directory) || FAILED(CoCreateGuid(&id)) ||
            !StringFromGUID2(id, name, static_cast<int>(std::size(name)))) return false;
        const auto path = std::wstring(directory, n) + L"mms" + name + L".tmp";
        const auto handle = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE | DELETE, 0,
            nullptr, CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
        if (handle == INVALID_HANDLE_VALUE) return false;
        fd_ = _open_osfhandle(reinterpret_cast<intptr_t>(handle), _O_RDWR | _O_BINARY | _O_NOINHERIT);
        if (fd_ < 0) CloseHandle(handle);
        return fd_ >= 0;
    }
    bool Append(const void* bytes, unsigned count) {
        return fd_ >= 0 && _write(fd_, bytes, count) == static_cast<int>(count);
    }
    bool Rewind() { return fd_ >= 0 && _lseeki64(fd_, 0, SEEK_SET) == 0; }
    int Release() noexcept { return std::exchange(fd_, -1); }
};
} // namespace mikumikustudio::project_model
