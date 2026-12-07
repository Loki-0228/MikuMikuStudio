#ifndef MMS_EVENTS_H
#define MMS_EVENTS_H
#include "plugin.h"

/* queryService("mms.events", 1, 0, ...).
   General event subscription service for plugins. All calls require the UI
   thread and reject read-only callbacks except query (read-only safe on UI
   thread). Subscriptions are retired automatically when the plugin unloads. */
#pragma pack(push, 8)
typedef struct MmsEventCapabilitiesV1 {
	MmsHeader h;
	uint64_t supportedMask;
	uint32_t maxSubscriptionsPerPlugin, maxQueuedEvents;
	uint32_t flags, reserved;
} MmsEventCapabilitiesV1;

typedef struct MmsEventSubscriptionDescV1 {
	MmsHeader h;
	uint64_t eventMask;
	uint32_t flags, reserved;
	void* context;
	void (MMS_CALL *onEvent)(void*, const MmsEventV1*);
} MmsEventSubscriptionDescV1;

typedef struct MmsEventSubscriptionStateV1 {
	MmsHeader h;
	MmsHandle subscription;
	uint64_t eventMask;
	uint64_t deliveredCount, droppedCount, lastSequence;
	uint32_t active, reserved;
} MmsEventSubscriptionStateV1;

typedef struct MmsEventSubscriptionApiV1 {
	MmsHeader h;
	void* context;
	MmsResult (MMS_CALL *getCapabilities)(void*, MmsEventCapabilitiesV1*);
	MmsResult (MMS_CALL *subscribe)(void*, const MmsEventSubscriptionDescV1*, MmsHandle*);
	MmsResult (MMS_CALL *unsubscribe)(void*, MmsHandle);
	MmsResult (MMS_CALL *query)(void*, MmsHandle, MmsEventSubscriptionStateV1*);
} MmsEventSubscriptionApiV1;
#pragma pack(pop)

#ifdef __cplusplus
static_assert(sizeof(MmsEventCapabilitiesV1) == 32, "MMS event capabilities");
static_assert(sizeof(MmsEventSubscriptionDescV1) == 40, "MMS event subscription desc");
static_assert(sizeof(MmsEventSubscriptionStateV1) == 56, "MMS event subscription state");
static_assert(sizeof(MmsEventSubscriptionApiV1) == 48, "MMS event subscription API");
#endif
#endif
