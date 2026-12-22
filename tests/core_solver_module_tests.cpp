#include "core/solver_module.hpp"

#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <thread>
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace {
using mikumikustudio::core::SolverModule;
namespace fs = std::filesystem;

void Check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

void Expect(MmsResult actual, MmsResult expected, const char* message) {
    if (actual != expected)
        throw std::runtime_error(std::string(message) + " expected " + std::to_string(expected) +
                                 ", got " + std::to_string(actual));
}

struct Drop {
    std::array<MmsPhysicsBodyV1,2> body{};
    std::array<MmsPhysicsStateV1,2> input{}, output{};

    Drop() {
        body[0].id = input[0].id = 7;
        body[0].shape = MMS_PHYSICS_SHAPE_PLANE;
        body[0].motion = MMS_PHYSICS_MOTION_STATIC;
        body[0].plane[1] = 1;
        auto& ball = body[1];
        ball.id = input[1].id = 19;
        ball.motion = MMS_PHYSICS_MOTION_DYNAMIC;
        ball.shape = MMS_PHYSICS_SHAPE_SPHERE;
        ball.size[0] = .5f;
        ball.mass = 1;
        for (float& v : ball.inertia) v = .1f;
        for (auto& b : body) {
            b.collisionGroup = 1;
            b.collisionMask = 0xffff;
        }
        for (auto& state : input)
            for (int i = 0; i < 16; i += 5) state.world[i] = 1;
        input[1].world[13] = 10;
        input[1].force[1] = -9.8f;
    }

    MmsPhysicsSceneV1 Scene() const {
        MmsPhysicsSceneV1 scene{};
        scene.h = {sizeof(scene), 1, 0};
        scene.bodyCount = 2;
        scene.bodies = body.data();
        scene.initialStates = input.data();
        return scene;
    }

    MmsPhysicsStepV1 Step() {
        return {{sizeof(MmsPhysicsStepV1), 1, 0}, 2, 10, 1.f/60.f, .2f, 0, MMS_PHYSICS_OUTPUT_FULL,
                input.data(), output.data(), 1, 60, 60, 0, nullptr, nullptr};
    }
};

void Bullet(const fs::path& path) {
    constexpr char id[] = "io.github.mmd-next.bullet3-mms";
    constexpr auto caps = MMS_PHYSICS_CAP_PLANE | MMS_PHYSICS_CAP_SPHERE | MMS_PHYSICS_CAP_INCREMENTAL_SYNC;
    SolverModule module;
    std::string error;
    Expect(module.Open(path.filename(), id, error), MMS_E_ARGUMENT, "relative plugin");
    auto missing = path;
    missing += ".missing";
    Expect(module.Open(missing, id, error), MMS_E_NOT_FOUND, "missing plugin");
    Check(!module.IsOpen() && !error.empty(), "missing plugin state");
    for (int load = 0; load < 2; ++load) {
        if (module.Open(path, id, error) != MMS_OK) throw std::runtime_error("Bullet3 load failed: " + error);
        Check(module.IsOpen() && !module.HasWorld() && error.empty() &&
              (module.Capabilities() & caps) == caps, "Bullet3 registration");
        Expect(module.Open(path, id, error), MMS_E_BUSY, "double open");
        Drop drop;
        auto scene = drop.Scene();
        scene.h.minor = 1;
        Expect(module.CreateWorld(scene), MMS_E_VERSION, "unknown minor");
        Expect(module.CreateWorld(drop.Scene()), MMS_OK, "create Bullet3 world");
        Expect(module.CreateWorld(drop.Scene()), MMS_E_BUSY, "double create");
        std::array<MmsResult,4> status{};
        std::thread worker([&] {
            status = {module.Step(drop.Step()), module.Reset(), module.Close(), module.Open(path, id, error)};
        });
        worker.join();
        for (auto result : status) Expect(result, MMS_E_THREAD, "foreign thread");
        Check(module.HasWorld(), "foreign thread damaged world");

        auto step = drop.Step();
        step.seconds = 0;
        Expect(module.Step(step), MMS_E_ARGUMENT, "invalid time step");
        Check(module.HasWorld(), "invalid input retired world");
        Expect(module.Step(drop.Step()), MMS_OK, "Bullet3 free fall");
        const auto first = drop.output[1];
        Check(drop.output[0].id == 7 && drop.output[0].world[13] == 0 && first.id == 19 &&
              first.world[13] < 10 && first.world[13] > 9.99f && first.linearVelocity[1] < 0,
              "free fall or static pose");
        drop.input[1] = first;
        drop.input[1].force[1] = -9.8f;
        drop.output[0].id = 123;
        step = drop.Step();
        step.outputMode = MMS_PHYSICS_OUTPUT_DYNAMIC_INDEXED;
        Expect(module.Step(step), MMS_OK, "indexed step");
        Check(drop.output[0].id == 123 && drop.output[1].id == 19 && drop.output[1].world[13] < first.world[13],
              "dynamic body in wrong slot");

        Expect(module.Reset(), MMS_OK, "reset");
        Check(module.IsOpen() && !module.HasWorld(), "reset unloaded solver");
        Expect(module.Step(drop.Step()), MMS_E_NOT_READY, "step after reset");
        drop = Drop{};
        Expect(module.CreateWorld(drop.Scene()), MMS_OK, "recreate");
        Expect(module.Step(drop.Step()), MMS_OK, "step after recreate");
        Check(std::abs(first.world[13] - drop.output[1].world[13]) < 1.e-6f &&
              std::abs(first.linearVelocity[1] - drop.output[1].linearVelocity[1]) < 1.e-6f,
              "reset retained simulation state");
        Expect(module.Close(), MMS_OK, "unload active Bullet3 world");
        Check(!module.IsOpen() && !module.HasWorld() && !module.Capabilities(), "stale plugin state");
    }
}

// A second reference to the fixture keeps its event log accessible after
// rollback. The real Bullet3 above is opened exclusively by SolverModule.
class Observer {
    using Trace = const char* (MMS_CALL*)();
    Trace trace_{};
    std::size_t seen_ = 0;
#if defined(_WIN32)
    HMODULE handle_;
#else
    void* handle_;
#endif
public:
    explicit Observer(const fs::path& path) {
#if defined(_WIN32)
        handle_ = LoadLibraryW(path.c_str());
        const auto symbol = handle_ ? GetProcAddress(handle_, "MmsCoreSolverTrace") : nullptr;
#else
        handle_ = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
        const auto symbol = handle_ ? dlsym(handle_, "MmsCoreSolverTrace") : nullptr;
#endif
        static_assert(sizeof(trace_) == sizeof(symbol));
        std::memcpy(&trace_, &symbol, sizeof(trace_));
    }
    Observer(const Observer&) = delete;
    Observer& operator=(const Observer&) = delete;
    ~Observer() {
#if defined(_WIN32)
        if (handle_) FreeLibrary(handle_);
#else
        if (handle_) dlclose(handle_);
#endif
    }
    void Verify(const char* expected) {
        Check(trace_ != nullptr, "missing fixture trace");
        const auto* actual = trace_() + seen_;
        if (std::strcmp(actual, expected) != 0)
            throw std::runtime_error(std::string("lifecycle expected ") + expected + ", got " + actual);
        seen_ += std::strlen(expected);
    }
};

void FailurePaths(const fs::path& path) {
    Observer observer(path);
    observer.Verify("");
    SolverModule module;
    std::string error;
    Drop drop;
    Expect(module.Open(path, "test.fail", error), MMS_E_CANCELLED, "failure after registration");
    Check(!module.IsOpen() && !error.empty() && !module.Capabilities(), "failed start retained plugin");
    observer.Verify("CRSD"); // Create, register, stop, destroy.

    Expect(module.Open(path, "test.steps", error), MMS_OK, "reopen after failure");
    observer.Verify("CR");
    drop.output[0].id = 100;
    drop.output[1].id = 101;
    const auto saved = drop.output;
    for (auto result : {MMS_E_CANCELLED, MMS_E_FAILED, MMS_E_FAILED, MMS_E_FAILED}) {
        Expect(module.CreateWorld(drop.Scene()), MMS_OK, "fixture world");
        Expect(module.Step(drop.Step()), result, "callback error or invalid output");
        Check(!module.HasWorld() && module.IsOpen(), "bad solver output kept world");
        Check(std::memcmp(saved.data(), drop.output.data(), sizeof(saved)) == 0, "partially published step");
        observer.Verify("WPX"); // Create world, step, release.
    }
    Expect(module.Close(), MMS_OK, "close after failed steps");
    observer.Verify("SD");

    Expect(module.Open(path, "test.busy", error), MMS_OK, "open busy fixture");
    Expect(module.CreateWorld(drop.Scene()), MMS_OK, "create before busy close");
    Expect(module.Close(), MMS_E_BUSY, "busy stop");
    Check(module.IsOpen() && !module.HasWorld(), "busy unload state");
    Expect(module.Step(drop.Step()), MMS_E_NOT_READY, "busy step");
    Expect(module.CreateWorld(drop.Scene()), MMS_E_NOT_READY, "busy recreate");
    Expect(module.Open(path, "test.busy", error), MMS_E_BUSY, "busy reopen");
    observer.Verify("CRWXS");
    Expect(module.Close(), MMS_OK, "retry stop");
    Expect(module.Close(), MMS_OK, "idempotent close");
    Check(!module.IsOpen(), "module retained after successful retry");
    observer.Verify("SD"); // Only stop and destroy may run during the retry.
}
} // namespace

#if defined(_WIN32)
int wmain(int argc, wchar_t** argv) try {
#else
int main(int argc, char** argv) try {
#endif
    Check(argc == 3, "usage: core_solver_module_tests <Bullet3 path> <fixture path>");
    Bullet(argv[1]);
    FailurePaths(argv[2]);
    std::puts("PASS native solver lifecycle, free fall and rollback");
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "core_solver_module_tests: %s\n", e.what());
    return 1;
}
