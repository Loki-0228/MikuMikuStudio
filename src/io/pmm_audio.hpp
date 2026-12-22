#pragma once

#include "project_relocation_context.hpp"

namespace mikumikustudio::pmm_io {

inline void RestoreProjectAudio(MMDApp& app, const char* storedPath,
                                const std::filesystem::path& projectDirectory,
                                const project_relocation::Ticket& relocation) {
    // Use the same frozen project directory and confirmed root mappings as
    // other PMM resources. The working directory may already be the EXE's.
    const auto reference = relocation.Locate(storedPath, projectDirectory);
    app.WavePath()[0] = L'\0';
    if (!reference.exactPath.empty() && reference.exactPath.size() < kPathFieldCapacity) {
        const auto attributes = GetFileAttributesW(reference.exactPath.c_str());
        if (attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY))
            wcscpy_s(app.WavePath(), kPathFieldCapacity, reference.exactPath.c_str());
    } else if (reference.tryLegacy) {
        ResolveAnsiUserFile(nullptr, storedPath, app.WavePath(), kPathFieldCapacity, app.PathWorkspace());
    }
    if (app.WaveEnabled()) LoadWaveFile(&app);
}

} // namespace mikumikustudio::pmm_io
