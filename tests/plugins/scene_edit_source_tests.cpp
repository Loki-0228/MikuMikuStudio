#include "../../src/plugins/manager.hpp"
#include "scene_edit_source_fixture.hpp"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <new>
#include <stdexcept>
#include <string>
#include <thread>

// Only host allocations are intercepted: the probe remains a separate DLL.
// The setter hook narrows failure injection to the public host call itself.
static thread_local int allocationAfter = -1;
static thread_local unsigned allocationHits = 0;
void* operator new(std::size_t bytes) {
    if (allocationAfter == 0) { ++allocationHits; throw std::bad_alloc(); }
    if (allocationAfter > 0) --allocationAfter;
    if (void* value = std::malloc(bytes ? bytes : 1)) return value;
    throw std::bad_alloc();
}
void* operator new[](std::size_t bytes) { return ::operator new(bytes); }
void operator delete(void* value) noexcept { std::free(value); }
void operator delete[](void* value) noexcept { std::free(value); }
void operator delete(void* value, std::size_t) noexcept { std::free(value); }
void operator delete[](void* value, std::size_t) noexcept { std::free(value); }

namespace plugins = mikumikustudio::plugins;
namespace fixture = scene_edit_source_fixture;
namespace fs = std::filesystem;
using plugins::Header;
namespace {
unsigned checks = 0;
#define CHECK(value) do { ++checks; if (!(value)) throw std::runtime_error( \
    std::string(__FILE__) + ":" + std::to_string(__LINE__) + " " #value); } while (false)

template<class T> bool Same(const T& first, const T& second) {
    return std::memcmp(&first, &second, sizeof(T)) == 0;
}
MmsSceneEditSourceV1 SourceOutput() {
    MmsSceneEditSourceV1 result;
    std::memset(&result, 0xA7, sizeof(result));
    result.h = Header<MmsSceneEditSourceV1>();
    return result;
}
void NoVisibleWindows() {
    unsigned count = 0;
    CHECK(EnumThreadWindows(GetCurrentThreadId(), [](HWND window, LPARAM context) -> BOOL {
        if (IsWindowVisible(window)) ++*reinterpret_cast<unsigned*>(context);
        return TRUE;
    }, reinterpret_cast<LPARAM>(&count)) != FALSE);
    CHECK(count == 0);
}
struct Module {
    HMODULE handle = nullptr;
    fixture::StageFn stage = nullptr;
    fixture::QueryFn query = nullptr;
    fixture::EvidenceFn readEvidence = nullptr;
    fixture::HookFn hook = nullptr;
    explicit Module(const fs::path& path) {
        handle = LoadLibraryExW(fs::absolute(path).c_str(), nullptr,
            LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        CHECK(handle != nullptr);
        stage = reinterpret_cast<fixture::StageFn>(GetProcAddress(handle, "MMSSceneEditSourceProbeStage"));
        query = reinterpret_cast<fixture::QueryFn>(GetProcAddress(handle, "MMSSceneEditSourceProbeQuery"));
        readEvidence = reinterpret_cast<fixture::EvidenceFn>(GetProcAddress(handle, "MMSSceneEditSourceProbeEvidence"));
        hook = reinterpret_cast<fixture::HookFn>(GetProcAddress(handle, "MMSSceneEditSourceProbeHook"));
        CHECK(stage && query && readEvidence && hook);
    }
    Module(const Module&) = delete;
    Module& operator=(const Module&) = delete;
    ~Module() { if (handle) FreeLibrary(handle); }
    fixture::Evidence Evidence() const {
        fixture::Evidence value;
        CHECK(readEvidence(&value) == MMS_OK);
        return value;
    }
};
struct ProofControl {
    uint32_t flags = MMS_SCENE_EDIT_SOURCE_READABLE | MMS_SCENE_EDIT_SOURCE_WRITABLE;
    MmsResult result = MMS_OK;
    bool badHeader = false;
    uint64_t charge = 4096;
    unsigned queries = 0, destroyed = 0;
    void (*duringQuery)(void*) noexcept = nullptr;
    void* context = nullptr;
};
struct Proof final : plugins::SceneEditSourceProof {
    std::shared_ptr<ProofControl> control;
    explicit Proof(std::shared_ptr<ProofControl> value) : control(std::move(value)) {}
    ~Proof() override { ++control->destroyed; }
    MmsResult Query(MmsSceneEditSourceV1& out) const noexcept override {
        ++control->queries;
        // Only the wrapper may publish its borrowed handle and provenance kind.
        out = {Header<MmsSceneEditSourceV1>(), UINT64_C(0x1234), 99, control->flags};
        if (control->badHeader) out.h.size = 0;
        if (control->duringQuery) control->duringQuery(control->context);
        return control->result;
    }
    uint64_t RetainedBytes() const noexcept override { return control->charge; }
};
struct Provider {
    plugins::Manager* manager = nullptr;
    unsigned calls = 0;
    bool correctOrigin = true;
    MmsResult result = MMS_OK, proofResult = MMS_E_NOT_READY;
    MmsAccessoryAttachmentBatchEditV1 last{};
    std::array<MmsAccessoryAttachmentEditV1, 4> rows{};
    const MmsAccessoryAttachmentEditV1* receivedRows = nullptr;
    std::shared_ptr<plugins::SceneEditSourceProof> retained;
    MmsSceneEditSourceV1 source{};
    MmsResult Apply(const MmsAccessoryAttachmentBatchEditV1& request,
        const std::shared_ptr<plugins::SceneEditSourceProof>& proof) {
        ++calls;
        correctOrigin = correctOrigin && manager && manager->CanInvokeEdit();
        retained = proof;
        if (proof) {
            auto candidate = SourceOutput();
            proofResult = proof->Query(candidate);
            if (proofResult) return proofResult;
            source = candidate;
        }
        if (request.count > rows.size()) return MMS_E_FAILED;
        last = request;
        receivedRows = request.edits;
        for (uint32_t index = 0; index < request.count; ++index) rows[index] = request.edits[index];
        // Keep only its address for an alias check, never a readable buffer.
        last.edits = nullptr;
        return result;
    }
};
struct Host {
    Provider provider;
    std::unique_ptr<plugins::Manager> manager;
    explicit Host(const fs::path& root, bool withProvider = true) {
        CHECK(fs::create_directories(root / "plugins"));
        manager = std::make_unique<plugins::Manager>(root / "data", [](const std::string&) {});
        provider.manager = manager.get();
        if (withProvider) manager->SetSceneObjectEdit({}, {}, {}, {}, {},
            [this](const MmsAccessoryAttachmentBatchEditV1& request,
                const std::shared_ptr<plugins::SceneEditSourceProof>& proof) {
                return provider.Apply(request, proof);
            });
        manager->Load(root / "plugins");
        CHECK(manager->Status().empty());
    }
    void Attach(const Module& module) {
        CHECK(manager->AttachInternalPlugin(module.handle, "org.example.scene-edit-source") == MMS_OK);
        const auto status = manager->Status();
        CHECK(status.size() == 1 && status[0].stage == "started");
    }
    ~Host() { if (manager) manager->Stop(); }
};
struct Batch {
    std::array<MmsAccessoryAttachmentEditV1, 2> rows{{
        {Header<MmsAccessoryAttachmentEditV1>(), {{101, 201}, 11}, {{401, 501}, 31}, {601, 701}},
        {Header<MmsAccessoryAttachmentEditV1>(), {{102, 202}, 12}, {{402, 502}, 32}, {602, 702}},
    }};
    MmsAccessoryAttachmentBatchEditV1 request{Header<MmsAccessoryAttachmentBatchEditV1>(), 2, 0, rows.data(), 0};
};
void SourceFailure(const Module& module, MmsResult expected) {
    auto out = SourceOutput();
    const auto before = out;
    CHECK(module.stage(fixture::ReadSource, nullptr, &out) == expected);
    CHECK(Same(out, before));
}
void ProofFailure(const std::shared_ptr<plugins::SceneEditSourceProof>& proof, MmsResult expected) {
    auto out = SourceOutput();
    const auto before = out;
    CHECK(proof->Query(out) == expected);
    CHECK(Same(out, before));
}
MmsSceneEditSourceV1 ReadSource(const Module& module, MmsHandle handle, uint32_t flags) {
    auto out = SourceOutput();
    CHECK(module.stage(fixture::ReadSource, nullptr, &out) == MMS_OK);
    CHECK(out.h.size == sizeof(out) && out.h.major == 1 && out.h.minor == 0);
    CHECK(out.source == handle && out.kind == MMS_SCENE_EDIT_SOURCE_HOST_COMMAND && out.flags == flags);
    return out;
}
void Tables(const Module& module, bool hasSetter) {
    static_assert(sizeof(MmsSceneEditApiV1) == 72, "complete scene.edit 1.0 table");
    for (uint32_t size : {0u, 24u, 48u, 56u, 64u, 71u}) {
        alignas(MmsSceneEditApiV1) std::array<unsigned char, sizeof(MmsSceneEditApiV1) + 16> bytes;
        bytes.fill(0xB9); const auto before = bytes;
        CHECK(module.query(1, 0, size, bytes.data()) == MMS_E_ARGUMENT);
        CHECK(bytes == before);
    }
    for (uint32_t minor : {1u, 2u, 3u}) {
        alignas(MmsSceneEditApiV1) std::array<unsigned char, sizeof(MmsSceneEditApiV1) + 16> bytes;
        bytes.fill(0xB9); const auto before = bytes;
        CHECK(module.query(1, minor, sizeof(MmsSceneEditApiV1), bytes.data()) == MMS_E_VERSION);
        CHECK(bytes == before);
    }
    struct Guarded { MmsSceneEditApiV1 api{}; std::array<unsigned char, 16> canary; } out;
    out.canary.fill(0xB9);
    CHECK(module.query(1, 0, sizeof(out.api), &out.api) == MMS_OK);
    CHECK(out.api.h.size == sizeof(out.api) && out.api.h.major == 1 && out.api.h.minor == 0);
    CHECK(out.api.context && out.api.readEditSource);
    CHECK(bool(out.api.setAccessoryAttachments) == hasSetter);
    CHECK(!out.api.removeAccessory && !out.api.importAccessory && !out.api.removeModel &&
        !out.api.importModel && !out.api.setAccessoryAttachment);
    for (auto byte : out.canary) CHECK(byte == 0xB9);
}

void OriginAndValidation(const fs::path& root, const Module& module) {
    Host host(root); host.Attach(module);
    NoVisibleWindows(); Tables(module, true);
    SourceFailure(module, MMS_E_NOT_READY);
    Batch input;
    auto& provider = host.provider;
    for (uint32_t stage : {fixture::DirectBatch, fixture::StateBatch, fixture::NestedStateBatch}) {
        CHECK(module.stage(stage, &input.request, nullptr) == MMS_E_BUSY);
        CHECK(provider.calls == 0);
    }
    CHECK(module.Evidence().stateWrites == 2);
    CHECK(module.stage(fixture::CommandBatch, &input.request, nullptr) == MMS_OK);
    CHECK(provider.calls == 1 && !provider.retained && provider.correctOrigin);
    CHECK(provider.last.count == 2 && provider.last.source == 0 && !provider.last.reserved);
    CHECK(Same(provider.rows, std::array<MmsAccessoryAttachmentEditV1, 4>{input.rows[0], input.rows[1], {}, {}}));
    CHECK(provider.receivedRows != input.rows.data());

    CHECK(module.stage(fixture::QueueBatch, &input.request, nullptr) == MMS_OK);
    CHECK(provider.calls == 1 && module.Evidence().pending == 1);
    CHECK(module.stage(fixture::PollTask, nullptr, nullptr) == MMS_E_NOT_READY);
    host.manager->Drain();
    CHECK(module.stage(fixture::PollTask, nullptr, nullptr) == MMS_OK);
    CHECK(provider.calls == 2 && !provider.retained && provider.correctOrigin);
    CHECK(module.Evidence().tasks == 1 && module.Evidence().pending == 0);
    host.manager->Drain(); CHECK(provider.calls == 2);

    auto out = SourceOutput(); const auto before = out;
    MmsResult read = MMS_OK, write = MMS_OK;
    std::thread worker([&] {
        read = module.stage(fixture::ReadSource, nullptr, &out);
        write = module.stage(fixture::DirectBatch, &input.request, nullptr);
    });
    worker.join();
    CHECK(read == MMS_E_THREAD && write == MMS_E_THREAD && Same(out, before));
    CHECK(provider.calls == 2);

    const auto validHeader = input.request.h;
    for (MmsHeader invalid : {MmsHeader{31, 1, 0}, MmsHeader{32, 2, 0}, MmsHeader{32, 1, 1}}) {
        input.request.h = invalid;
        CHECK(module.stage(fixture::CommandBatch, &input.request, nullptr) == MMS_E_ARGUMENT);
        CHECK(provider.calls == 2);
    }
    input.request.h = validHeader;
    CHECK(module.stage(fixture::CommandBatch, nullptr, nullptr) == MMS_E_ARGUMENT);
    input.request.reserved = 1;
    CHECK(module.stage(fixture::CommandBatch, &input.request, nullptr) == MMS_E_ARGUMENT);
    input.request.reserved = 0;
    input.request.count = 1024u * 1024u / sizeof(MmsAccessoryAttachmentEditV1) + 1;
    CHECK(module.stage(fixture::CommandBatch, &input.request, nullptr) == MMS_E_ARGUMENT);
    input.request.count = 1; input.request.edits = nullptr;
    CHECK(module.stage(fixture::CommandBatch, &input.request, nullptr) == MMS_E_ARGUMENT);
    input.request.count = 2; input.request.edits = input.rows.data();
    for (MmsHeader invalid : {MmsHeader{71, 1, 0}, MmsHeader{72, 2, 0}, MmsHeader{72, 1, 1}}) {
        input.rows[1].h = invalid;
        CHECK(module.stage(fixture::CommandBatch, &input.request, nullptr) == MMS_E_ARGUMENT);
        CHECK(provider.calls == 2);
    }
    input.rows[1].h = Header<MmsAccessoryAttachmentEditV1>();
    CHECK(provider.calls == 2);
    input.request.count = 0; // A valid but unused input pointer must not be retained.
    CHECK(module.stage(fixture::CommandBatch, &input.request, nullptr) == MMS_OK);
    CHECK(provider.calls == 3 && provider.last.count == 0 && provider.receivedRows == nullptr);
    input.request.edits = nullptr;
    CHECK(module.stage(fixture::CommandBatch, &input.request, nullptr) == MMS_OK);
    CHECK(provider.calls == 4);
    provider.result = MMS_E_CONFLICT;
    CHECK(module.stage(fixture::CommandBatch, &input.request, nullptr) == MMS_E_CONFLICT);
    CHECK(provider.calls == 5 && provider.correctOrigin);
    std::puts("PASS complete 1.0 table, command/task origins, thread and batch-header gates");
}

void SourceLifetime(const fs::path& root, const Module& module) {
    Host host(root); host.Attach(module);
    auto control = std::make_shared<ProofControl>();
    auto original = std::make_shared<Proof>(control);
    auto scope = host.manager->EnterHostSceneEditSource(original);
    const auto first = scope->Handle();
    CHECK(first != 0 && first > UINT32_MAX);
    ReadSource(module, first, control->flags);
    Batch input; input.request.source = first;
    CHECK(module.stage(fixture::DirectBatch, &input.request, nullptr) == MMS_E_BUSY);
    CHECK(host.provider.calls == 0);
    CHECK(module.stage(fixture::CommandBatch, &input.request, nullptr) == MMS_OK);
    CHECK(host.provider.calls == 1 && host.provider.retained && host.provider.retained.get() != original.get());
    auto retained = host.provider.retained;
    const auto charge = retained->RetainedBytes();
    CHECK(charge > original->RetainedBytes() && charge < UINT64_MAX);
    CHECK(host.provider.source.source == first && host.provider.source.flags == control->flags);
    bool nested = false;
    try { host.manager->EnterHostSceneEditSource(original); }
    catch (const std::invalid_argument&) { nested = true; }
    CHECK(nested);
    bool foreign = false;
    std::thread worker([&] {
        try { host.manager->EnterHostSceneEditSource(original); }
        catch (const std::invalid_argument&) { foreign = true; }
    });
    worker.join(); CHECK(foreign);
    ReadSource(module, first, control->flags);

    for (MmsHandle invalid : {MmsHandle{1}, MmsHandle{UINT32_MAX}, first + 1}) {
        input.request.source = invalid;
        CHECK(module.stage(fixture::CommandBatch, &input.request, nullptr) == MMS_E_STALE);
        CHECK(host.provider.calls == 1);
    }
    input.request.source = first;
    auto out = SourceOutput();
    const auto queryCount = control->queries;
    CHECK(module.stage(fixture::ReadSource, nullptr, nullptr) == MMS_E_ARGUMENT);
    for (MmsHeader invalid : {MmsHeader{23, 1, 0}, MmsHeader{24, 2, 0}, MmsHeader{24, 1, 1}}) {
        out = SourceOutput(); out.h = invalid; const auto saved = out;
        CHECK(module.stage(fixture::ReadSource, nullptr, &out) == MMS_E_ARGUMENT);
        CHECK(Same(out, saved) && control->queries == queryCount);
    }
    control->flags = MMS_SCENE_EDIT_SOURCE_READABLE;
    ReadSource(module, first, control->flags);
    control->flags = 0;
    ReadSource(module, first, 0);
    for (uint32_t flags : {MMS_SCENE_EDIT_SOURCE_WRITABLE, uint32_t{4}, uint32_t{7}}) {
        control->flags = flags;
        SourceFailure(module, MMS_E_FAILED);
        ProofFailure(retained, MMS_E_FAILED);
    }
    control->flags = MMS_SCENE_EDIT_SOURCE_READABLE | MMS_SCENE_EDIT_SOURCE_WRITABLE;
    control->badHeader = true;
    SourceFailure(module, MMS_E_FAILED);
    control->badHeader = false; control->result = MMS_E_STALE;
    SourceFailure(module, MMS_E_STALE);
    control->result = MMS_OK;

    auto foreignOut = SourceOutput(); const auto foreignBefore = foreignOut;
    MmsResult foreignResult = MMS_OK;
    const auto preThreadQueries = control->queries;
    std::thread proofThread([&] { foreignResult = retained->Query(foreignOut); });
    proofThread.join();
    CHECK(foreignResult == MMS_E_THREAD && Same(foreignOut, foreignBefore));
    CHECK(control->queries == preThreadQueries);

    CHECK(module.stage(fixture::QueueBatch, &input.request, nullptr) == MMS_OK);
    scope.reset();
    SourceFailure(module, MMS_E_NOT_READY);
    ProofFailure(retained, MMS_E_STALE);
    CHECK(retained->RetainedBytes() == charge);
    host.manager->Drain();
    CHECK(module.stage(fixture::PollTask, nullptr, nullptr) == MMS_E_STALE);
    CHECK(host.provider.calls == 1);
    CHECK(module.stage(fixture::CommandBatch, &input.request, nullptr) == MMS_E_STALE);
    CHECK(host.provider.calls == 1);
    auto next = host.manager->EnterHostSceneEditSource(original);
    const auto second = next->Handle(); CHECK(second != first);
    ReadSource(module, second, control->flags);
    CHECK(module.stage(fixture::CommandBatch, &input.request, nullptr) == MMS_E_STALE);
    CHECK(host.provider.calls == 1);
    input.request.source = second;
    CHECK(module.stage(fixture::CommandBatch, &input.request, nullptr) == MMS_OK);
    CHECK(host.provider.calls == 2);
    std::weak_ptr<Proof> weakOriginal = original;
    original.reset();
    CHECK(!weakOriginal.expired() && control->destroyed == 0);
    next.reset();
    CHECK(weakOriginal.expired() && control->destroyed == 1);
    ProofFailure(host.provider.retained, MMS_E_STALE);
    CHECK(host.provider.retained->RetainedBytes() > control->charge);

    control = std::make_shared<ProofControl>(); control->charge = UINT64_MAX;
    original = std::make_shared<Proof>(control);
    scope = host.manager->EnterHostSceneEditSource(original);
    input.request.source = scope->Handle();
    CHECK(module.stage(fixture::CommandBatch, &input.request, nullptr) == MMS_OK);
    CHECK(host.provider.retained->RetainedBytes() == UINT64_MAX);
    scope.reset();
    std::puts("PASS borrowed source roles, flags, retained charge and non-reused scope lifecycle");
}

struct Mutation {
    MmsAccessoryAttachmentBatchEditV1* batch;
    MmsAccessoryAttachmentEditV1* rows;
    unsigned calls = 0;
};
void MutateCaller(void* context) noexcept {
    auto& value = *static_cast<Mutation*>(context);
    ++value.calls;
    value.batch->h = {}; value.batch->count = 0; value.batch->reserved = 77; value.batch->source = 0;
    value.rows[0] = {}; value.rows[1] = {};
}
void EndScope(void* context) noexcept {
    static_cast<std::unique_ptr<plugins::ScopedHostSceneEditSource>*>(context)->reset();
}
void CopiedInputs(const fs::path& root, const Module& module) {
    Host host(root); host.Attach(module);
    auto control = std::make_shared<ProofControl>();
    auto original = std::make_shared<Proof>(control);
    auto scope = host.manager->EnterHostSceneEditSource(original);
    Batch input; input.request.source = scope->Handle();
    const auto expectedRows = input.rows;
    const auto expectedBatch = input.request;
    Mutation mutation{&input.request, input.rows.data()};
    control->duringQuery = MutateCaller; control->context = &mutation;
    CHECK(module.stage(fixture::CommandBatch, &input.request, nullptr) == MMS_OK);
    CHECK(mutation.calls == 1 && input.request.count == 0 && input.request.reserved == 77);
    CHECK(host.provider.calls == 1 && host.provider.last.count == expectedBatch.count);
    CHECK(host.provider.last.source == expectedBatch.source && host.provider.last.reserved == 0);
    CHECK(Same(host.provider.last.h, expectedBatch.h));
    CHECK(Same(host.provider.rows[0], expectedRows[0]) && Same(host.provider.rows[1], expectedRows[1]));
    CHECK(host.provider.receivedRows != input.rows.data());
    control->duringQuery = nullptr;

    input.rows = expectedRows; input.request = expectedBatch;
    input.rows[1].h.minor = 1;
    const auto malformed = input.rows;
    const auto queries = control->queries;
    control->duringQuery = MutateCaller;
    CHECK(module.stage(fixture::CommandBatch, &input.request, nullptr) == MMS_E_ARGUMENT);
    CHECK(host.provider.calls == 1 && mutation.calls == 1 && control->queries == queries);
    CHECK(Same(input.rows, malformed));

    // A host cancellation during validation invalidates the local candidate.
    // The proof wrapper must not publish the successful underlying result.
    control->duringQuery = EndScope; control->context = &scope;
    SourceFailure(module, MMS_E_STALE);
    CHECK(!scope);
    SourceFailure(module, MMS_E_NOT_READY);
    std::puts("PASS full input copy before proof callbacks and cancellation-safe source output");
}

void MMS_CALL AllocationHook(void* context, uint32_t entering) {
    allocationAfter = entering ? *static_cast<int*>(context) : -1;
}
void AllocationFailures(const fs::path& root, const Module& module) {
    Host host(root); host.Attach(module);
    auto control = std::make_shared<ProofControl>();
    auto original = std::make_shared<Proof>(control);
    MmsHandle previous = 0;
    // Object, charged control block and owning scope are separately fallible.
    for (int after : {0, 1, 2}) {
        const auto owners = original.use_count();
        bool failed = false;
        allocationHits = 0; allocationAfter = after;
        try { host.manager->EnterHostSceneEditSource(original); }
        catch (const std::bad_alloc&) { failed = true; }
        catch (...) { allocationAfter = -1; throw; }
        allocationAfter = -1;
        CHECK(failed && allocationHits == 1 && original.use_count() == owners);
        CHECK(control->queries == 0);
        SourceFailure(module, MMS_E_NOT_READY);
        auto retry = host.manager->EnterHostSceneEditSource(original);
        CHECK(retry->Handle() && retry->Handle() != previous);
        previous = retry->Handle();
        retry.reset();
    }
    Batch input;
    const auto originalRows = input.rows;
    int after = 0;
    CHECK(module.hook(AllocationHook, &after) == MMS_OK);
    allocationHits = 0;
    CHECK(module.stage(fixture::CommandBatch, &input.request, nullptr) == MMS_E_MEMORY);
    CHECK(allocationAfter == -1 && allocationHits == 1);
    CHECK(host.provider.calls == 0 && Same(input.rows, originalRows));
    // Empty batches do not prepare a row buffer, even with a valid unused pointer.
    input.request.count = 0;
    allocationHits = 0;
    CHECK(module.stage(fixture::CommandBatch, &input.request, nullptr) == MMS_OK);
    CHECK(allocationAfter == -1 && allocationHits == 0);
    CHECK(host.provider.calls == 1 && host.provider.receivedRows == nullptr);
    CHECK(module.hook(nullptr, nullptr) == MMS_OK);
    input.request.count = 2;
    CHECK(module.stage(fixture::CommandBatch, &input.request, nullptr) == MMS_OK);
    CHECK(host.provider.calls == 2);
    std::puts("PASS preparation and batch-copy allocation failure without a published source or partial handoff");
}

MmsHandle StopAndDestroy(const fs::path& root, const Module& module) {
    Host host(root); host.Attach(module);
    auto control = std::make_shared<ProofControl>();
    auto original = std::make_shared<Proof>(control);
    auto scope = host.manager->EnterHostSceneEditSource(original);
    const auto oldHandle = scope->Handle();
    Batch input; input.request.source = oldHandle;
    CHECK(module.stage(fixture::CommandBatch, &input.request, nullptr) == MMS_OK);
    auto retained = host.provider.retained;
    const auto charge = retained->RetainedBytes();
    CHECK(host.manager->Stop());
    auto evidence = module.Evidence();
    CHECK(evidence.closing == 1 && evidence.closingRead == MMS_E_NOT_READY);
    CHECK(evidence.stopped == 1 && evidence.stoppingRead == MMS_E_NOT_READY && evidence.destroyed == 1);
    const auto queries = control->queries;
    ProofFailure(retained, MMS_E_NOT_READY);
    CHECK(control->queries == queries && retained->RetainedBytes() == charge);
    bool refused = false;
    try { host.manager->EnterHostSceneEditSource(original); }
    catch (const std::invalid_argument&) { refused = true; }
    CHECK(refused);
    scope.reset(); original.reset();
    CHECK(control->destroyed == 1);
    host.manager.reset();
    ProofFailure(retained, MMS_E_NOT_READY);
    NoVisibleWindows();
    std::puts("PASS source invalidation before UI_CLOSING, plugin stop and manager destruction");
    return oldHandle;
}

void FreshManager(const fs::path& root, const Module& module, MmsHandle oldHandle) {
    Host host(root); host.Attach(module);
    auto original = std::make_shared<Proof>(std::make_shared<ProofControl>());
    auto scope = host.manager->EnterHostSceneEditSource(original);
    CHECK(scope->Handle() != oldHandle);
    Batch input; input.request.source = oldHandle;
    CHECK(module.stage(fixture::CommandBatch, &input.request, nullptr) == MMS_E_STALE);
    CHECK(host.provider.calls == 0);
    input.request.source = scope->Handle();
    CHECK(module.stage(fixture::QueueBatch, &input.request, nullptr) == MMS_OK);
    host.manager->Drain();
    CHECK(module.stage(fixture::PollTask, nullptr, nullptr) == MMS_OK);
    CHECK(host.provider.calls == 1 && host.provider.retained && host.provider.correctOrigin);
    CHECK(host.provider.source.source == scope->Handle());
    std::puts("PASS old source cannot revive in a fresh manager; trusted queued source remains usable");
}

void TrustedWithoutWriters(const fs::path& root, const Module& module) {
    Host host(root, false); host.Attach(module);
    Tables(module, false);
    SourceFailure(module, MMS_E_NOT_READY);
    auto original = std::make_shared<Proof>(std::make_shared<ProofControl>());
    auto scope = host.manager->EnterHostSceneEditSource(original);
    ReadSource(module, scope->Handle(), MMS_SCENE_EDIT_SOURCE_READABLE | MMS_SCENE_EDIT_SOURCE_WRITABLE);
    std::puts("PASS trusted read service without any scene edit provider");
}

void OrdinaryRole(const fs::path& root, const fs::path& sourceDll) {
    const auto package = root / "plugins/third-party";
    CHECK(fs::create_directories(package));
    const auto entry = package / "scene_edit_source_external.dll";
    CHECK(fs::copy_file(sourceDll, entry));
    CHECK(!fs::exists(package / "plugin.json"));
    Module module(entry);
    Provider provider;
    plugins::Manager manager(root / "data", [](const std::string&) {});
    provider.manager = &manager;
    manager.SetSceneObjectEdit({}, {}, {}, {}, {}, [&](const MmsAccessoryAttachmentBatchEditV1& request,
        const std::shared_ptr<plugins::SceneEditSourceProof>& proof) { return provider.Apply(request, proof); });
    manager.Load(root / "plugins");
    const auto status = manager.Status();
    CHECK(status.size() == 1 && status[0].stage == "started");
    CHECK(status[0].id.rfind("auto.native.", 0) == 0);
    Tables(module, true);
    SourceFailure(module, MMS_E_UNSUPPORTED);
    auto original = std::make_shared<Proof>(std::make_shared<ProofControl>());
    auto scope = manager.EnterHostSceneEditSource(original);
    SourceFailure(module, MMS_E_UNSUPPORTED);
    Batch input; input.request.source = scope->Handle();
    CHECK(module.stage(fixture::CommandBatch, &input.request, nullptr) == MMS_E_UNSUPPORTED);
    CHECK(provider.calls == 0);
    // Attaching an already ordinary client must not silently upgrade its role.
    CHECK(manager.AttachInternalPlugin(module.handle, status[0].id) == MMS_OK);
    SourceFailure(module, MMS_E_UNSUPPORTED);
    input.request.source = 0;
    CHECK(module.stage(fixture::CommandBatch, &input.request, nullptr) == MMS_OK);
    CHECK(provider.calls == 1 && !provider.retained && provider.correctOrigin);
    CHECK(module.stage(fixture::QueueBatch, &input.request, nullptr) == MMS_OK);
    manager.Drain();
    CHECK(module.stage(fixture::PollTask, nullptr, nullptr) == MMS_OK);
    CHECK(provider.calls == 2 && !provider.retained && provider.correctOrigin);
    CHECK(module.stage(fixture::DirectBatch, &input.request, nullptr) == MMS_E_BUSY);
    CHECK(module.stage(fixture::NestedStateBatch, &input.request, nullptr) == MMS_E_BUSY);
    CHECK(provider.calls == 2);
    scope.reset();
    CHECK(manager.Stop());
    NoVisibleWindows();
    CHECK(!fs::exists(package / "plugin.json"));
    std::puts("PASS manifestless ordinary discovery cannot acquire trusted provenance; source-zero edits remain available");
}
}

int wmain(int argc, wchar_t** argv) {
    try {
        CHECK(argc == 3);
        const auto source = fs::absolute(argv[2]);
        CHECK(fs::is_regular_file(source));
        const auto root = fs::absolute(argv[1]) / (L"scene-edit-source-" +
            std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
        CHECK(fs::create_directories(root));
        Module module(source);
        OriginAndValidation(root / "origin", module);
        SourceLifetime(root / "lifetime", module);
        CopiedInputs(root / "copies", module);
        AllocationFailures(root / "allocation", module);
        const auto retired = StopAndDestroy(root / "stop", module);
        FreshManager(root / "fresh-manager", module, retired);
        TrustedWithoutWriters(root / "trusted-read", module);
        OrdinaryRole(root / "ordinary", source);
        NoVisibleWindows();
        std::printf("PASS scene.edit source Manager fixture: %u checks; no visible windows\n", checks);
        return 0;
    } catch (const std::exception& error) {
        allocationAfter = -1;
        std::fprintf(stderr, "FAIL %s\n", error.what());
        return 1;
    }
}
