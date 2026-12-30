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

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <exception>
#include <functional>
#include <mutex>
#include <thread>
#include <utility>

namespace mikumikustudio {

// Single-producer (UI thread) / single-consumer (dedicated render-submit thread)
// queue that offloads D3D12 ExecuteCommandLists + Signal + Present so the UI
// thread can immediately proceed to fixed-step physics evaluation in parallel.
//
// Thread-safety contract:
// - UI thread owns frame-slot reuse via WaitSlot(slot) before resetting a slot's
//   command allocator/lists, and calls Drain() before WaitAll/Resize/Suspend/Stop.
// - At most one submission per slot is in flight at any time.
class Dx12RenderSubmitWorker {
public:
    static constexpr std::size_t kSlotCount = 3;

    Dx12RenderSubmitWorker() = default;
    ~Dx12RenderSubmitWorker() { Stop(); }

    Dx12RenderSubmitWorker(const Dx12RenderSubmitWorker&) = delete;
    Dx12RenderSubmitWorker& operator=(const Dx12RenderSubmitWorker&) = delete;

    static bool Enabled() noexcept {
        static const bool enabled = [] {
            const char* value = std::getenv("MMS_ASYNC_RENDER_SUBMIT");
            return !value || value[0] != '0';
        }();
        return enabled;
    }

    void Submit(unsigned slot, std::function<void()> execute, bool hasPresent = false) {
        if (!execute) return;
        const std::size_t index = slot % kSlotCount;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (stopping_) return;
            EnsureStartedLocked();
            slotInFlight_[index] = true;
            if (hasPresent) ++presentInFlight_;
            ++submitted_;
            ++inFlight_;
            queue_.push_back({index, hasPresent, std::move(execute)});
        }
        wake_.notify_one();
    }

    void WaitSlot(unsigned slot) {
        const std::size_t index = slot % kSlotCount;
        std::exception_ptr error;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            done_.wait(lock, [&] { return !slotInFlight_[index] || stopping_; });
            error = std::exchange(slotError_[index], nullptr);
        }
        if (error) std::rethrow_exception(error);
    }

    // Wait only for in-flight Present() submissions so
    // swap->GetCurrentBackBufferIndex() never races Present().
    void WaitPresent() {
        std::exception_ptr error;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            done_.wait(lock, [&] { return presentInFlight_ == 0 || stopping_; });
            error = std::exchange(presentError_, nullptr);
        }
        if (error) std::rethrow_exception(error);
    }

    void Drain() {
        std::exception_ptr error;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            done_.wait(lock, [&] { return inFlight_ == 0 || stopping_; });
            if (presentError_) error = std::exchange(presentError_, nullptr);
            for (auto& slotErr : slotError_) {
                if (!error && slotErr) error = std::exchange(slotErr, nullptr);
                else slotErr = nullptr;
            }
        }
        if (error) std::rethrow_exception(error);
    }

    void Stop() noexcept {
        {
            std::unique_lock<std::mutex> lock(mutex_);
            if (stopping_) return;
            done_.wait(lock, [&] { return inFlight_ == 0; });
            stopping_ = true;
        }
        wake_.notify_all();
        if (thread_.joinable()) thread_.join();
    }

    bool Pending() const noexcept {
        return inFlight_.load(std::memory_order_acquire) != 0;
    }

    std::uint64_t SubmittedCount() const noexcept {
        return submitted_.load(std::memory_order_acquire);
    }

    std::uint64_t CompletedCount() const noexcept {
        return completed_.load(std::memory_order_acquire);
    }

private:
    struct Task {
        std::size_t slot = 0;
        bool hasPresent = false;
        std::function<void()> execute;
    };

    void EnsureStartedLocked() {
        if (!thread_.joinable()) {
            thread_ = std::thread([this] { Run(); });
        }
    }

    void Run() {
#if defined(_WIN32)
        ULONG stackReserve = 64 * 1024;
        SetThreadStackGuarantee(&stackReserve);
#endif
        for (;;) {
            Task task;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                wake_.wait(lock, [&] { return !queue_.empty() || stopping_; });
                if (queue_.empty() && stopping_) return;
                task = std::move(queue_.front());
                queue_.pop_front();
            }
            std::exception_ptr error;
            try {
                task.execute();
            } catch (...) {
                error = std::current_exception();
            }
            {
                std::lock_guard<std::mutex> lock(mutex_);
                if (error && !slotError_[task.slot]) slotError_[task.slot] = error;
                if (task.hasPresent) {
                    if (error && !presentError_) presentError_ = error;
                    --presentInFlight_;
                }
                slotInFlight_[task.slot] = false;
                --inFlight_;
                ++completed_;
            }
            done_.notify_all();
        }
    }

    mutable std::mutex mutex_;
    std::condition_variable wake_;
    std::condition_variable done_;
    std::deque<Task> queue_;
    std::array<bool, kSlotCount> slotInFlight_{};
    std::array<std::exception_ptr, kSlotCount> slotError_{};
    std::size_t presentInFlight_ = 0;
    std::exception_ptr presentError_;
    std::atomic<std::size_t> inFlight_{0};
    std::atomic<std::uint64_t> submitted_{0};
    std::atomic<std::uint64_t> completed_{0};
    bool stopping_ = false;
    std::thread thread_;
};

}  // namespace mikumikustudio
