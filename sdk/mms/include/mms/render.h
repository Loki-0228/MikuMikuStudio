#pragma once
#include "plugin.h"

/* Unified V1.0 render service: device generation, frame info, device leases,
   present observer, and frame begin/end phase observer. */
#define MMS_RENDER_API_VERSION_MAJOR 1u
#define MMS_RENDER_API_VERSION_MINOR 0u
#define MMS_RENDER_LEASE_DEVICE 1u
#define MMS_RENDER_PHASE_BEGIN 1u
#define MMS_RENDER_PHASE_END 2u

typedef struct MmsRenderInfoV1 {
    MmsHeader h;
    uint64_t deviceGeneration;
    uint64_t frameIndex;
    uint32_t lost;
    uint32_t reserved;
    uint32_t width;
    uint32_t height;
    uint32_t backBufferFormat;
    uint32_t reserved2;
    /* Extensible on-demand render backend query (V1.0 flattened). */
    void* backendDataContext;
    MmsResult (MMS_CALL *queryData)(void* backendDataContext, MmsString dataId,
        void* outStruct, uint32_t outSize);
} MmsRenderInfoV1;

typedef struct MmsRenderLeaseDescV1 {
    MmsHeader h;
    MmsString name;
    void (MMS_CALL *release)(void* context);
    void* context;
    uint32_t flags;
    uint32_t reserved;
} MmsRenderLeaseDescV1;

typedef void (MMS_CALL *MmsRenderFrameCallbackV1)(void* context, const MmsRenderInfoV1* info);
typedef void (MMS_CALL *MmsRenderPhaseCallbackV1)(void* context, const MmsRenderInfoV1* info, uint32_t phase);

typedef struct MmsRenderApiV1 {
    MmsHeader h;
    void* context;
    MmsResult (MMS_CALL *query)(void* context, MmsRenderInfoV1* out);
    MmsResult (MMS_CALL *acquireLease)(void* context, const MmsRenderLeaseDescV1* desc, MmsHandle* out);
    MmsResult (MMS_CALL *releaseLease)(void* context, MmsHandle lease);
    MmsResult (MMS_CALL *setFrameCallback)(void* context, MmsRenderFrameCallbackV1 callback, void* user);
    void (MMS_CALL *clearFrameCallback)(void* context);
    MmsResult (MMS_CALL *setPhaseCallback)(void* context, MmsRenderPhaseCallbackV1 callback, void* user);
    void (MMS_CALL *clearPhaseCallback)(void* context);
} MmsRenderApiV1;
