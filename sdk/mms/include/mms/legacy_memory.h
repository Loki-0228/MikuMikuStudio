#pragma once
#include <stdint.h>

// Send this registered message to the MMS main window on the same desktop.
// QUERY returns MMS_LEGACY_MEMORY_MAGIC. ACQUIRE returns a remote descriptor
// address; RELEASE takes that address in lParam. All addresses are read-only
// snapshot addresses, never writable scene storage. Release before host exit.
#define MMS_LEGACY_MEMORY_MESSAGE L"MikuMikuStudio.LegacyMemory.v1"
#define MMS_LEGACY_MEMORY_MAGIC UINT64_C(0x314D454D534D4D)
#define MMS_LEGACY_MEMORY_QUERY 0
#define MMS_LEGACY_MEMORY_ACQUIRE 1
#define MMS_LEGACY_MEMORY_RELEASE 2
// Opt in to CPU mesh/material/PMX metadata copies (512 MiB total, 128 MiB per
// allocation). Ordinary ACQUIRE remains a 128 MiB motion-only view. Neither
// view exposes GPU objects or writable host memory. Unsupported hosts return 0.
#define MMS_LEGACY_MEMORY_ACQUIRE_GEOMETRY 3
#define MMS_LEGACY_MEMORY_VERSION 1
#define MMS_LEGACY_MEMORY_ROOT_RVA UINT64_C(0x1445F8)

typedef struct MmsLegacyMemoryRangeV1 {
    uint64_t address;
    uint64_t byteSize;
} MmsLegacyMemoryRangeV1;

typedef struct MmsLegacyMemorySnapshotV1 {
    uint64_t magic;
    uint32_t byteSize;
    uint32_t version;
    uint64_t sceneGeneration;
    uint64_t sceneRevision;
    uint64_t rootPointerAddress;
    uint64_t ranges;
    uint32_t rangeCount;
    uint32_t pointerSize;
} MmsLegacyMemorySnapshotV1;
