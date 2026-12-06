#pragma once
#include "mikumikustudio/model.hpp"
#include "btBulletDynamicsCommon.h"

namespace mikumikustudio::kfa {
struct SeekRigidSource {
    unsigned slot;
    btRigidBody* body;
    int bone, flags;
    unsigned char mode, fixed, mixed;
    bool IsCurrent(const mdl::RigidRecord& live) const noexcept {
        return body == live.body && bone == live.boneIndex && mode == live.mode &&
            fixed == live.staticFlag && mixed == live.kinematicFlag && (!body || body->getCollisionFlags() == flags);
    }
};
}
