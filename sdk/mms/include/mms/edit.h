#ifndef MMS_PROPOSAL_EDIT_H
#define MMS_PROPOSAL_EDIT_H
#include "plugin.h"
#include "evaluation.h"
#pragma pack(push, 8)
typedef struct MmsTransactionParticipantV1 {
	MmsHeader h;
	void* context;
	MmsString pluginId;
	MmsResult (MMS_CALL *prepare)(void*);
	void (MMS_CALL *commit)(void*);
	void (MMS_CALL *cancel)(void*);
	MmsResult (MMS_CALL *getUndoState)(void* context, MmsBytes* before, MmsBytes* after, uint32_t* schema, MmsHandle* lease);
	void (MMS_CALL *releaseUndoState)(void* context, MmsHandle lease);
} MmsTransactionParticipantV1;
typedef struct MmsEditApiV1 {
	MmsHeader h;
	void* context;
	/* One successful transaction is one undo step, including all participants.
	   Separate successful transactions remain separate undo steps. */
	MmsResult (MMS_CALL *begin)(void* context, MmsString label, uint64_t expectedSceneRevision, MmsHandle* transaction);
	MmsResult (MMS_CALL *prepare)(void* context, MmsHandle transaction);
	MmsResult (MMS_CALL *join)(void* context, MmsHandle transaction, const MmsTransactionParticipantV1* participant);
	MmsResult (MMS_CALL *commit)(void* context, MmsHandle transaction);
	void (MMS_CALL *cancel)(void* context, MmsHandle transaction);
	MmsResult (MMS_CALL *undo)(void*);
	MmsResult (MMS_CALL *redo)(void*);
} MmsEditApiV1;
typedef struct MmsEditApiV1_1 {
	MmsEditApiV1 base;
	/* UI thread. Standalone or command-owned transaction for this plugin,
	   using its own registered bone motion snapshot and a signed range.
	   One native range batch per transaction, alongside plugin participants.
	   Request spans are borrowed for this call only. */
	MmsResult (MMS_CALL *stageBoneMotionRange)(void* context, MmsHandle transaction,
		MmsHandle source, const MmsBoneMotionReplaceV1* edit);
} MmsEditApiV1_1;
typedef struct MmsEditApiV1_2 {
	MmsEditApiV1_1 base;
	/* UI thread. Same transaction and lease rules as stageBoneMotionRange.
	   The source must be this plugin's registered morph motion snapshot.
	   The transaction holds at most one native batch, of either kind. */
	MmsResult (MMS_CALL *stageMorphMotionRange)(void* context, MmsHandle transaction,
		MmsHandle source, const MmsMorphMotionReplaceV1* edit);
} MmsEditApiV1_2;

typedef struct MmsEditApiV1_3 {
	MmsEditApiV1_2 base;
	/* Stage one atomic batch of nonnegative ranges in the caller's transaction.
	   Snapshots belong to this plugin. Models need not be selected in the UI.
	   All arrays are borrowed for this call only. */
	MmsResult (MMS_CALL *stageBoneMotionBatch)(void* context, MmsHandle transaction,
		const MmsBoneMotionBatchV1* request);
} MmsEditApiV1_3;
typedef struct MmsEditApiV1_4 {
	MmsEditApiV1_3 base;
	/* The signed counterpart to stageBoneMotionBatch. */
	MmsResult (MMS_CALL *stageSignedBoneMotionBatch)(void* context, MmsHandle transaction,
		const MmsBoneMotionBatchV1* request);
} MmsEditApiV1_4;
#pragma pack(pop)
#ifdef __cplusplus
static_assert(sizeof(MmsTransactionParticipantV1) == 72, "MMS transaction layout");
static_assert(sizeof(MmsEditApiV1) == 72, "MMS edit API layout");
static_assert(sizeof(MmsEditApiV1_1) == 80, "MMS edit 1.1 API layout");
static_assert(sizeof(MmsEditApiV1_2) == 88, "MMS edit 1.2 API layout");
static_assert(sizeof(MmsEditApiV1_3) == 96, "MMS edit 1.3 API layout");
static_assert(sizeof(MmsEditApiV1_4) == 104, "MMS edit 1.4 API layout");
static_assert(sizeof(MmsBoneMotionBatchModelV1) == 48, "MMS bone motion model range layout");
static_assert(sizeof(MmsBoneMotionBatchV1) == 32, "MMS bone motion batch layout");
#endif
#endif
