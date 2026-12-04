#pragma once
#include <mms/scene.h>

// Test-only, same-process control of the separately loaded fixture. These
// exports do not grant an edit origin; the fixture enters its own command or
// a host-scheduled UI task before calling the public scene.edit service.
namespace scene_edit_source_fixture {
enum Stage : uint32_t {
    ReadSource = 1,
    DirectBatch,
    CommandBatch,
    QueueBatch,
    StateBatch,
    NestedStateBatch,
    PollTask,
};
struct Evidence {
    uint32_t size = sizeof(Evidence);
    uint32_t created = 0, started = 0, closing = 0, stopped = 0, destroyed = 0;
    uint32_t commands = 0, stateWrites = 0, tasks = 0, cancelled = 0, pending = 0;
    MmsResult setter = MMS_E_NOT_READY, taskResult = MMS_E_NOT_READY;
    MmsResult closingRead = MMS_E_FAILED, stoppingRead = MMS_E_FAILED;
};
// The hook only brackets the public setter, so the EXE can fail a host-side
// allocation without failing unrelated command lookup or fixture storage.
using SetterHook = void (MMS_CALL*)(void*, uint32_t entering);
using StageFn = MmsResult (MMS_CALL*)(uint32_t, const MmsAccessoryAttachmentBatchEditV1*, MmsSceneEditSourceV1*);
using QueryFn = MmsResult (MMS_CALL*)(uint32_t major, uint32_t minor, uint32_t bytes, void*);
using EvidenceFn = MmsResult (MMS_CALL*)(Evidence*);
using HookFn = MmsResult (MMS_CALL*)(SetterHook, void*);
}
