#pragma once

#include "BulletDynamics/ConstraintSolver/btGeneric6DofSpringConstraint.h"

namespace mikumikustudio {

// ABI import publishes native constraints from a temporary world. Keep the
// tuning value on the constraint so publication never retains that world.
class PlaybackSpringConstraint final : public btGeneric6DofSpringConstraint {
    btScalar cfm_ = 0;
    int lastRows_ = 0;  // row count cached from getInfo1; used in getInfo2

public:
    using btGeneric6DofSpringConstraint::btGeneric6DofSpringConstraint;

    // Cache the row count reported by getInfo1 so getInfo2 can apply CFM
    // without calling getInfo1 again.  Bullet's solver always calls getInfo1
    // before getInfo2 within the same step, so the cached value is current.
    void getInfo1(btConstraintInfo1* info) override {
        btGeneric6DofSpringConstraint::getInfo1(info);
        lastRows_ = info->m_numConstraintRows;
    }

    void SetSolverParameters(btScalar jointErp, btScalar cfm) noexcept {
        for (int axis = 0; axis < 3; ++axis)
            getRotationalLimitMotor(axis)->m_ERP = jointErp;
        getTranslationalLimitMotor()->m_restitution = jointErp;
        cfm_ = cfm;
    }
    // Returns true when at least one spring axis is enabled.  Used by the
    // per-frame solver-parameter loop to skip joints that carry no spring
    // force, so their ERP and CFM stay at the global solver defaults.
    bool HasAnySprings() const noexcept {
        for (int axis = 0; axis < 6; ++axis)
            if (m_springEnabled[axis]) return true;
        return false;
    }
    bool SpringEnabled(int axis) const noexcept { return m_springEnabled[axis]; }
    float SpringStiffness(int axis) const noexcept { return m_springStiffness[axis]; }
    float SpringDamping(int axis) const noexcept { return m_springDamping[axis]; }
    float SpringEquilibrium(int axis) const noexcept { return m_equilibriumPoint[axis]; }
    void CopySprings(const PlaybackSpringConstraint& source) {
        for (int axis = 0; axis < 6; ++axis) {
            enableSpring(axis, source.SpringEnabled(axis));
            setStiffness(axis, source.SpringStiffness(axis));
            setDamping(axis, source.SpringDamping(axis));
            m_equilibriumPoint[axis] = source.SpringEquilibrium(axis);
        }
    }

    void getInfo2(btConstraintInfo2* info) override {
        btGeneric6DofSpringConstraint::getInfo2(info);
        // Apply per-row CFM using the row count cached by getInfo1.  Calling
        // getInfo1 here would rebuild both transforms and angular limits a
        // second time; lastRows_ avoids that work.
        if (cfm_ == 0) return;
        for (int row = 0; row < lastRows_; ++row)
            info->cfm[row * info->rowskip] = cfm_;
    }
};

}  // namespace mikumikustudio
