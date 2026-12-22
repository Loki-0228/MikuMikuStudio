#pragma once
#include "legacy_effect_worker_scene.hpp"
#include "legacy_import_rewrite.hpp"
#include <intrin.h>

namespace mikumikustudio::legacy_mmd_plugin {

// A listener may keep the SDK root instead of looking it up for each request.
// Its own successful, blocking multi-object waits delimit reads. Never update
// a raw graph from a producer thread, a timeout, an APC or a failed wait.
class LegacyEventScene {
    struct State {
        HMODULE module{};
        HWND window{};
        UINT wake{};
        std::weak_ptr<EffectWorkerScenes> scenes;
        HANDLE cancelled = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        std::atomic<bool> retired{false};
        std::mutex mutex;
        std::vector<HANDLE> threads;
        ~State() {
            for (auto thread : threads) CloseHandle(thread);
            if (cancelled) CloseHandle(cancelled);
        }
        void Collect() {
            threads.erase(std::remove_if(threads.begin(), threads.end(), [](HANDLE thread) {
                if (WaitForSingleObject(thread, 0) != WAIT_OBJECT_0) return false;
                CloseHandle(thread);
                return true;
            }), threads.end());
        }
        bool Attach() {
            std::lock_guard<std::mutex> lock(mutex);
            if (retired.load()) return false;
            Collect();
            // Thread termination, not a TLS destructor or a recycled TID,
            // proves that even the last DLL detach callback has returned.
            HANDLE thread = nullptr;
            if (!DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(),
                                 &thread, SYNCHRONIZE, FALSE, 0)) return false;
            try { threads.push_back(thread); }
            catch (...) { CloseHandle(thread); throw; }
            return true;
        }
    };
    struct Reader {
        std::shared_ptr<State> owner;
        EffectWorkerScenes::ThreadView projection;
        explicit Reader(std::shared_ptr<State> value) : owner(std::move(value)) {}
        bool Refresh() noexcept {
            if (owner->retired.load()) return false;
            auto scenes = owner->scenes.lock();
            return scenes && scenes->ReadEvent(projection, owner->window, owner->wake, owner->cancelled) &&
                   !owner->retired.load();
        }
    };
    using Readers = std::vector<std::unique_ptr<Reader>>;
    static Readers& Local() {
        static thread_local Readers readers;
        return readers;
    }
    static void* Acquire(const std::shared_ptr<State>& state) {
        if (state->retired.load()) return nullptr;
        auto& readers = Local();
        for (const auto& reader : readers)
            if (reader->owner == state)
                return reader->Refresh() ? reader->projection.view->Root() : nullptr;
        if (!state->Attach()) return nullptr;
        auto reader = std::make_unique<Reader>(state);
        auto& local = *reader;
        readers.emplace_back(std::move(reader));
        return local.Refresh() ? local.projection.view->Root() : nullptr;
    }
    static void Resume(const void* caller, DWORD count, DWORD timeout, DWORD result) noexcept {
        if (!timeout || result >= count || count > MAXIMUM_WAIT_OBJECTS) return;
        const auto error = GetLastError();
        const auto& readers = Local();
        if (!readers.empty()) {
            MEMORY_BASIC_INFORMATION info{};
            if (VirtualQuery(caller, &info, sizeof(info)) == sizeof(info)) {
                for (const auto& reader : readers)
                    if (reader->owner->module == info.AllocationBase) reader->Refresh();
            }
        }
        SetLastError(error);
    }
    static DWORD WINAPI Wait(DWORD count, const HANDLE* handles, BOOL all, DWORD timeout) {
        const auto result = WaitForMultipleObjects(count, handles, all, timeout);
        Resume(_ReturnAddress(), count, timeout, result);
        return result;
    }
    static DWORD WINAPI WaitEx(DWORD count, const HANDLE* handles, BOOL all, DWORD timeout, BOOL alertable) {
        const auto result = WaitForMultipleObjectsEx(count, handles, all, timeout, alertable);
        Resume(_ReturnAddress(), count, timeout, result);
        return result;
    }
    std::shared_ptr<State> state_;
    std::vector<std::unique_ptr<plugins::LegacyImportRewrite>> waits_;
public:
    void Bind(HMODULE module, plugins::LegacyMainDataBinding& binding,
              const std::shared_ptr<EffectWorkerScenes>& scenes, HWND window, UINT wake) {
        // Only this entry's ordinary imports participate. Do not chain through
        // a foreign wait implementation or change the process-wide API.
        for (auto* library : {"kernel32.dll", "kernelbase.dll", "api-ms-win-core-synch-l1-2-0.dll"}) {
            const auto bind = [&](const char* name, auto adapter, auto original) {
                auto route = std::make_unique<plugins::LegacyImportRewrite>(
                    std::vector<HMODULE>{module}, library, name, reinterpret_cast<void*>(adapter));
                if (route->SlotCount() == 1 && route->Original() == reinterpret_cast<void*>(original) &&
                    route->Install()) waits_.emplace_back(std::move(route));
            };
            bind("WaitForMultipleObjects", &Wait, &WaitForMultipleObjects);
            bind("WaitForMultipleObjectsEx", &WaitEx, &WaitForMultipleObjectsEx);
        }
        if (waits_.empty()) return;
        state_ = std::make_shared<State>();
        if (!state_->cancelled) throw std::runtime_error("cannot create legacy listener cancellation event");
        state_->module = module;
        state_->window = window;
        state_->wake = wake;
        state_->scenes = scenes;
        binding.SetListener([state = state_] { return Acquire(state); });
    }
    void Revoke() noexcept {
        if (!state_) return;
        state_->retired.store(true);
        SetEvent(state_->cancelled);
    }
    bool HasReaders() const noexcept {
        if (!state_) return false;
        std::lock_guard<std::mutex> lock(state_->mutex);
        state_->Collect();
        return !state_->threads.empty();
    }
};
}
