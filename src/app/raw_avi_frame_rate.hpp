#pragma once

#include <Windows.h>
#include <mmsystem.h>
#include <cstddef>
#include <cstdio>
#include <vfw.h>

namespace mikumikustudio::raw_avi {

// DirectShow negotiates an integer number of 100 ns ticks per frame. Its
// AVI mux can also adjust that interval to the WAV master clock. For an
// integer-rate raw export, retain the requested rate in the AVI stream header.
inline bool WriteIntegerRate(HMMIO file, DWORD fps) {
    MMCKINFO riff{}, headers{}, stream{}, header{};
    riff.fccType = mmioFOURCC('A','V','I',' ');
    headers.fccType = mmioFOURCC('h','d','r','l');
    stream.fccType = mmioFOURCC('s','t','r','l');
    header.ckid = mmioFOURCC('s','t','r','h');
    // Our graph connects video first. OpenDML keeps this same header in the
    // first RIFF segment; secondary AVIX segments hold payload and indexes.
    if (mmioDescend(file, &riff, nullptr, MMIO_FINDRIFF) ||
        mmioDescend(file, &headers, &riff, MMIO_FINDLIST) ||
        mmioDescend(file, &stream, &headers, MMIO_FINDLIST) ||
        mmioDescend(file, &header, &stream, MMIO_FINDCHUNK)) return false;

    const LONG field = offsetof(AVIStreamHeader, dwScale);
    DWORD type = 0, previous[2]{};
    if (header.cksize < field + sizeof(previous) ||
        mmioRead(file, reinterpret_cast<HPSTR>(&type), sizeof(type)) != sizeof(type) ||
        type != streamtypeVIDEO || mmioSeek(file, field - sizeof(type), SEEK_CUR) < 0 ||
        mmioRead(file, reinterpret_cast<HPSTR>(previous), sizeof(previous)) != sizeof(previous) ||
        !previous[0] || !previous[1]) return false;
    if (static_cast<ULONGLONG>(previous[0]) * fps == previous[1]) return true;

    const LONG position = mmioSeek(file, -static_cast<LONG>(sizeof(previous)), SEEK_CUR);
    if (position < 0) return false;
    const DWORD exact[] = {1, fps};
    if (mmioWrite(file, reinterpret_cast<const char*>(exact), sizeof(exact)) == sizeof(exact))
        return true;
    if (mmioSeek(file, position, SEEK_SET) == position)
        mmioWrite(file, reinterpret_cast<const char*>(previous), sizeof(previous));
    return false;
}

// Pin the writer's destination before graph teardown pumps UI messages and
// releases its sink. ReOpenFile keeps the identity even if a path is renamed.
class OutputFile {
public:
    explicit OutputFile(const wchar_t* path)
        : identity_(path ? CreateFileW(path, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE,
              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr) : INVALID_HANDLE_VALUE) {}
    OutputFile(const OutputFile&) = delete;
    OutputFile& operator=(const OutputFile&) = delete;
    ~OutputFile() { if (identity_ != INVALID_HANDLE_VALUE) CloseHandle(identity_); }

    bool Finalize(DWORD fps) const {
        if (identity_ == INVALID_HANDLE_VALUE) return false;
        HANDLE file = ReOpenFile(identity_, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, 0);
        if (file == INVALID_HANDLE_VALUE) return false;
        MMIOINFO info{};
        info.fccIOProc = FOURCC_DOS;
        info.adwInfo[0] = HandleToULong(file);
        HMMIO riff = mmioOpenW(nullptr, &info, MMIO_READWRITE);
        bool ok = riff && WriteIntegerRate(riff, fps);
        if (riff && mmioClose(riff, MMIO_FHOPEN) != MMSYSERR_NOERROR) ok = false;
        return CloseHandle(file) && ok;
    }
private:
    HANDLE identity_;
};

}  // namespace mikumikustudio::raw_avi
