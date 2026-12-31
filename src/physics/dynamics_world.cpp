#include "mikumikustudio/dynamics_world.hpp"

#include "BulletCollision/CollisionDispatch/btSimulationIslandManager.h"
#include "BulletDynamics/ConstraintSolver/btSequentialImpulseConstraintSolver.h"
#include "LinearMath/btStackAlloc.h"
#include "physics_parallel_pool.hpp"

#include <array>
#include <cstdlib>
#include <memory>
#include <unordered_set>
#include <vector>

namespace mikumikustudio {
namespace {

int IslandOf(const btTypedConstraint* joint) noexcept {
    const int tag = joint->getRigidBodyA().getIslandTag();
    return tag >= 0 ? tag : joint->getRigidBodyB().getIslandTag();
}

struct IslandSolver final : btSimulationIslandManager::IslandCallback {
    btAlignedObjectArray<btTypedConstraint*> sorted;
    btContactSolverInfo& info;
    btConstraintSolver& solver;
    btIDebugDraw* draw;
    btStackAlloc* stack;
    btDispatcher* dispatcher;
    int cursor = 0;

    struct IslandWork {
        std::vector<btCollisionObject*> bodies;
        std::vector<btPersistentManifold*> contacts;
        btTypedConstraint** first = nullptr;
        int count = 0;
        int islandId = -1;
    };
    std::vector<IslandWork>& deferredIslands;
    bool parallelEligible = false;

    static std::vector<IslandWork>& DeferredScratch() {
        thread_local std::vector<IslandWork> scratch;
        return scratch;
    }

    static bool ParallelIslandsEnabled() noexcept {
        static const bool enabled = [] {
            const char* value = std::getenv("MMS_PARALLEL_PHYSICS_ISLANDS");
            return !value || value[0] != '0';
        }();
        return enabled;
    }

    IslandSolver(const btAlignedObjectArray<btTypedConstraint*>& joints,
                 btContactSolverInfo& settings,
                 btConstraintSolver& target,
                 btIDebugDraw* debug,
                 btStackAlloc* allocator,
                 btDispatcher* dispatch)
        : sorted(joints),
          info(settings),
          solver(target),
          draw(debug),
          stack(allocator),
          dispatcher(dispatch),
          deferredIslands(DeferredScratch()) {
        deferredIslands.clear();
        // Keep Bullet 2.75's exact permutation of equal island keys.
        sorted.quickSort([](const btTypedConstraint* a, const btTypedConstraint* b) {
            return IslandOf(a) < IslandOf(b);
        });
        parallelEligible = !draw && ParallelIslandsEnabled() &&
            dynamic_cast<btSequentialImpulseConstraintSolver*>(&solver) != nullptr;
    }

    void ProcessIsland(btCollisionObject** bodies, int bodyCount,
                       btPersistentManifold** contacts, int contactCount,
                       int island) override {
        btTypedConstraint** first = nullptr;
        int count = 0;
        if (island < 0) {
            count = sorted.size();
            if (count) first = &sorted[0];
        } else {
            // Bullet 2.75 visits active islands in increasing order. Skip
            // static pairs and sleeping islands, then take the matching run.
            while (cursor < sorted.size()) {
                const int tag = IslandOf(sorted[cursor]);
                if (tag > island) break;
                if (tag == island) ++count;
                ++cursor;
            }
            if (count) first = &sorted[cursor - count];
        }
        if (!count && !contactCount) return;
        if (parallelEligible && island >= 0) {
            IslandWork work;
            work.bodies.assign(bodies, bodies + bodyCount);
            work.contacts.assign(contacts, contacts + contactCount);
            work.first = first;
            work.count = count;
            work.islandId = island;
            deferredIslands.push_back(std::move(work));
            return;
        }
        solver.solveGroup(bodies, bodyCount, contacts, contactCount, first, count,
                          info, draw, stack, dispatcher);
    }

    void FinishDeferred() {
        if (deferredIslands.empty()) return;
        const auto runSerial = [&] {
            for (auto& work : deferredIslands) {
                solver.solveGroup(
                    work.bodies.empty() ? nullptr : work.bodies.data(),
                    static_cast<int>(work.bodies.size()),
                    work.contacts.empty() ? nullptr : work.contacts.data(),
                    static_cast<int>(work.contacts.size()),
                    work.first, work.count, info, draw, stack, dispatcher);
            }
        };
        if (deferredIslands.size() < 2) {
            runSerial();
            return;
        }
        // Guarantee zero body overlap (dynamic, kinematic, or static) across
        // islands: Bullet 2.75's solver writes m_companionId on every body in
        // solveGroup(), including static and kinematic anchors.
        thread_local std::unordered_set<const btCollisionObject*> seenBodies;
        seenBodies.clear();
        bool disjoint = true;
        for (const auto& work : deferredIslands) {
            for (const auto* obj : work.bodies) {
                if (!seenBodies.insert(obj).second) {
                    disjoint = false;
                    break;
                }
            }
            if (!disjoint) break;
        }
        if (!disjoint) {
            runSerial();
            return;
        }
        struct WorkerScratch {
            btSequentialImpulseConstraintSolver solver;
            std::unique_ptr<btStackAlloc> stack =
                std::make_unique<btStackAlloc>(2 * 1024 * 1024);
        };
        static std::array<WorkerScratch, PhysicsParallelPool::kMaxWorkers> s_workerScratch;
        PhysicsParallelPool::Instance().ParallelFor(
            deferredIslands.size(),
            [&](std::size_t workerIndex, std::size_t idx) {
                auto& ws = s_workerScratch[workerIndex];
                auto& work = deferredIslands[idx];
                btContactSolverInfo localInfo = info;
                ws.solver.solveGroup(
                    work.bodies.empty() ? nullptr : work.bodies.data(),
                    static_cast<int>(work.bodies.size()),
                    work.contacts.empty() ? nullptr : work.contacts.data(),
                    static_cast<int>(work.contacts.size()),
                    work.first, work.count, localInfo, nullptr, ws.stack.get(),
                    dispatcher);
            });
    }
};

}  // namespace

void DynamicsWorld::solveConstraints(btContactSolverInfo& solverInfo) {
    IslandSolver callback(m_constraints, solverInfo, *m_constraintSolver,
                          m_debugDrawer, m_stackAlloc, m_dispatcher1);
    m_constraintSolver->prepareSolve(getNumCollisionObjects(),
                                     m_dispatcher1->getNumManifolds());
    m_islandManager->buildAndProcessIslands(m_dispatcher1, this, &callback);
    callback.FinishDeferred();
    m_constraintSolver->allSolved(solverInfo, m_debugDrawer, m_stackAlloc);
}

}  // namespace mikumikustudio
