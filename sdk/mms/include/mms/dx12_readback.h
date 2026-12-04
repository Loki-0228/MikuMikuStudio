#ifndef MMS_DX12_READBACK_H
#define MMS_DX12_READBACK_H
#include "plugin.h"
#include <d3d12.h>

/* Independent 1.0 service. No viewport/material frame extension. */
#define MMS_DX12_READBACK_SERVICE "mms.render.dx12.readback"
#define MMS_DX12_READBACK_RECORDED 1u
#define MMS_DX12_READBACK_SUBMITTED 2u
#define MMS_DX12_READBACK_READY 3u
#define MMS_DX12_READBACK_NOT_SUBMITTED 4u
#define MMS_DX12_READBACK_CANCELLED 5u
#define MMS_DX12_READBACK_DEVICE_LOST 6u
#define MMS_DX12_READBACK_FAILED 7u
/* Outstanding GPU-use obligation, including recorded but undecided work. */
#define MMS_DX12_READBACK_GPU_PENDING 1u
/* Executed work has no successful signal or other quiescence proof. */
#define MMS_DX12_READBACK_QUARANTINED 2u
#define MMS_DX12_READBACK_CPU_BYTES 4u

#pragma pack(push, 8)
typedef struct MmsDx12ReadbackCapsV1 {
    MmsHeader h;
    uint32_t maxClientTickets, maxTotalTickets;
    uint64_t maxCopyBytes, maxSourceBytes, maxClientBytes, maxTotalBytes;
} MmsDx12ReadbackCapsV1;

/* Host-issued, current-owner/current-callback/current-list capability. */
typedef struct MmsDx12ReadbackScopeV1 {
    MmsHeader h;
    uint64_t recording, deviceGeneration, frameSerial;
} MmsDx12ReadbackScopeV1;

typedef struct MmsDx12BufferReadbackV1 {
    MmsHeader h;
    ID3D12Resource* source;
    ID3D12Heap* backingHeap; /* Optional real D3D12 heap, never a plugin callback. */
    uint64_t sourceOffset, byteCount;
    uint32_t sourceState, reserved; /* Exactly COPY_SOURCE; reserved is zero. */
} MmsDx12BufferReadbackV1;

typedef struct MmsDx12ReadbackInfoV1 {
    MmsHeader h;
    uint64_t deviceGeneration, frameSerial, sourceOffset, byteCount;
    uint32_t state, flags;
    MmsResult result;
    int32_t gpuResult; /* HRESULT, zero when no GPU operation failed. */
    uint64_t chargedBytes;
} MmsDx12ReadbackInfoV1;

typedef struct MmsDx12ReadbackApiV1 {
    MmsHeader h;
    void* context;
    MmsResult (MMS_CALL *getCapabilities)(void*, MmsDx12ReadbackCapsV1*);
    MmsResult (MMS_CALL *currentRecording)(void*, ID3D12GraphicsCommandList*, MmsDx12ReadbackScopeV1*);
    MmsResult (MMS_CALL *enqueueBuffer)(void*, const MmsDx12ReadbackScopeV1*,
        const MmsDx12BufferReadbackV1*, MmsHandle*);
    MmsResult (MMS_CALL *query)(void*, MmsHandle, MmsDx12ReadbackInfoV1*);
    MmsResult (MMS_CALL *copyReady)(void*, MmsHandle, void*, uint64_t, uint64_t*);
    MmsResult (MMS_CALL *cancel)(void*, MmsHandle);
    MmsResult (MMS_CALL *release)(void*, MmsHandle);
} MmsDx12ReadbackApiV1;
#pragma pack(pop)

#ifdef __cplusplus
static_assert(sizeof(MmsDx12ReadbackCapsV1)==48 && offsetof(MmsDx12ReadbackCapsV1,maxCopyBytes)==16);
static_assert(sizeof(MmsDx12ReadbackScopeV1)==32 && offsetof(MmsDx12ReadbackScopeV1,frameSerial)==24);
static_assert(sizeof(MmsDx12BufferReadbackV1)==48 && offsetof(MmsDx12BufferReadbackV1,sourceOffset)==24);
static_assert(sizeof(MmsDx12ReadbackInfoV1)==64 && offsetof(MmsDx12ReadbackInfoV1,state)==40 &&
    offsetof(MmsDx12ReadbackInfoV1,chargedBytes)==56);
static_assert(sizeof(MmsDx12ReadbackApiV1)==72 && offsetof(MmsDx12ReadbackApiV1,currentRecording)==24 &&
    offsetof(MmsDx12ReadbackApiV1,release)==64);
#endif
#endif
