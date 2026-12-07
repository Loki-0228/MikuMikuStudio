#ifndef MMS_TASKS_H
#define MMS_TASKS_H
#include "plugin.h"

/* queryService("mms.tasks", 1, 0, ...).
   Budgeted UI and background worker task scheduling service.
   submit/cancel/release require the UI thread; query is safe on any thread.
   Pending and running tasks are cancelled and retired on plugin unload. */
#define MMS_TASK_UI 1u
#define MMS_TASK_WORKER 2u
#define MMS_TASK_PENDING 1u
#define MMS_TASK_RUNNING 2u
#define MMS_TASK_COMPLETED 3u
#define MMS_TASK_CANCELLED 4u
#define MMS_TASK_FAILED 5u

#pragma pack(push, 8)
typedef struct MmsTaskCapabilitiesV1 {
	MmsHeader h;
	uint32_t supportedKinds, maxPendingPerPlugin;
	uint64_t maxPendingBytesPerPlugin;
	uint32_t maxConcurrentWorkers, reserved;
} MmsTaskCapabilitiesV1;

typedef struct MmsTaskDescV1 {
	MmsHeader h;
	uint32_t kind, priority;
	uint64_t estimatedBytes, coalesceKey;
	void* context;
	MmsResult (MMS_CALL *run)(void*);
	void (MMS_CALL *onCancel)(void*);
	void (MMS_CALL *destroy)(void*);
} MmsTaskDescV1;

typedef struct MmsTaskStateV1 {
	MmsHeader h;
	MmsHandle task;
	uint32_t kind, status;
	MmsResult result;
	uint32_t reserved;
	uint64_t estimatedBytes;
} MmsTaskStateV1;

typedef struct MmsTaskApiV1 {
	MmsHeader h;
	void* context;
	MmsResult (MMS_CALL *getCapabilities)(void*, MmsTaskCapabilitiesV1*);
	MmsResult (MMS_CALL *submit)(void*, const MmsTaskDescV1*, MmsHandle*);
	MmsResult (MMS_CALL *query)(void*, MmsHandle, MmsTaskStateV1*);
	MmsResult (MMS_CALL *cancel)(void*, MmsHandle);
	MmsResult (MMS_CALL *release)(void*, MmsHandle);
} MmsTaskApiV1;
#pragma pack(pop)

#ifdef __cplusplus
static_assert(sizeof(MmsTaskCapabilitiesV1) == 32, "MMS task capabilities");
static_assert(sizeof(MmsTaskDescV1) == 64, "MMS task desc");
static_assert(sizeof(MmsTaskStateV1) == 40, "MMS task state");
static_assert(sizeof(MmsTaskApiV1) == 56, "MMS task API");
#endif
#endif
