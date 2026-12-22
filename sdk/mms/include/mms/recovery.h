#ifndef MMS_RECOVERY_H
#define MMS_RECOVERY_H
#include "plugin.h"

#define MMS_RECOVERY_SERVICE "mms.recovery"

/* Optional UI-thread check before replacing an existing recovery point.
   Return MMS_E_BUSY to retry later while plugin state is transient. Other
   results allow capture. No check runs from a fault handler, during manual
   or periodic saves, or when the scene has no recovery point yet. */
typedef MmsResult (MMS_CALL *MmsRecoveryCheckV1)(void* context);

#pragma pack(push, 8)
typedef struct MmsRecoveryApiV1 {
    MmsHeader h;
    void* context;
    /* Register one check during startup. Pass NULL to detach. The host
       discards the registration when this plugin instance stops. */
    MmsResult (MMS_CALL *setRefreshCheck)(void*, MmsRecoveryCheckV1, void*);
} MmsRecoveryApiV1;
#pragma pack(pop)
#ifdef __cplusplus
static_assert(sizeof(MmsRecoveryApiV1) == 24 && offsetof(MmsRecoveryApiV1, setRefreshCheck) == 16,
              "MMS recovery service layout");
#endif
#endif
