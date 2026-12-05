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
typedef struct MmsMorphMotionBatchModelV1 {
	MmsHandle source;
	MmsMorphMotionReplaceV1 range;
} MmsMorphMotionBatchModelV1;
typedef struct MmsMotionBatchV1 {
	MmsHeader h;
	MmsSpan bones;  /* MmsBoneMotionBatchModelV1 rows */
	MmsSpan morphs; /* MmsMorphMotionBatchModelV1 rows */
} MmsMotionBatchV1;
/* Unified V1.0 edit transaction service table. */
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
	/* UI thread. Standalone or command-owned transaction for this plugin,
	   using its own registered bone motion snapshot and a signed range.
	   One native range batch per transaction, alongside plugin participants.
	   Request spans are borrowed for this call only. */
	MmsResult (MMS_CALL *stageBoneMotionRange)(void* context, MmsHandle transaction,
		MmsHandle source, const MmsBoneMotionReplaceV1* edit);
	/* UI thread. Same transaction and lease rules as stageBoneMotionRange.
	   The source must be this plugin's registered morph motion snapshot.
	   The transaction holds at most one native batch, of either kind. */
	MmsResult (MMS_CALL *stageMorphMotionRange)(void* context, MmsHandle transaction,
		MmsHandle source, const MmsMorphMotionReplaceV1* edit);
	/* Stage one atomic batch of nonnegative ranges in the caller's transaction.
	   Snapshots belong to this plugin. Models need not be selected in the UI.
	   All arrays are borrowed for this call only. */
	MmsResult (MMS_CALL *stageBoneMotionBatch)(void* context, MmsHandle transaction,
		const MmsBoneMotionBatchV1* request);
	/* The signed counterpart to stageBoneMotionBatch. */
	MmsResult (MMS_CALL *stageSignedBoneMotionBatch)(void* context, MmsHandle transaction,
		const MmsBoneMotionBatchV1* request);
	/* One atomic batch of nonnegative ranges, including both channels on the same or different models.
	   A model may occur once per channel. Empty channels may use a zero-initialized span. */
	MmsResult (MMS_CALL *stageMotionBatch)(void* context, MmsHandle transaction, const MmsMotionBatchV1* request);
} MmsEditApiV1;
#pragma pack(pop)
#ifdef __cplusplus
static_assert(sizeof(MmsMotionBatchV1) == 56, "MMS motion batch layout");
static_assert(sizeof(MmsMorphMotionBatchModelV1) == 48, "MMS morph model range layout");
static_assert(sizeof(MmsTransactionParticipantV1) == 72, "MMS transaction layout");
static_assert(sizeof(MmsEditApiV1) == 112, "MMS unified edit API layout");
static_assert(sizeof(MmsBoneMotionBatchModelV1) == 48, "MMS bone motion model range layout");
static_assert(sizeof(MmsBoneMotionBatchV1) == 32, "MMS bone motion batch layout");
#endif
#endif
