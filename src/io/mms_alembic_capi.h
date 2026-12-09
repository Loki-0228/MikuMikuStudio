#pragma once

#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>

#ifdef __cplusplus
extern "C" {
#endif

struct MmsAbcWriter;
struct MmsAbcReader;

struct MmsAbcWriterConfig {
    const wchar_t* path;
    double timeStep;
    double startTime;
    const char* application;
    const char* coordinateSystem;
    int32_t sourceFrameRate;
    int32_t sampleFrameRate;
    int32_t hasBakeRange;
    int32_t bakeFirstFrame;
    int32_t bakeLastFrame;
    int32_t importedLocal;
};

struct MmsAbcWriterMeshDesc {
    const char* name;
    int32_t hasVisibility;
    int32_t hasSourceMap;
    int32_t vertexPatch;
    int32_t hasObjectMeta;
    uint64_t objectIdLo;
    uint64_t objectIdHi;
    uint64_t objectGeneration;
};

struct MmsAbcArchiveInfo {
    int32_t importedLocal;
    int32_t rangeLimited;
    int32_t bakeFirstFrame;
    int32_t bakeLastFrame;
};

struct MmsAbcChildInfo {
    const char* name;
    const char* materialName;
    int32_t hasMaterialName;
    int32_t includesLegacyGeometry;
    int32_t vertexPatch;
    const double* times;
    size_t sampleCount;
};

typedef void (*MmsAbcReadSampleCb)(
    void* user,
    const float* positions3, size_t vertexCount,
    const float* uvs2, size_t uvCount,
    const float* normals3, size_t normalCount,
    const int32_t* faceIndices, size_t faceIndexCount,
    const int32_t* faceCounts, size_t faceCount,
    const uint32_t* sourceVertices, size_t sourceVertexCount,
    int32_t hasSourceVertices);

typedef size_t (*MmsAbcTriangulateFn)(
    uint32_t* outCorners, size_t outCap,
    const double* polyXyz, size_t polyCount);

struct MmsAlembicIoTable {
    uint32_t size;
    MmsAbcWriter* (*writerOpen)(const MmsAbcWriterConfig* cfg, char* err, size_t errCap);
    uint32_t (*writerAddMesh)(MmsAbcWriter* w, const MmsAbcWriterMeshDesc* desc, char* err, size_t errCap);
    int (*writerAddFaceSet)(MmsAbcWriter* w, uint32_t meshId, const char* name, const int32_t* faces, size_t faceCount, char* err, size_t errCap);
    int (*writerSetMeshBool)(MmsAbcWriter* w, uint32_t meshId, const char* propName, int value, char* err, size_t errCap);
    int (*writerWriteSample)(MmsAbcWriter* w, uint32_t meshId,
        const float* pos3, size_t vtxCount,
        const float* norm3, size_t normCount,
        const float* uv2, size_t uvCount,
        const int32_t* indices, size_t idxCount,
        int32_t hasVisibility, int32_t visible,
        const uint32_t* sourceVerts, size_t sourceCount,
        char* err, size_t errCap);
    uint64_t (*writerTell)(MmsAbcWriter* w);
    int (*writerClose)(MmsAbcWriter* w, char* err, size_t errCap);

    MmsAbcReader* (*readerOpenHandle)(HANDLE dupHandle, MmsAbcArchiveInfo* outInfo, char* err, size_t errCap);
    size_t (*readerChildCount)(const MmsAbcReader* r);
    int (*readerGetChild)(const MmsAbcReader* r, size_t index, MmsAbcChildInfo* outInfo, char* err, size_t errCap);
    int (*readerReadSample)(const MmsAbcReader* r, const char* childName, size_t sampleIndex,
        uint64_t* budget, int* outBadAlloc,
        MmsAbcReadSampleCb cb, void* user, char* err, size_t errCap);
    void (*readerClose)(MmsAbcReader* r);

    int (*importConvertAbc)(const wchar_t* inputPath, const wchar_t* outputPath,
        int accessorySlot, int maxTimelineFrame,
        MmsAbcTriangulateFn triangulate,
        int* outLastFrame, uint32_t* outMaterialCount,
        char* err, size_t errCap);
};

#ifdef MMS_ALEMBIC_IO_EXPORTS
__declspec(dllexport) const MmsAlembicIoTable* __cdecl MmsGetAlembicIoTable(void);
#endif

#ifdef __cplusplus
}

namespace mikumikustudio::alembic_io {

inline const MmsAlembicIoTable* Load(std::string* error = nullptr) {
    static std::mutex mutex;
    static HMODULE module = nullptr;
    static const MmsAlembicIoTable* table = nullptr;
    std::lock_guard<std::mutex> lock(mutex);
    if (table) return table;

    wchar_t exePath[MAX_PATH]{};
    if (GetModuleFileNameW(nullptr, exePath, MAX_PATH)) {
        std::wstring dir(exePath);
        const auto sep = dir.find_last_of(L"\\/");
        if (sep != std::wstring::npos) {
            const std::wstring candidate = dir.substr(0, sep + 1) + L"MmsAlembicIO.dll";
            module = LoadLibraryW(candidate.c_str());
        }
    }
    if (!module) module = LoadLibraryW(L"MmsAlembicIO.dll");
    if (!module) {
        if (error) *error = "Cannot load MmsAlembicIO.dll";
        return nullptr;
    }
    using GetTableFn = const MmsAlembicIoTable* (__cdecl*)(void);
    auto* getTable = reinterpret_cast<GetTableFn>(GetProcAddress(module, "MmsGetAlembicIoTable"));
    if (!getTable) {
        if (error) *error = "Invalid MmsAlembicIO.dll (missing MmsGetAlembicIoTable)";
        return nullptr;
    }
    const auto* loaded = getTable();
    if (!loaded || loaded->size < sizeof(MmsAlembicIoTable)) {
        if (error) *error = "Incompatible MmsAlembicIO.dll table version";
        return nullptr;
    }
    table = loaded;
    return table;
}

}  // namespace mikumikustudio::alembic_io
#endif
