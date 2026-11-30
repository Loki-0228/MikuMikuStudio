#ifndef MMS_DX9_VALIDATION_CONTEXT_H
#define MMS_DX9_VALIDATION_CONTEXT_H
#include "plugin.h"
#include <d3d9.h>

#define MMS_DX9_VALIDATION_CONTEXT_SERVICE "mms.render.dx9.validation-context"
/* Only the actual device state at entry is supported. This is not a prepared
   scene-carrier or material baseline. Unknown sources return NOT_READY. */
#define MMS_DX9_VALIDATION_SOURCE_CURRENT_DEVICE 1u

#pragma pack(push, 8)
typedef struct MmsDx9ValidationRequestV1 {
    MmsHeader h;
    uint64_t expectedDeviceGeneration; /* Zero accepts the current generation. */
    uint32_t stateSource, reserved;
} MmsDx9ValidationRequestV1;

typedef struct MmsDx9ValidationContextV1 {
    MmsHeader h;
    IDirect3DDevice9* device; /* Borrowed for the synchronous callback only. */
    IUnknown* stockEffect; /* Borrowed ID3DXEffect or NULL if absent; do not mutate. */
    uint64_t deviceGeneration;
    D3DVIEWPORT9 viewport;
    uint32_t stateSource, reserved;
} MmsDx9ValidationContextV1;

typedef MmsResult (MMS_CALL *MmsDx9ValidationCallbackV1)(void*, const MmsDx9ValidationContextV1*);
typedef struct MmsDx9ValidationContextApiV1 {
    MmsHeader h;
    void* context;
    MmsResult (MMS_CALL *run)(void*, const MmsDx9ValidationRequestV1*, MmsDx9ValidationCallbackV1, void*);
} MmsDx9ValidationContextApiV1;
#pragma pack(pop)
#ifdef __cplusplus
static_assert(sizeof(MmsDx9ValidationRequestV1) == 24, "DX9 validation request layout");
static_assert(sizeof(MmsDx9ValidationContextV1) == 64, "DX9 validation context layout");
static_assert(sizeof(MmsDx9ValidationContextApiV1) == 24, "DX9 validation API layout");
#endif
#endif
