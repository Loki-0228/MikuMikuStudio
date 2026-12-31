#pragma once

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#endif
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <exception>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace mikumikustudio {

// Lazily started persistent worker pool for physics island solving and
// multi-model kinematic sync. Avoids spawning/joining std::threads every step
// while keeping a stable workerIndex (0 = calling thread, 1..N = workers) so
// callers can reuse per-worker scratch buffers (e.g. solver pools/stacks).
class PhysicsParallelPool {
public:
    static constexpr std::size_t kMaxWorkers = 8;

    static PhysicsParallelPool& Instance() {
        static PhysicsParallelPool pool;
        return pool;
    }

    static std::size_t DesiredWorkers(std::size_t count) noexcept {
        if (count < 2) return 1;
        const unsigned hw = std::thread::hardware_concurrency();
        const std::size_t cap = (std::max)(std::size_t{1}, (std::min)(std::size_t{hw ? hw : 1u}, kMaxWorkers));
        return (std::min)(count, cap);
    }

    ~PhysicsParallelPool() { Stop(); }

    PhysicsParallelPool(const PhysicsParallelPool&) = delete;
    PhysicsParallelPool& operator=(const PhysicsParallelPool&) = delete;

    // Executes fn(workerIndex, itemIndex) for itemIndex in [0, count).
    // Calling thread executes as workerIndex == 0.
    // Re-entrant calls from inside a worker run serially on that thread.
    template <class Fn>
    void ParallelFor(std::size_t count, Fn&& fn) {
        if (count == 0) return;
        const std::size_t workerCount = DesiredWorkers(count);
        if (workerCount < 2 || !dispatchMutex_.try_lock()) {
            for (std::size_t i = 0; i < count; ++i) fn(0, i);
            return;
        }
        std::lock_guard<std::mutex> dispatchLock(dispatchMutex_, std::adopt_lock);

        const std::size_t activeBackground = workerCount - 1;
        std::function<void(std::size_t, std::size_t)> job = [&](std::size_t w, std::size_t i) { fn(w, i); };
        std::atomic<std::size_t> nextIndex{0};
        std::exception_ptr error;
        std::mutex errorMutex;

        {
            std::lock_guard<std::mutex> lock(mutex_);
            EnsureWorkersLocked(activeBackground);
            currentJob_ = &job;
            currentNext_ = &nextIndex;
            currentCount_ = count;
            currentError_ = &error;
            currentErrorMutex_ = &errorMutex;
            activeBackground_ = activeBackground;
            remaining_ = activeBackground;
            ++epoch_;
        }
        wake_.notify_all();

        RunWork(0, count, nextIndex, job, error, errorMutex);

        {
            std::unique_lock<std::mutex> lock(mutex_);
            done_.wait(lock, [&] { return remaining_ == 0; });
            currentJob_ = nullptr;
            currentNext_ = nullptr;
            currentCount_ = 0;
            currentError_ = nullptr;
            currentErrorMutex_ = nullptr;
            activeBackground_ = 0;
        }

        if (error) std::rethrow_exception(error);
    }

private:
    PhysicsParallelPool() = default;

    void EnsureWorkersLocked(std::size_t needed) {
        while (workers_.size() < needed) {
            const std::size_t workerIndex = workers_.size() + 1;
            workers_.emplace_back([this, workerIndex] { WorkerLoop(workerIndex); });
        }
    }

    static void RunWork(std::size_t workerIndex, std::size_t count,
                        std::atomic<std::size_t>& nextIndex,
                        const std::function<void(std::size_t, std::size_t)>& job,
                        std::exception_ptr& error, std::mutex& errorMutex) noexcept {
        for (;;) {
            const std::size_t idx = nextIndex.fetch_add(1, std::memory_order_relaxed);
            if (idx >= count) break;
            try {
                job(workerIndex, idx);
            } catch (...) {
                std::lock_guard<std::mutex> errLock(errorMutex);
                if (!error) error = std::current_exception();
                break;
            }
        }
    }

    void WorkerLoop(std::size_t workerIndex) {
#if defined(_WIN32)
        ULONG stackReserve = 64 * 1024;
        SetThreadStackGuarantee(&stackReserve);
#endif
        std::size_t seenEpoch = 0;
        for (;;) {
            const std::function<void(std::size_t, std::size_t)>* job = nullptr;
            std::atomic<std::size_t>* nextIndex = nullptr;
            std::size_t count = 0;
            std::exception_ptr* error = nullptr;
            std::mutex* errorMutex = nullptr;
            bool participate = false;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                wake_.wait(lock, [&] { return stopping_ || epoch_ != seenEpoch; });
                if (stopping_) return;
                seenEpoch = epoch_;
                if (workerIndex <= activeBackground_ && currentJob_) {
                    job = currentJob_;
                    nextIndex = currentNext_;
                    count = currentCount_;
                    error = currentError_;
                    errorMutex = currentErrorMutex_;
                    participate = true;
                }
            }
            if (!participate) continue;
            RunWork(workerIndex, count, *nextIndex, *job, *error, *errorMutex);
            {
                std::lock_guard<std::mutex> lock(mutex_);
                if (--remaining_ == 0) done_.notify_one();
            }
        }
    }

    void Stop() noexcept {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stopping_ = true;
        }
        wake_.notify_all();
        for (auto& worker : workers_) {
            if (worker.joinable()) worker.join();
        }
        workers_.clear();
    }

    std::mutex dispatchMutex_;
    std::mutex mutex_;
    std::condition_variable wake_;
    std::condition_variable done_;
    std::vector<std::thread> workers_;
    std::size_t epoch_ = 0;
    std::size_t activeBackground_ = 0;
    std::size_t remaining_ = 0;
    bool stopping_ = false;
    const std::function<void(std::size_t, std::size_t)>* currentJob_ = nullptr;
    std::atomic<std::size_t>* currentNext_ = nullptr;
    std::size_t currentCount_ = 0;
    std::exception_ptr* currentError_ = nullptr;
    std::mutex* currentErrorMutex_ = nullptr;
};

}  // namespace mikumikustudio
