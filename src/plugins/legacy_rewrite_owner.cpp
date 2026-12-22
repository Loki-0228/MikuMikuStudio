#include "legacy_rewrite_owner.hpp"
#include <algorithm>
#include <limits>
#include <map>
#include <mutex>
#include <stdexcept>
#include <utility>

namespace mikumikustudio::plugins {
struct LegacyRewriteOwner::State {
    void* context = nullptr;
    HWND window = nullptr;
    UINT wakeMessage = 0;
    size_t leases = 0;
    size_t executions = 0;
    bool retired = false;
    bool attached = true;
};
namespace {
struct SystemApi {
    decltype(&VirtualQuery) query;
    decltype(&PostMessageW) post;
    decltype(&GetModuleHandleExW) retain;
    decltype(&FreeLibrary) release;
    decltype(&GetLastError) getError;
    decltype(&SetLastError) setError;
    SystemApi() {
        query = reinterpret_cast<decltype(query)>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "VirtualQuery"));
        post = reinterpret_cast<decltype(post)>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "PostMessageW"));
        retain = reinterpret_cast<decltype(retain)>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetModuleHandleExW"));
        release = reinterpret_cast<decltype(release)>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "FreeLibrary"));
        getError = reinterpret_cast<decltype(getError)>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetLastError"));
        setError = reinterpret_cast<decltype(setError)>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "SetLastError"));
        if (!query || !post || !retain || !release || !getError || !setError)
            throw std::runtime_error("legacy rewrite owner: system exports unavailable");
    }
};
const SystemApi& Native() { static const SystemApi api; return api; }
struct SavedError {
    DWORD value = Native().getError();
    ~SavedError() { Native().setError(value); }
};
struct Registry {
    std::mutex mutex;
    std::map<HMODULE, std::vector<std::shared_ptr<LegacyRewriteOwner::State>>> modules;
};
Registry& Owners() { static auto* registry = new Registry; return *registry; }
bool Drained(const LegacyRewriteOwner::State& state) { return state.leases == 0 && state.executions == 0; }
std::shared_ptr<LegacyRewriteOwner::State> Select(HMODULE module, const void* activeContext) {
    const auto found = Owners().modules.find(module);
    if (found == Owners().modules.end()) return {};
    std::shared_ptr<LegacyRewriteOwner::State> selected;
    if (found->second.size() == 1) selected = found->second.front();
    else if (activeContext) {
        for (const auto& candidate : found->second)
            if (candidate->attached && !candidate->retired && candidate->context == activeContext) {
                if (selected) return {};
                selected = candidate;
            }
    }
    return selected && selected->attached && !selected->retired ? selected : nullptr;
}
void Detach(const std::shared_ptr<LegacyRewriteOwner::State>& state) noexcept {
    auto& registry = Owners();
    std::lock_guard<std::mutex> lock(registry.mutex);
    state->retired = true; state->attached = false;
    // While a shared module still belongs to another session, retain a retired
    // identity. A late ambiguous worker must not silently become that survivor.
    for (auto it = registry.modules.begin(); it != registry.modules.end();) {
        if (std::none_of(it->second.begin(), it->second.end(), [](const auto& owner) { return owner->attached; }))
            it = registry.modules.erase(it);
        else ++it;
    }
}
}
LegacyRewriteOwner::Lease::Lease(std::shared_ptr<State> state) : state_(std::move(state)) {}
LegacyRewriteOwner::Lease::Lease(Lease&& other) noexcept : state_(std::move(other.state_)) {}
LegacyRewriteOwner::Lease& LegacyRewriteOwner::Lease::operator=(Lease&& other) noexcept {
    if (this != &other) { Lease previous(std::move(state_)); state_ = std::move(other.state_); }
    return *this;
}
LegacyRewriteOwner::Lease::~Lease() {
    if (!state_) return;
    const SavedError error;
    HWND window = nullptr; UINT message = 0;
    {
        auto& registry = Owners();
        std::lock_guard<std::mutex> lock(registry.mutex);
        --state_->leases;
        if (Drained(*state_) && state_->retired) { window = state_->window; message = state_->wakeMessage; }
    }
    if (window && message) Native().post(window, message, 0, 0);
}
void* LegacyRewriteOwner::Lease::Context() const noexcept { return state_ ? state_->context : nullptr; }
LegacyRewriteOwner::~LegacyRewriteOwner() { if (state_) Detach(state_); }
void LegacyRewriteOwner::Bind(void* context, const std::vector<HMODULE>& modules, HWND window, UINT wakeMessage) {
    if (state_ || !context || modules.empty()) throw std::invalid_argument("legacy rewrite owner: invalid registration");
    (void)Native(); // Resolve before plugin hooks can replace our own imports.
    auto state = std::make_shared<State>();
    state->context = context; state->window = window; state->wakeMessage = wakeMessage;
    std::vector<HMODULE> unique;
    for (auto module : modules) {
        MEMORY_BASIC_INFORMATION memory{};
        if (!module || Native().query(module, &memory, sizeof(memory)) != sizeof(memory) ||
            memory.Type != MEM_IMAGE || memory.AllocationBase != module)
            throw std::invalid_argument("legacy rewrite owner: loaded module base required");
        if (std::find(unique.begin(), unique.end(), module) == unique.end()) unique.push_back(module);
    }
    {
        auto& registry = Owners();
        std::lock_guard<std::mutex> lock(registry.mutex);
        auto next = registry.modules;
        for (auto module : unique) next[module].push_back(state);
        registry.modules.swap(next);
    }
    state_ = std::move(state);
}
bool LegacyRewriteOwner::Retire() noexcept {
    if (!state_) return true;
    const SavedError error;
    auto& registry = Owners();
    std::lock_guard<std::mutex> lock(registry.mutex);
    state_->retired = true;
    return Drained(*state_);
}
LegacyRewriteOwner::Lease LegacyRewriteOwner::Acquire(const void* caller, const void* activeContext) noexcept {
    try {
        MEMORY_BASIC_INFORMATION memory{};
        if (!caller || Native().query(caller, &memory, sizeof(memory)) != sizeof(memory) || memory.Type != MEM_IMAGE) return {};
        auto& registry = Owners();
        std::lock_guard<std::mutex> lock(registry.mutex);
        auto selected = Select(static_cast<HMODULE>(memory.AllocationBase), activeContext);
        if (!selected || selected->leases == (std::numeric_limits<size_t>::max)()) return {};
        ++selected->leases;
        return Lease(std::move(selected));
    } catch (...) { return {}; }
}
struct LegacyRewriteOwner::Target::Data {
    std::shared_ptr<State> owner, codeOwner;
    HMODULE module = nullptr;
    void* function = nullptr;
    ~Data() {
        if (module) { const SavedError error; Native().release(module); }
    }
};
LegacyRewriteOwner::Target LegacyRewriteOwner::Capture(const Lease& request, void* replacement) {
    Target result;
    if (!request.state_ || !replacement) return result;
    const SavedError error;
    auto data = std::make_shared<Target::Data>();
    if (!Native().retain(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<LPCWSTR>(replacement), &data->module)) return result;
    {
        auto& registry = Owners();
        std::lock_guard<std::mutex> lock(registry.mutex);
        if (!request.state_->attached || request.state_->retired) return result;
        data->codeOwner = Select(data->module, request.state_->context);
        if (!data->codeOwner) return result;
        data->owner = request.state_;
        data->function = replacement;
    }
    result.data_ = std::move(data);
    return result;
}
LegacyRewriteOwner::Execution::Execution(std::shared_ptr<State> owner, std::shared_ptr<State> codeOwner,
        std::shared_ptr<void> storage, void* function)
    : owner_(std::move(owner)), codeOwner_(std::move(codeOwner)), storage_(std::move(storage)), function_(function) {}
bool LegacyRewriteOwner::Target::Uses(const void* context) const noexcept {
    return data_ && (data_->owner->context == context || data_->codeOwner->context == context);
}
LegacyRewriteOwner::Execution LegacyRewriteOwner::Target::Enter() const noexcept {
    if (!data_) return {};
    const SavedError error;
    auto& registry = Owners();
    std::lock_guard<std::mutex> lock(registry.mutex);
    const auto& owner = data_->owner;
    const auto& codeOwner = data_->codeOwner;
    if (!owner->attached || owner->retired || !codeOwner->attached || codeOwner->retired ||
        owner->executions == (std::numeric_limits<size_t>::max)() || codeOwner->executions == (std::numeric_limits<size_t>::max)()) return {};
    ++owner->executions;
    if (codeOwner != owner) ++codeOwner->executions;
    return Execution(owner, codeOwner, data_, data_->function);
}
LegacyRewriteOwner::Execution::Execution(Execution&& other) noexcept
    : owner_(std::move(other.owner_)), codeOwner_(std::move(other.codeOwner_)), storage_(std::move(other.storage_)),
      function_(std::exchange(other.function_, nullptr)) {}
LegacyRewriteOwner::Execution& LegacyRewriteOwner::Execution::operator=(Execution&& other) noexcept {
    if (this != &other) {
        Execution previous(std::move(*this));
        owner_ = std::move(other.owner_); codeOwner_ = std::move(other.codeOwner_);
        storage_ = std::move(other.storage_); function_ = std::exchange(other.function_, nullptr);
    }
    return *this;
}
void* LegacyRewriteOwner::Execution::Context() const noexcept { return owner_ ? owner_->context : nullptr; }
LegacyRewriteOwner::Execution::~Execution() {
    if (!owner_) return;
    const SavedError error;
    HWND windows[2]{}; UINT messages[2]{};
    {
        auto& registry = Owners();
        std::lock_guard<std::mutex> lock(registry.mutex);
        const std::shared_ptr<State> owners[] = {owner_, codeOwner_ != owner_ ? codeOwner_ : nullptr};
        for (unsigned i = 0; i < 2; ++i) if (owners[i]) {
            auto& state = *owners[i];
            --state.executions;
            if (state.retired && Drained(state)) { windows[i] = state.window; messages[i] = state.wakeMessage; }
        }
    }
    // Post and release the pinned replacement module after leaving the registry.
    for (unsigned i = 0; i < 2; ++i) if (windows[i] && messages[i]) Native().post(windows[i], messages[i], 0, 0);
    // LastError belongs to the completed call. Release DLL storage before the
    // saved error guard, including the last reference and its DllMain cleanup.
    storage_.reset();
}
}
