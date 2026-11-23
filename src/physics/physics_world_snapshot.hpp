#pragma once

#include <mms/physics_backend.h>
#include <vector>

class btDiscreteDynamicsWorld;
class btRigidBody;

namespace mikumikustudio {
namespace mdl { struct RigidRecord; }
void BuildRigidFollowBase(float out[16], const mdl::RigidRecord&, const float* boneRest);
}

namespace mikumikustudio::physics_backend {
// The body pointers are used only to resolve model ownership during capture.
MmsResult CaptureRigidWorld(const btDiscreteDynamicsWorld&, std::vector<MmsPhysicsBodyV1>&,
    std::vector<MmsPhysicsStateV1>&, std::vector<MmsPhysicsJointV1>&,
    std::vector<const btRigidBody*>&, uint32_t maxBodies, uint32_t maxJoints);
}
