#pragma once

#include "../app/playback_physics_samples.hpp"
#include "../app/playback_step_audit.hpp"
#include "../app/playback_sample_time.hpp"
#include "../app/playback_wait_audit.hpp"
#include "../app/playback_dispatch_audit.hpp"
#include "playback_gpu_clock.hpp"
#include "playback_present_stats.hpp"
#include "playback_native_timing.hpp"
#include "../plugins/legacy_dispatch_audit.hpp"
#include <cstdio>
#include <vector>

namespace mikumikustudio::frame_rate::audit {
// Opt-in measurement. Keep frame records in memory and write only after playback.
// QPC timestamps allow comparison with an independent PresentMon trace.
// All times are raw QPC readings. Only a successful native present
// publishes a serial, so discarded frames cannot be matched by ordinal.
// The UI thread may evaluate or retry a sample several times. Accumulate
// counts until a successful presentation, independently of the native slot.
struct PlaybackWork {
    LARGE_INTEGER first{}, driver{}, catchup{}, fixed{}, advanced{}, physics{}, evaluated{}, scene{}, world{};
    LARGE_INTEGER trace{}, traced{}, timing{}, reported{};
    long long tickLagUs = 0;
    unsigned long long tickUs = 0, deadlineUs = 0, executed = 0, dropped = 0;
    double wallTarget = 0, sampleTarget = 0;
    playback_timing::FixedStepAudit fixedDetail;
    double budget = 0, spent = 0, debtIn = 0, debtOut = 0;
    unsigned long long debtDrops = 0;
    unsigned long long deadlineDrops = 0, forecastDrops = 0, limitDrops = 0, extensionDrops = 0;
    unsigned long long emaOnlyDrops = 0;
    unsigned extraSteps = 0, lateExtraSteps = 0;
    double extraSeconds = 0, worstUnderestimate = 0, worstOverrun = 0;
    playback_timing::StepForecast lastStop;
    double stopCompleted = 0, stopTarget = 0, stopLiveTarget = 0;

    // The previous decision admitted this step. Time between decisions also
    // includes the final interpolation checkpoint and any scheduling delay.
    void RecordExtraStep(playback_timing::StepForecast previous, double remaining) noexcept {
        const double actual = previous.remaining - remaining;
        ++extraSteps;
        extraSeconds += actual;
        worstUnderestimate = (std::max)(worstUnderestimate, actual - previous.Next());
        if (remaining < 0) {
            ++lateExtraSteps;
            worstOverrun = (std::max)(worstOverrun, -remaining);
        }
    }

    // Accumulate causes across retries. A completed pass must never overwrite
    // the measurements from the last pass that actually missed its target.
    void RecordMiss(playback_timing::StepForecast stop, double completed, double target,
                    double liveTarget, unsigned long long planned, unsigned long long total) noexcept {
        if (stop.remaining <= 0.0) deadlineDrops += planned;
        else if (stop.Stop()) {
            forecastDrops += planned;
            if (stop.last <= stop.remaining) emaOnlyDrops += planned;
        } else limitDrops += planned;
        extensionDrops += total - planned;
        dropped += total;
        lastStop = stop;
        stopCompleted = completed;
        stopTarget = target;
        stopLiveTarget = liveTarget;
    }

    unsigned ticks = 0, wakes = 0, busy = 0, attempts = 0, rejected = 0;
    unsigned long long startCycles = 0, firstBusyUs = 0;
    unsigned busyWaits = 0, fenceWaits = 0, fenceWakes = 0, messageWakes = 0, waitFailures = 0;
    long long busyWaitTicks = 0, fenceWakeQpc = 0;
    legacy_dispatch_audit::Sample legacy;
};
struct NativeTiming {
    LARGE_INTEGER start{}, wait{}, ready{}, gather{}, gathered{}, skin{}, skinned{}, queue{}, present{}, done{};
    unsigned long long serial = 0, textureRevision = 0;
    unsigned textures = 0, flags = 0;
    long result = 0;
    unsigned long long submitted = 0, before = 0, after = 0, renderCycles = 0, presentCycles = 0, doneCycles = 0;
};
struct GpuTiming {
    double skinMs = 0, renderMs = 0;
    unsigned long long vertexBytes = 0, spriteBytes = 0, textBytes = 0;
    unsigned copies = 0, dispatches = 0;
    bool valid = false;
    unsigned vertexSeedBytes = 0;
};
struct Row {
    GpuTiming gpu;
    PlaybackWork work;
    NativeTiming native;
    long long qpc = 0;
    unsigned long long presented = 0, step = 0, pose = 14695981039346656037ull;
    double seconds = 0, completed = 0, hudEpoch = 0;
    float limit = 0;
    int hud = 0, bones = 0, finite = 1, ready = 0, covered = 0, interpolate = 0;
    double costUs = 0;
};
struct Recorder {
    wchar_t path[32768]{};
    LARGE_INTEGER frequency{};
    std::vector<Row> rows;
    GpuClockLog clock;
    PresentStatsLog presentStats;
    playback_timing::WorldDispatchLog dispatch;
    NativeStageLog stages;
    PlaybackWaitLog waits;
    PlaybackDispatchLog scheduling;
    NativeTiming native;
    PlaybackWork pending;
    bool written = false, fixedTiming = false, worldDetail = false;
    Recorder() {
        const auto size = GetEnvironmentVariableW(L"MIKUMIKUSTUDIO_PLAYBACK_AUDIT", path, 32768);
        if (!size || size >= 32768 || !QueryPerformanceFrequency(&frequency)) { path[0] = 0; return; }
        wchar_t flag[2]{};
        rows.reserve(120000);
        if (GetEnvironmentVariableW(L"MMS_DX12_PRESENT_STATS", flag, 2) == 1 && flag[0] == L'1')
            presentStats.Enable(rows.capacity());
        if (GetEnvironmentVariableW(L"MIKUMIKUSTUDIO_PLAYBACK_WAIT_TIMING", flag, 2) == 1 &&
            flag[0] >= L'1' && flag[0] <= L'4') {
            waits.Enable(rows.capacity(), flag[0] != L'1', flag[0] == L'4');
            if (flag[0] != L'1') scheduling.Enable(rows.capacity(), flag[0] >= L'3');
        }
        if (GetEnvironmentVariableW(L"MIKUMIKUSTUDIO_PLAYBACK_FIXED_TIMING", flag, 2) == 1) {
            worldDetail = flag[0] == L'1';
            if (flag[0] == L'3' || flag[0] == L'4') dispatch.Enable(rows.capacity(), flag[0] == L'4');
            fixedTiming = worldDetail || flag[0] == L'2' || dispatch.Enabled();
        }
        const auto timing = GetEnvironmentVariableW(L"MMS_DX12_GPU_TIMING", flag, 2) == 1 ? flag[0] : L'0';
        const bool scene = timing == L'3' || timing == L'4';
        if (GetEnvironmentVariableW(L"MMS_DX12_GPU_CLOCK", flag, 2) == 1 && (flag[0] == L'1' || flag[0] == L'2'))
            clock.Enable(rows.capacity(), scene, timing == L'4',
                flag[0] == L'1' ? GpuClockLog::Calibration::Enabled : GpuClockLog::Calibration::Disabled);
        if (GetEnvironmentVariableW(L"MMS_DX12_CPU_TIMING", flag, 2) == 1 && (flag[0] == L'1' || flag[0] == L'2'))
            stages.Enable(rows.capacity(), scene, flag[0] == L'2');
    }
    void Flush() {
        if (legacy_dispatch_audit::current == &pending.legacy) legacy_dispatch_audit::current = nullptr;
        if (!path[0] || rows.empty() || written) return;
        written = true;
        waits.Stop();
        std::FILE* file = nullptr;
        if (_wfopen_s(&file, path, L"wb") || !file) return;
        std::fprintf(file, "qpc,qpc_frequency,presented,seconds,physics_step,physics_completed,pose_hash,bones,finite,ready,covered,interpolate,limit,hud_fps,hud_epoch,audit_us,"
            "dx12_serial,render_qpc,wait_qpc,ready_qpc,gather_qpc,gathered_qpc,skin_qpc,skinned_qpc,queue_qpc,"
            "present_qpc,presented_qpc,texture_revision,textures,"
            "first_qpc,driver_qpc,catchup_qpc,fixed_qpc,advanced_qpc,physics_qpc,evaluated_qpc,scene_qpc,world_qpc,"
            "tick_lag_us,ticks,worker_wakes,gpu_busy,render_attempts,present_busy,present_flags,present_hr,"
            "fence_submitted,fence_before,fence_after,driver_cycles,render_cycles,present_cycles,done_cycles,"
            "trace_qpc,traced_qpc,timing_qpc,reported_qpc,"
            "gpu_valid,gpu_ms,skin_ms,render_ms,vertex_bytes,vertex_copies,position_dispatches,sprite_bytes,text_bytes,"
            "tick_us,deadline_us,physics_executed,physics_dropped,wall_target,sample_target,"
            "gpu_busy_us,gpu_waits,fence_waits,fence_wakes,gpu_message_wakes,gpu_wait_failures,vertex_seed_bytes,"
            "fixed_budget_ms,fixed_spent_ms,debt_in_ms,debt_out_ms,debt_drops");
        if (fixedTiming) {
            std::fprintf(file, ",fixed_detail_valid,world_calls");
            for (const char* phase : {"prepare","tracks","pose","sync","world","readback","postpose","snapshot","display"})
                std::fprintf(file, ",fixed_%s_ticks,fixed_%s_cycles", phase, phase);
        }
        dispatch.Header(file);
        if (worldDetail) {
            for (const char* phase : {"collision","islands","solve","soft_contacts","soft_solve"})
                std::fprintf(file, ",world_%s_ticks,world_%s_cycles", phase, phase);
            std::fprintf(file, ",world_lookup_ticks,world_probes,world_constraints,world_active_islands,"
                               "world_groups,world_external,world_hybrid");
            for (const char* phase : {"aabb","pairs","dispatch","inspection"})
                std::fprintf(file, ",world_%s_ticks,world_%s_cycles", phase, phase);
            std::fprintf(file, ",world_objects,world_candidates,world_plane_pairs,world_soft_pairs,"
                               "world_capsule_pairs,world_sphere_capsule_pairs,world_manifolds,"
                               "world_empty_manifolds,world_points,world_contact_hash,world_ground_skip");
        }
        if (clock.Enabled())
            std::fprintf(file, ",gpu_generation,gpu_frequency,gpu_skin_start,gpu_skin_end,gpu_draw_start,gpu_draw_end,"
                               "gpu_calibration_attempted,gpu_calibration_hr,gpu_calibration_tick,gpu_calibration_qpc,"
                               "gpu_calibration_begin_qpc,gpu_calibration_end_qpc,"
                               "gpu_readback_start,gpu_readback_end,geometry_wait_ticks");
        std::fprintf(file, ",gpu_wait_ticks,fence_wake_qpc,legacy_ticks,legacy_peak_ticks,legacy_before_driver_ticks,"
                           "legacy_observed,legacy_windows,legacy_queued,legacy_input,legacy_refreshes,"
                           "legacy_worker_snapshots,legacy_crossed_frames");
        std::fprintf(file, ",deadline_drops,prediction_drops,step_limit_drops,live_extension_drops,"
                           "stop_step_ms,stop_ema_ms,stop_remaining_ms,stop_prediction_ms,"
                           "stop_completed,stop_target,stop_live_target,"
                           "ema_only_drops,extra_steps,late_extra_steps,extra_step_total_ms,"
                           "max_extra_underestimate_ms,max_extra_overrun_ms");
        stages.Header(file);
        clock.SceneHeader(file);
        waits.Header(file);
        scheduling.Header(file);
        presentStats.Header(file);
        std::fputc('\n', file);
        for (std::size_t i = 0; i < rows.size(); ++i) {
            const auto& r = rows[i];
            const auto& w = r.work;
            std::fprintf(file, "%lld,%lld,%llu,%.9f,%llu,%.9f,%llu,%d,%d,%d,%d,%d,%.3f,%d,%.9f,%.3f,"
                "%llu,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%llu,%u,",
                r.qpc, frequency.QuadPart, r.presented, r.seconds, r.step, r.completed,
                r.pose, r.bones, r.finite, r.ready, r.covered, r.interpolate, r.limit,
                r.hud, r.hudEpoch, r.costUs,
                r.native.serial, r.native.start.QuadPart, r.native.wait.QuadPart, r.native.ready.QuadPart,
                r.native.gather.QuadPart, r.native.gathered.QuadPart, r.native.skin.QuadPart,
                r.native.skinned.QuadPart, r.native.queue.QuadPart, r.native.present.QuadPart,
                r.native.done.QuadPart, r.native.textureRevision, r.native.textures);
            std::fprintf(file, "%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%u,%u,%u,%u,%u,%u,%ld,"
                "%llu,%llu,%llu,%llu,%llu,%llu,%llu,%lld,%lld,%lld,%lld,",
                w.first.QuadPart, w.driver.QuadPart, w.catchup.QuadPart, w.fixed.QuadPart,
                w.advanced.QuadPart, w.physics.QuadPart, w.evaluated.QuadPart, w.scene.QuadPart,
                w.world.QuadPart, w.tickLagUs, w.ticks, w.wakes, w.busy, w.attempts, w.rejected,
                r.native.flags, r.native.result, r.native.submitted, r.native.before, r.native.after,
                w.startCycles, r.native.renderCycles, r.native.presentCycles, r.native.doneCycles,
                w.trace.QuadPart, w.traced.QuadPart, w.timing.QuadPart, w.reported.QuadPart);
            const auto& g = r.gpu;
            std::fprintf(file, "%u,%.4f,%.4f,%.4f,%llu,%u,%u,%llu,%llu,%llu,%llu,%llu,%llu,%.12f,%.12f,%llu,%u,%u,%u,%u,%u,%u,%.6f,%.6f,%.6f,%.6f,%llu",
                unsigned(g.valid), g.skinMs + g.renderMs, g.skinMs, g.renderMs, g.vertexBytes,
                g.copies, g.dispatches, g.spriteBytes, g.textBytes,
                w.tickUs, w.deadlineUs, w.executed, w.dropped, w.wallTarget, w.sampleTarget,
                w.firstBusyUs, w.busyWaits, w.fenceWaits, w.fenceWakes, w.messageWakes, w.waitFailures, g.vertexSeedBytes,
                w.budget * 1000, w.spent * 1000, w.debtIn * 1000, w.debtOut * 1000, w.debtDrops);
            if (fixedTiming) {
                std::fprintf(file, ",%u,%u", unsigned(w.fixedDetail.valid && w.fixedDetail.last.ticks),
                             w.fixedDetail.worldCalls);
                for (const auto& stage : w.fixedDetail.totals)
                    std::fprintf(file, ",%lld,%llu", stage.ticks, stage.cycles);
            }
            dispatch.Write(file, i);
            if (worldDetail) {
                const auto& detail = w.fixedDetail;
                for (const auto& stage : detail.world)
                    std::fprintf(file, ",%lld,%llu", stage.ticks, stage.cycles);
                std::fprintf(file, ",%lld,%llu,%u,%u,%u,%u,%u", detail.lookupTicks, detail.probes,
                             detail.constraints, detail.activeIslands, detail.groups,
                             detail.rigidExternal, detail.hybrid);
                for (const auto& phase : {detail.aabb, detail.pairs, detail.dispatch, detail.inspection})
                    std::fprintf(file, ",%lld,%llu", phase.ticks, phase.cycles);
                std::fprintf(file, ",%u,%u,%u,%u,%u,%u,%u,%u,%u,%llu,%u", detail.objects, detail.candidates,
                             detail.planePairs, detail.softPairs, detail.capsulePairs, detail.sphereCapsulePairs,
                             detail.manifolds, detail.emptyManifolds, detail.points, detail.contactHash, detail.groundSkip);
            }
            if (clock.Enabled()) {
                const auto& c = clock[i];
                std::fprintf(file, ",%llu,%llu,%llu,%llu,%llu,%llu,%u,%ld,%llu,%llu,%lld,%lld",
                             c.generation, c.frequency, c.skinStart, c.skinEnd, c.drawStart, c.drawEnd,
                             unsigned(c.attempted), c.result, c.gpu, c.cpu, c.begin.QuadPart, c.end.QuadPart);
                std::fprintf(file, ",%llu,%llu,%lld", c.readback.start, c.readback.end, c.readback.waitTicks);
            }
            const auto& legacy = w.legacy;
            std::fprintf(file, ",%lld,%lld,%lld,%lld,%lld,%u,%u,%u,%u,%u,%u,%u",
                         w.busyWaitTicks, w.fenceWakeQpc, legacy.ticks, legacy.peak, legacy.beforeDriver,
                         legacy.observed, legacy.windows, legacy.queued, legacy.input, legacy.refreshes,
                         legacy.workerSnapshots, legacy.crossedFrames);
            std::fprintf(file, ",%llu,%llu,%llu,%llu,%.9f,%.9f,%.9f,%.9f,%.12f,%.12f,%.12f",
                         w.deadlineDrops, w.forecastDrops, w.limitDrops, w.extensionDrops,
                         w.lastStop.last * 1000, w.lastStop.average * 1000, w.lastStop.remaining * 1000,
                         w.lastStop.Next() * 1000, w.stopCompleted, w.stopTarget, w.stopLiveTarget);
            std::fprintf(file, ",%llu,%u,%u,%.9f,%.9f,%.9f", w.emaOnlyDrops, w.extraSteps, w.lateExtraSteps,
                         w.extraSeconds * 1000, w.worstUnderestimate * 1000, w.worstOverrun * 1000);
            stages.Write(file, i);
            clock.WriteScene(file, i);
            waits.Write(file, i);
            scheduling.Write(file, i);
            presentStats.Write(file, i);
            std::fputc('\n', file);
        }
        std::fclose(file);
    }
    ~Recorder() { Flush(); }
};
inline Recorder& State() { static Recorder recorder; return recorder; }
// A slot's GPU timestamps arrive several presents later. Never wait for
// them or attach an unpresented sample to a neighbouring audit row.
inline GpuClockLog* PublishGpu(std::size_t index, unsigned long long serial, GpuTiming timing) {
    auto& recorder = State();
    if (recorder.written || index >= recorder.rows.size() || recorder.rows[index].native.serial != serial)
        return nullptr;
    recorder.rows[index].gpu = timing;
    return recorder.clock.Enabled() ? &recorder.clock : nullptr;
}
inline PlaybackWork* Pending() {
    auto& recorder = State();
    return recorder.path[0] && !recorder.written ? &recorder.pending : nullptr;
}
inline void DriverTick(std::uint64_t tickUs, std::uint64_t deadlineUs, bool workerWake) {
    if (auto* w = Pending()) {
        State().scheduling.ResetFrom(PlaybackDispatchLog::Scene);
        QueryPerformanceCounter(&w->driver);
        w->tickUs = tickUs;
        w->deadlineUs = deadlineUs;
        if (!w->ticks++) {
            State().waits.Stop();
            legacy_dispatch_audit::current = &w->legacy;
            w->legacy.beforeDriver = w->legacy.ticks;
            w->first = w->driver;
            w->tickLagUs = static_cast<long long>(tickUs) - static_cast<long long>(deadlineUs);
            QueryThreadCycleTime(GetCurrentThread(), &w->startCycles);
        }
        if (workerWake) ++w->wakes;
    }
}
inline NativeTiming* BeginNative() {
    auto& recorder = State();
    if (!recorder.path[0] || recorder.written) return nullptr;
    recorder.scheduling.ResetFrom(PlaybackDispatchLog::Geometry);
    recorder.native = {};
    ++recorder.pending.attempts;
    QueryPerformanceCounter(&recorder.native.start);
    QueryThreadCycleTime(GetCurrentThread(), &recorder.native.renderCycles);
    return &recorder.native;
}
inline void Idle(MMDApp* app) {
    if (!app->PlaybackActive()) State().Flush();
}
inline void Presented(MMDApp* app) {
    auto& recorder = State();
    if (!recorder.path[0] || recorder.written || recorder.rows.size() == recorder.rows.capacity()) return;
    Row row;
    row.work = recorder.pending;
    row.work.fixedDetail.scheduling = nullptr;
    recorder.dispatch.Append();
    recorder.pending = {};
    ++legacy_dispatch_audit::interval;
    if (recorder.native.serial) {
        row.native = recorder.native;
        recorder.native.serial = 0;
    }
    LARGE_INTEGER start{}, end{};
    QueryPerformanceCounter(&start); row.qpc = start.QuadPart;
    const auto& clock = app->PlaybackPhysicsClock();
    row.presented = app->frameRate.presentedFrames;
    row.seconds = app->frameRate.playbackSample;
    row.step = clock.step;
    row.completed = clock.Completed(playback_timing::SimulationRate(app->PlaybackTiming()));
    row.ready = clock.visualSampleReady;
    row.covered = clock.samples && clock.samples->Covers(row.seconds);
    row.interpolate = app->PlaybackTiming().interpolate;
    row.limit = app->EffectiveDisplayFps(); row.hud = app->FramesPerSecond();
    row.hudEpoch = app->frameRate.epoch;
    for (int slot = 0; slot < kModelSlotCount; ++slot) if (const auto* raw = app->ModelSlot(slot)) {
        const auto& model = *mdl::Mdl(raw);
        if (!model.boneTable) continue;
        row.bones += model.boneCount;
        for (unsigned b = 0; b < model.boneCount; ++b)
            for (float value : model.boneTable[b].matInit) {
                if (!std::isfinite(value)) row.finite = 0;
                std::uint32_t bits; std::memcpy(&bits, &value, sizeof(bits));
                row.pose = (row.pose ^ bits) * 1099511628211ull;
            }
    }
    QueryPerformanceCounter(&end);
    row.costUs = double(end.QuadPart - start.QuadPart) * 1e6 / recorder.frequency.QuadPart;
    recorder.rows.push_back(row);
    recorder.clock.Append(row.native.serial);
    recorder.presentStats.Append(row.native.serial);
    recorder.stages.Append(row.native.serial != 0);
    recorder.waits.Append();
    recorder.scheduling.Append(row.native.serial != 0);
}
}
