/* No desktop or graphics SDK headers are required by the CPU ABI. */
#include <mms/compute_deformer.h>
#include <mms/physics_backend.h>
#include <mms/localization.h>

_Static_assert(MMS_ABI_MAJOR == 1 && MMS_ABI_MINOR == 0, "MMS ABI");
_Static_assert(sizeof(MmsHostV1) == 64 && offsetof(MmsHostV1, queryService) == 16, "MMS host");
_Static_assert(sizeof(MmsPluginApiV1) == 48 && offsetof(MmsPluginApiV1, stop) == 32, "MMS plugin");
_Static_assert(sizeof(MmsPhysicsSolverV1) == 72 && sizeof(MmsPhysicsBackendApiV1) == 48, "solver");
_Static_assert(sizeof(MmsDeformerDescV1) == 64 && sizeof(MmsComputeDeformerApiV1) == 56, "deformer");
_Static_assert(offsetof(MmsDeformerDescV1, evaluateGpuDx12) == 56, "device extension slot");
