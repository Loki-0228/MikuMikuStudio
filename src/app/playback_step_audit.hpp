#pragma once

#include "playback_world_dispatch.hpp"

class btDiscreteDynamicsWorld;
class btDispatcher;

namespace mikumikustudio {
class MMDApp;

namespace playback_timing {

// Only active for a requested playback audit. Every boundary closes one
// non-overlapping interval. Multiple fixed steps accumulate into the same row.
struct FixedStepAudit {
    enum Phase { Prepare, Tracks, Pose, Sync, World, Readback, PostPose, Snapshot, Display, Count };
    struct Sample {
        long long ticks = 0;
        unsigned long long cycles = 0;
    };
    // Nested inside World. Lookup is a subset of Solve, measured with QPC only.
    enum WorldPhase { Collision, Islands, Solve, SoftContacts, SoftSolve, WorldCount };
    Sample world[WorldCount]{};
    // Collision subphases and the cost of gathering the diagnostics themselves.
    Sample aabb, pairs, dispatch, inspection;
    unsigned objects = 0, candidates = 0, planePairs = 0, softPairs = 0;
    unsigned capsulePairs = 0, sphereCapsulePairs = 0;
    unsigned manifolds = 0, emptyManifolds = 0, points = 0, groundSkip = 0;
    unsigned long long contactHash = 14695981039346656037ull;
    long long lookupTicks = 0;
    unsigned long long probes = 0;
    unsigned constraints = 0, activeIslands = 0, groups = 0, rigidExternal = 0, hybrid = 0;
    Sample totals[Count]{};
    Sample last{};
    unsigned worldCalls = 0;
    WorldDispatchLog* scheduling = nullptr;
    bool valid = true;

    static Sample Now() noexcept {
        LARGE_INTEGER time{};
        unsigned long long cycles = 0;
        QueryPerformanceCounter(&time);
        if (!QueryThreadCycleTime(GetCurrentThread(), &cycles)) cycles = 0;
        return {time.QuadPart, cycles};
    }
    void Begin() noexcept { last = Now(); }
    void Accumulate(Sample& sum, Sample start, Sample end) noexcept {
        if (!start.cycles || end.cycles < start.cycles || end.ticks < start.ticks) valid = false;
        else {
            sum.ticks += end.ticks - start.ticks;
            sum.cycles += end.cycles - start.cycles;
        }
    }
    void BeginWorld() noexcept {
        if (scheduling) scheduling->Begin();
        End(Sync);
    }
    void EndWorld() noexcept {
        const auto start = last;
        End(World);
        ++worldCalls;
        if (scheduling) scheduling->End(worldCalls, start.ticks, last.ticks,
                                       last.cycles >= start.cycles ? last.cycles - start.cycles : 0);
    }
    void End(Phase phase) noexcept {
        const auto end = Now();
        Accumulate(totals[phase], last, end);
        last = end;
    }
};

// A callback may step a different world on the same thread. Only charge the
// world belonging to this playback step, and restore the owner on return.
class PlaybackWorldScope {
    inline static thread_local PlaybackWorldScope* current_ = nullptr;
    PlaybackWorldScope* previous_ = current_;
    const btDiscreteDynamicsWorld* world_;
    FixedStepAudit& audit_;
public:
    PlaybackWorldScope(const btDiscreteDynamicsWorld* world, FixedStepAudit& audit) noexcept
        : world_(world), audit_(audit) {
        // A phase-only step must also mask any outer world's diagnostics.
        current_ = world ? this : nullptr;
    }
    ~PlaybackWorldScope() { current_ = previous_; }
    PlaybackWorldScope(const PlaybackWorldScope&) = delete;
    static FixedStepAudit* ForDispatcher(const btDispatcher* dispatcher) noexcept;
    static FixedStepAudit* For(const btDiscreteDynamicsWorld* world) noexcept {
        return current_ && current_->world_ == world ? &current_->audit_ : nullptr;
    }
};

void StepWithAudit(MMDApp*, unsigned char selection, float seconds, FixedStepAudit&, bool worldDetail);

} // namespace playback_timing
} // namespace mikumikustudio
