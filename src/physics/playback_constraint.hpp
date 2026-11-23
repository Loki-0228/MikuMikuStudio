#pragma once

#include "BulletDynamics/ConstraintSolver/btGeneric6DofSpringConstraint.h"

namespace mikumikustudio {

// ABI import publishes native constraints from a temporary world. Keep the
// tuning value on the constraint so publication never retains that world.
class PlaybackSpringConstraint final : public btGeneric6DofSpringConstraint {
    btScalar cfm_ = 0;

public:
    using btGeneric6DofSpringConstraint::btGeneric6DofSpringConstraint;

    void SetSolverParameters(btScalar jointErp, btScalar cfm) noexcept {
        for (int axis = 0; axis < 3; ++axis)
            getRotationalLimitMotor(axis)->m_ERP = jointErp;
        getTranslationalLimitMotor()->m_restitution = jointErp;
        cfm_ = cfm;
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
        btConstraintInfo1 rows{};
        getInfo1(&rows);
        for (int row = 0; row < rows.m_numConstraintRows; ++row)
            info->cfm[row * info->rowskip] = cfm_;
    }
};

}  // namespace mikumikustudio
