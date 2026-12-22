#pragma once

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <utility>

namespace mikumikustudio {

class ViewportPreparationWorker {
public:
    using Job = std::function<void(const std::atomic<bool>& stopping)>;

    void SetCompletion(std::function<void()> completion) { completion_ = std::move(completion); }

    ~ViewportPreparationWorker() { Stop(); }

    void Stop() noexcept {
        {
            std::lock_guard lock(mutex_);
            stopping_.store(true, std::memory_order_relaxed);
        }
        wake_.notify_one();
        if (thread_.joinable()) thread_.join();
    }

    void Submit(Job job) {
        if (!thread_.joinable()) thread_ = std::thread([this] { Run(); });
        {
            std::lock_guard lock(mutex_);
            pending_.push_back({std::move(job), completion_});
        }
        wake_.notify_one();
    }

private:
    struct Task {
        Job job;
        std::function<void()> completion;
    };

    void Run() {
        for (;;) {
            Task task;
            {
                std::unique_lock lock(mutex_);
                wake_.wait(lock, [this] {
                    return !pending_.empty() || stopping_.load(std::memory_order_relaxed);
                });
                if (stopping_.load(std::memory_order_relaxed)) return;
                task = std::move(pending_.front());
                pending_.pop_front();
            }
            task.job(stopping_);
            if (task.completion && !stopping_.load(std::memory_order_relaxed)) task.completion();
        }
    }

    std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<Task> pending_;
    std::function<void()> completion_;
    std::atomic<bool> stopping_{false};
    std::thread thread_;
};

}  // namespace mikumikustudio
