#ifndef MMS_VIEWPORT_BACKEND_H
#define MMS_VIEWPORT_BACKEND_H

#include "plugin.h"

#define MMS_VIEWPORT_BACKEND_SERVICE "mms.render.viewport-backend"

typedef struct MmsViewportBackendPreferenceV1 {
    MmsHeader h;
    uint32_t preferDx9;
    uint32_t restartRequired;
    uint32_t locked;
} MmsViewportBackendPreferenceV1;

/* UI thread only. Setting 0 returns backend selection to the normal host policy.
 * A D3D9On12 device already in use can be replaced by DX9 only at startup.
 * The startup option --dx9 locks this preference for the current process. */
typedef struct MmsViewportBackendApiV1 {
    MmsHeader h;
    void* context;
    MmsResult (MMS_CALL *query)(void*, MmsViewportBackendPreferenceV1* out);
    MmsResult (MMS_CALL *setPreferDx9)(void*, uint32_t preferDx9);
} MmsViewportBackendApiV1;

#endif
