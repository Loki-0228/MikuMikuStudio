// Exercise the Facade through the public plugin lifecycle and a native scene
// service. The expected byte locations come from refs/mmd_plugin.h, independent
// of the production projection table.
#include "../../src/legacy_adapter/native_scene.hpp"
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {
unsigned checks = 0;
#define CHECK(value) do { ++checks; if (!(value)) throw std::runtime_error( \
    std::string(__FILE__) + ":" + std::to_string(__LINE__) + " " #value); } while (false)

template<class T> constexpr MmsHeader Header() { return {sizeof(T), 1, 0}; }
struct ExpectedFlag { std::uint64_t bit; std::size_t offset; };
constexpr std::array<ExpectedFlag, 11> expected{{
    {MMS_SCENE_EDITOR_GROUND_SHADOW, 0x13E8},
    {MMS_SCENE_EDITOR_CHARACTER_TRANSPARENCY, 0x9FA72},
    {MMS_SCENE_EDITOR_CAMERA_LIGHT_TRACKING, 0x9FCA0},
    {MMS_SCENE_EDITOR_PLAY_FROM_CURRENT_FRAME, 0x9FCA1},
    {MMS_SCENE_EDITOR_GROUND_SHADOW_TRANSPARENCY, 0x9FCA2},
    {MMS_SCENE_EDITOR_SELF_SHADOW, 0xA10F8},
    {MMS_SCENE_EDITOR_BLACK_BACKGROUND, 0xA1104},
    {MMS_SCENE_EDITOR_CHARACTER_HIDDEN, 0xA1105},
    {MMS_SCENE_EDITOR_WAV_ON_FRAME_MOVE, 0xA1106},
    {MMS_SCENE_EDITOR_FLOOR_VISIBLE, 0xA1107},
    {MMS_SCENE_EDITOR_WIREFRAME, 0xA1154},
}};
constexpr std::uint64_t allFlags = (UINT64_C(1) << 11) - 1;
constexpr std::size_t extent = 0xA1155, guard = 16;
constexpr std::uint8_t sentinel = 0xA5;

struct Image {
    std::vector<std::uint8_t> bytes = std::vector<std::uint8_t>(extent + 2 * guard, sentinel);
    void* Data() { return bytes.data() + guard; }
    void CheckProjection(std::uint64_t enabled) const {
        auto wanted = std::vector<std::uint8_t>(bytes.size(), sentinel);
        for (const auto& flag : expected) wanted[guard + flag.offset] = (enabled & flag.bit) ? 1 : 0;
        // Comparing the entire allocation checks neighboring bools, padding,
        // unrelated legacy fields, and guards on both sides of the passed span.
        CHECK(bytes == wanted);
    }
};

struct Host {
    MmsHostV1 api{};
    MmsSceneApiV1 scene{};
    MmsSceneEditorFlagsV1 flags{};
    MmsResult queryResult = MMS_OK, readResult = MMS_OK;
    unsigned queries = 0, reads = 0;
    bool validQuery = true, validReadHeader = true;
    std::function<void()> duringQuery, duringRead;

    Host() {
        api.h = Header<MmsHostV1>(); api.context = this; api.queryService = Query;
        scene.h = Header<MmsSceneApiV1>(); scene.context = this;
        scene.acquire = Acquire; scene.release = Release; scene.objects = Objects;
        scene.readChannel = ReadChannel; scene.acquireTextureImage = Texture;
        scene.readEditorFlags = Read;
        flags.h = Header<MmsSceneEditorFlagsV1>(); flags.known = allFlags;
    }
    static MmsResult MMS_CALL Query(void* context, MmsString id, std::uint32_t major,
        std::uint32_t minor, std::uint32_t bytes, void* out) {
        auto& self = *static_cast<Host*>(context);
        ++self.queries;
        self.validQuery = self.validQuery && id.data && id.bytes == 9 &&
            std::memcmp(id.data, "mms.scene", 9) == 0 && major == 1 && minor == 0 &&
            bytes == sizeof(MmsSceneApiV1) && out;
        if (self.duringQuery) self.duringQuery();
        if (self.queryResult != MMS_OK) return self.queryResult;
        if (!self.validQuery) return MMS_E_ARGUMENT;
        *static_cast<MmsSceneApiV1*>(out) = self.scene;
        return MMS_OK;
    }
    static MmsResult MMS_CALL Read(void* context, MmsSceneEditorFlagsV1* out) {
        auto& self = *static_cast<Host*>(context);
        ++self.reads;
        self.validReadHeader = self.validReadHeader && out &&
            out->h.size == sizeof(*out) && out->h.major == 1 && out->h.minor == 0;
        if (self.duringRead) self.duringRead();
        if (out) *out = self.flags;
        // Deliberately write the response even on error: callers must stage it
        // before touching a legacy destination, rather than rely on our fake.
        return self.readResult;
    }
    static MmsResult MMS_CALL Acquire(void*, const MmsSceneQueryV1*, MmsSnapshotV1*) { return MMS_E_UNSUPPORTED; }
    static void MMS_CALL Release(void*, MmsHandle) {}
    static MmsResult MMS_CALL Objects(void*, MmsHandle, MmsSpan*) { return MMS_E_UNSUPPORTED; }
    static MmsResult MMS_CALL ReadChannel(void*, MmsHandle, MmsObjectRef, std::uint32_t, MmsSpan*) { return MMS_E_UNSUPPORTED; }
    static MmsResult MMS_CALL Texture(void*, MmsHandle, MmsObjectRef, MmsId, MmsHandle*) { return MMS_E_UNSUPPORTED; }
};

MmsPluginApiV1 Plugin() {
    MmsPluginApiV1 api{};
    CHECK(MMSPluginGetApi(1, 0, sizeof(api), &api) == MMS_OK);
    CHECK(api.h.size == sizeof(api) && api.h.major == 1 && api.h.minor == 0);
    CHECK(api.create && api.start && api.onEvent && api.stop && api.destroy);
    return api;
}
struct Session {
    Host host;
    MmsPluginApiV1 api = Plugin();
    MmsCreateInfoV1 info{};
    void* instance = nullptr;
    Session() { info.h = Header<MmsCreateInfoV1>(); }
    void Create() { CHECK(api.create(&host.api, &info, &instance) == MMS_OK && instance); }
    void Start() { CHECK(api.start(instance) == MMS_OK); }
    void Destroy() {
        if (instance) { api.destroy(instance); instance = nullptr; }
    }
    ~Session() {
        if (instance) { api.stop(instance); api.destroy(instance); }
    }
};

void Negotiation() {
    const auto verifyRejected = [](std::uint32_t major, std::uint32_t minor, std::uint32_t bytes) {
        MmsPluginApiV1 api;
        std::memset(&api, sentinel, sizeof(api));
        const auto before = api;
        CHECK(MMSPluginGetApi(major, minor, bytes, &api) != MMS_OK);
        CHECK(std::memcmp(&api, &before, sizeof(api)) == 0);
    };
    verifyRejected(0, 0, sizeof(MmsPluginApiV1));
    verifyRejected(2, 0, sizeof(MmsPluginApiV1));
    verifyRejected(1, 1, sizeof(MmsPluginApiV1));
    verifyRejected(1, 0, sizeof(MmsPluginApiV1) - 1);
    CHECK(MMSPluginGetApi(1, 0, sizeof(MmsPluginApiV1), nullptr) != MMS_OK);

    Session session;
    const auto rejectedCreate = [&] {
        void* out = reinterpret_cast<void*>(std::uintptr_t(0x1234));
        CHECK(session.api.create(&session.host.api, &session.info, &out) != MMS_OK);
        CHECK(out == reinterpret_cast<void*>(std::uintptr_t(0x1234)));
    };
    for (const auto header : {MmsHeader{sizeof(MmsHostV1) - 1, 1, 0},
             MmsHeader{sizeof(MmsHostV1), 2, 0}, MmsHeader{sizeof(MmsHostV1), 1, 1}}) {
        session.host.api.h = header; rejectedCreate();
    }
    session.host.api.h = Header<MmsHostV1>();
    session.host.api.queryService = nullptr; rejectedCreate();
    session.host.api.queryService = Host::Query;
    for (const auto header : {MmsHeader{sizeof(MmsCreateInfoV1) - 1, 1, 0},
             MmsHeader{sizeof(MmsCreateInfoV1), 2, 0}, MmsHeader{sizeof(MmsCreateInfoV1), 1, 1}}) {
        session.info.h = header; rejectedCreate();
    }
    session.info.h = Header<MmsCreateInfoV1>();
    void* untouched = reinterpret_cast<void*>(std::uintptr_t(0x1234));
    CHECK(session.api.create(nullptr, &session.info, &untouched) != MMS_OK);
    CHECK(session.api.create(&session.host.api, nullptr, &untouched) != MMS_OK);
    CHECK(untouched == reinterpret_cast<void*>(std::uintptr_t(0x1234)));
    CHECK(session.api.create(&session.host.api, &session.info, nullptr) != MMS_OK);
    session.Create();
    CHECK(session.host.queries == 0);
    CHECK(session.api.stop(session.instance) == MMS_OK);
    CHECK(session.api.stop(session.instance) == MMS_OK);
    Image image;
    const auto before = image.bytes;
    CHECK(MMSFacadeProjectEditorFlags(image.Data(), extent) == MMS_E_NOT_READY);
    CHECK(image.bytes == before);
}

void Projection() {
    Session session; session.Create();
    void* duplicate = reinterpret_cast<void*>(std::uintptr_t(0x1234));
    CHECK(session.api.create(&session.host.api, &session.info, &duplicate) == MMS_E_CONFLICT);
    CHECK(duplicate == reinterpret_cast<void*>(std::uintptr_t(0x1234)));
    session.Start(); session.Start();
    CHECK(session.host.queries == 1 && session.host.validQuery);
    CHECK(session.api.create(&session.host.api, &session.info, &duplicate) == MMS_E_CONFLICT);
    const auto checkFlags = [&](std::uint64_t enabled) {
        session.host.flags.enabled = enabled;
        Image image;
        CHECK(MMSFacadeProjectEditorFlags(image.Data(), extent) == MMS_OK);
        image.CheckProjection(enabled);
    };
    checkFlags(0); checkFlags(allFlags);
    for (const auto& flag : expected) checkFlags(flag.bit);
    checkFlags(MMS_SCENE_EDITOR_FLOOR_VISIBLE | MMS_SCENE_EDITOR_SELF_SHADOW |
        MMS_SCENE_EDITOR_PLAY_FROM_CURRENT_FRAME | (UINT64_C(1) << 60));
    CHECK(session.host.validReadHeader);

    Image image;
    auto before = image.bytes;
    const auto reads = session.host.reads;
    CHECK(MMSFacadeProjectEditorFlags(nullptr, extent) != MMS_OK);
    CHECK(MMSFacadeProjectEditorFlags(image.Data(), extent - 1) != MMS_OK);
    CHECK(image.bytes == before && session.host.reads == reads);
    for (const auto result : {MMS_E_STALE, MMS_E_BUSY, MMS_E_NOT_READY, MMS_E_FAILED}) {
        session.host.readResult = result;
        CHECK(MMSFacadeProjectEditorFlags(image.Data(), extent) == result);
        CHECK(image.bytes == before);
    }
    session.host.readResult = MMS_OK;
    for (const auto header : {MmsHeader{sizeof(MmsSceneEditorFlagsV1) - 1, 1, 0},
             MmsHeader{sizeof(MmsSceneEditorFlagsV1), 2, 0}, MmsHeader{sizeof(MmsSceneEditorFlagsV1), 1, 1}}) {
        session.host.flags.h = header;
        CHECK(MMSFacadeProjectEditorFlags(image.Data(), extent) != MMS_OK);
        CHECK(image.bytes == before);
    }
    session.host.flags.h = Header<MmsSceneEditorFlagsV1>();
    for (const auto& flag : expected) {
        session.host.flags.known = allFlags & ~flag.bit;
        CHECK(MMSFacadeProjectEditorFlags(image.Data(), extent) != MMS_OK);
        CHECK(image.bytes == before);
    }
    session.host.flags.known = allFlags;

    MmsResult workerStart = MMS_OK, workerStop = MMS_OK, workerProject = MMS_OK;
    const auto workerReads = session.host.reads, workerQueries = session.host.queries;
    std::thread worker([&] {
        workerStart = session.api.start(session.instance);
        workerStop = session.api.stop(session.instance);
        workerProject = MMSFacadeProjectEditorFlags(image.Data(), extent);
    });
    worker.join();
    CHECK(workerStart == MMS_E_THREAD && workerStop == MMS_E_THREAD && workerProject == MMS_E_THREAD);
    CHECK(image.bytes == before && session.host.reads == workerReads && session.host.queries == workerQueries);

    CHECK(session.api.stop(session.instance) == MMS_OK);
    CHECK(session.api.stop(session.instance) == MMS_OK);
    CHECK(MMSFacadeProjectEditorFlags(image.Data(), extent) == MMS_E_NOT_READY);
    CHECK(image.bytes == before);
    session.Destroy();
    CHECK(MMSFacadeProjectEditorFlags(image.Data(), extent) == MMS_E_NOT_READY);
    CHECK(image.bytes == before);
    session.Create(); session.Start();
    session.host.flags.enabled = MMS_SCENE_EDITOR_WIREFRAME;
    CHECK(MMSFacadeProjectEditorFlags(image.Data(), extent) == MMS_OK);
    image.CheckProjection(MMS_SCENE_EDITOR_WIREFRAME);
}

void FailedStarts() {
    const auto run = [](const std::function<void(Host&)>& damage) {
        Session session; session.Create();
        damage(session.host);
        CHECK(session.api.start(session.instance) != MMS_OK);
        CHECK(session.host.queries == 1 && session.host.reads == 0);
        Image image; const auto before = image.bytes;
        CHECK(MMSFacadeProjectEditorFlags(image.Data(), extent) == MMS_E_NOT_READY);
        CHECK(image.bytes == before);
        CHECK(session.api.stop(session.instance) == MMS_OK);
        CHECK(session.api.stop(session.instance) == MMS_OK);
        session.Destroy();
        // A failed start must not retain the global projection owner and block
        // a subsequent independent plugin instance.
        Host replacement;
        session.host.api = replacement.api;
        session.host.api.context = &replacement;
        session.Create(); session.Start();
        replacement.flags.enabled = MMS_SCENE_EDITOR_GROUND_SHADOW;
        CHECK(MMSFacadeProjectEditorFlags(image.Data(), extent) == MMS_OK);
        image.CheckProjection(MMS_SCENE_EDITOR_GROUND_SHADOW);
        CHECK(session.api.stop(session.instance) == MMS_OK);
        session.Destroy();
    };
    for (const auto result : {MMS_E_NOT_FOUND, MMS_E_UNSUPPORTED, MMS_E_FAILED})
        run([=](Host& host) { host.queryResult = result; });
    run([](Host& host) { host.scene.readEditorFlags = nullptr; });
    run([](Host& host) { host.scene.h.size = sizeof(MmsSceneApiV1) - 1; });
    run([](Host& host) { host.scene.h.major = 2; });
    run([](Host& host) { host.scene.h.minor = 1; });

    Session retry;
    retry.Create();
    retry.host.queryResult = MMS_E_NOT_FOUND;
    CHECK(retry.api.start(retry.instance) == MMS_E_NOT_FOUND);
    retry.host.queryResult = MMS_OK;
    retry.Start();
    CHECK(retry.host.queries == 2);
    Image image;
    CHECK(MMSFacadeProjectEditorFlags(image.Data(), extent) == MMS_OK);
    image.CheckProjection(0);
    CHECK(retry.api.stop(retry.instance) == MMS_OK);
    CHECK(retry.api.start(retry.instance) == MMS_E_NOT_READY);
    const auto before = image.bytes;
    CHECK(MMSFacadeProjectEditorFlags(image.Data(), extent) == MMS_E_NOT_READY);
    CHECK(image.bytes == before);
}

void ReentrantLifecycle() {
    Session session; session.Create();
    MmsResult duringStart = MMS_OK;
    session.host.duringQuery = [&] { duringStart = session.api.stop(session.instance); };
    session.Start();
    CHECK(duringStart == MMS_E_BUSY);
    session.host.duringQuery = {};
    Image image;
    MmsResult nestedStop = MMS_OK, nestedProject = MMS_OK;
    Image nested;
    const auto nestedBefore = nested.bytes;
    session.host.duringRead = [&] {
        nestedStop = session.api.stop(session.instance);
        nestedProject = MMSFacadeProjectEditorFlags(nested.Data(), extent);
        session.api.destroy(session.instance);
    };
    session.host.flags.enabled = allFlags;
    CHECK(MMSFacadeProjectEditorFlags(image.Data(), extent) == MMS_OK);
    CHECK(nestedStop == MMS_E_BUSY && nestedProject == MMS_E_BUSY);
    CHECK(nested.bytes == nestedBefore);
    image.CheckProjection(allFlags);
    session.host.duringRead = {};
    Image next;
    CHECK(MMSFacadeProjectEditorFlags(next.Data(), extent) == MMS_OK);
    next.CheckProjection(allFlags);
    CHECK(session.api.stop(session.instance) == MMS_OK);
}

void ClosingEvents() {
    MmsEventV1 closing{};
    closing.h = Header<MmsEventV1>();
    closing.kind = MMS_EVENT_UI_CLOSING;
    {
        Session session; session.Create();
        auto invalid = closing; invalid.h.minor = 1;
        session.api.onEvent(session.instance, &invalid);
        session.Start();
        Image image;
        const auto before = image.bytes;
        session.host.duringRead = [&] { session.api.onEvent(session.instance, &closing); };
        CHECK(MMSFacadeProjectEditorFlags(image.Data(), extent) == MMS_E_NOT_READY);
        CHECK(image.bytes == before && session.host.reads == 1);
        session.host.duringRead = {};
        CHECK(MMSFacadeProjectEditorFlags(image.Data(), extent) == MMS_E_NOT_READY);
        CHECK(image.bytes == before && session.host.reads == 1);
    }
    {
        Session session; session.Create();
        session.host.duringQuery = [&] { session.api.onEvent(session.instance, &closing); };
        CHECK(session.api.start(session.instance) == MMS_E_NOT_READY);
        Image image;
        const auto before = image.bytes;
        CHECK(MMSFacadeProjectEditorFlags(image.Data(), extent) == MMS_E_NOT_READY);
        CHECK(image.bytes == before && session.host.reads == 0);
    }
}
}

int main() {
    try {
        Negotiation();
        Projection();
        FailedStarts();
        ReentrantLifecycle();
        ClosingEvents();
        std::printf("Facade native scene lifecycle and byte projection PASS checks=%u\n", checks);
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAIL %s\n", error.what());
        return 1;
    }
}
