// Integrate the Facade's native factory with the real manager and scene store.
// Linking native_scene.cpp into this EXE deliberately makes the existing EXE
// module the plugin: no extra Facade copy or discovery manifest is involved.
#include "../../src/plugins/manager.hpp"
#include "../../src/legacy_adapter/native_scene.hpp"
#include <array>
#include <cstdio>
#include <functional>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace plugins = mikumikustudio::plugins;
namespace fs = std::filesystem;
namespace {
unsigned checks = 0;
#define CHECK(value) do { ++checks; if (!(value)) throw std::runtime_error( \
    std::string(__FILE__) + ":" + std::to_string(__LINE__) + " " #value); } while (false)

constexpr char identity[] = "org.mikumikustudio.facade";
constexpr std::uint64_t allFlags = (UINT64_C(1) << 11) - 1;
constexpr std::size_t extent = 0xA1155, guard = 16;
constexpr unsigned char sentinel = 0xC7;
struct ExpectedFlag { std::uint64_t bit; std::size_t offset; };
// Independent reference offsets, not the production projection lookup table.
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

struct Image {
    std::vector<unsigned char> bytes = std::vector<unsigned char>(extent + 2 * guard, sentinel);
    void* Data() { return bytes.data() + guard; }
    void Check(std::uint64_t enabled) const {
        auto wanted = std::vector<unsigned char>(bytes.size(), sentinel);
        for (const auto& field : expected) wanted[guard + field.offset] = (enabled & field.bit) ? 1 : 0;
        CHECK(bytes == wanted);
    }
};

struct Fixture {
    fs::path root;
    unsigned reads = 0, captures = 0;
    std::uint64_t enabled = 0, known = allFlags;
    MmsResult readResult = MMS_OK;
    std::function<void()> duringRead;
    std::vector<std::string> logs;
    std::shared_ptr<plugins::SceneStore> scene;

    explicit Fixture(fs::path path) : root(std::move(path)) {
        CHECK(fs::create_directories(root / "plugins"));
        scene = std::make_shared<plugins::SceneStore>(
            [this](const MmsSceneQueryV1&, std::shared_ptr<const plugins::SceneData>&) {
                ++captures;
                return MMS_E_UNSUPPORTED;
            }, std::function<bool(MmsId)>{}, plugins::SceneStore::TextureCapture{},
            [this](MmsSceneEditorFlagsV1& flags) {
                ++reads;
                if (duringRead) duringRead();
                flags = {plugins::Header<MmsSceneEditorFlagsV1>(), known, enabled};
                return readResult;
            });
    }
    std::unique_ptr<plugins::Manager> Open() {
        auto manager = std::make_unique<plugins::Manager>(root / "data",
            [this](const std::string& message) { logs.push_back(message); },
            std::function<void()>{}, false, scene);
        manager->Load(root / "plugins");
        CHECK(manager->Status().empty());
        return manager;
    }
    void Project(std::uint64_t value) {
        enabled = value;
        const auto before = reads;
        Image image;
        CHECK(MMSFacadeProjectEditorFlags(image.Data(), extent) == MMS_OK);
        image.Check(value);
        CHECK(reads == before + 1);
        CHECK(captures == 0);
    }
};

void NoVisibleTestWindow() {
    unsigned visible = 0;
    CHECK(EnumThreadWindows(GetCurrentThreadId(), [](HWND window, LPARAM context) -> BOOL {
        if (IsWindowVisible(window)) ++*reinterpret_cast<unsigned*>(context);
        return TRUE;
    }, reinterpret_cast<LPARAM>(&visible)) != FALSE);
    CHECK(visible == 0);
}

plugins::PluginStatus Status(const plugins::Manager& manager, const std::string& id) {
    const auto all = manager.Status();
    const auto found = std::find_if(all.begin(), all.end(), [&](const auto& status) { return status.id == id; });
    CHECK(found != all.end());
    return *found;
}

void BindingAndRetirement(const fs::path& root, HMODULE executable) {
    Fixture fixture(root);
    {
        auto manager = fixture.Open();
        NoVisibleTestWindow();
        CHECK(manager->AttachInternalPlugin(executable, identity) == MMS_OK);
        CHECK(fixture.reads == 0 && fixture.captures == 0);
        CHECK(Status(*manager, identity).stage == "started");
        CHECK(manager->Status().size() == 1);
        CHECK(manager->AttachInternalPlugin(executable, identity) == MMS_OK);
        CHECK(manager->Status().size() == 1);
        CHECK(fixture.reads == 0 && fixture.captures == 0);

        fixture.Project(0);
        fixture.Project(allFlags);
        for (const auto& field : expected) fixture.Project(field.bit);
        fixture.Project(MMS_SCENE_EDITOR_SELF_SHADOW | MMS_SCENE_EDITOR_FLOOR_VISIBLE |
            MMS_SCENE_EDITOR_GROUND_SHADOW_TRANSPARENCY | (UINT64_C(1) << 61));

        for (std::uint64_t generation : {UINT64_C(2), UINT64_C(9)}) {
            MmsCodeEventV1 reset{plugins::Header<MmsCodeEventV1>(), static_cast<std::uint32_t>(generation), 0};
            manager->Event(MMS_EVENT_SCENE_RESET, {&reset, sizeof(reset)}, 1,
                {{UINT64_C(0x1234), UINT64_C(0x5678)}, generation});
            fixture.Project(generation & allFlags);
            CHECK(Status(*manager, identity).stage == "started");
        }

        const auto before = fixture.reads;
        Image refused;
        const auto original = refused.bytes;
        fixture.known &= ~MMS_SCENE_EDITOR_WIREFRAME;
        CHECK(MMSFacadeProjectEditorFlags(refused.Data(), extent) == MMS_E_UNSUPPORTED);
        CHECK(refused.bytes == original);
        fixture.known = allFlags;
        fixture.readResult = MMS_E_STALE;
        CHECK(MMSFacadeProjectEditorFlags(refused.Data(), extent) == MMS_E_STALE);
        CHECK(refused.bytes == original);
        fixture.readResult = MMS_OK;
        CHECK(fixture.reads == before + 2 && fixture.captures == 0);
        fixture.Project(MMS_SCENE_EDITOR_BLACK_BACKGROUND);

        for (const std::string id : {"", "Bad.Uppercase", "invalid id", "org/example"})
            CHECK(manager->AttachInternalPlugin(executable, id) == MMS_E_ARGUMENT);
        CHECK(manager->AttachInternalPlugin(nullptr, "org.example.null") == MMS_E_ARGUMENT);
        const auto foreign = GetModuleHandleW(L"kernel32.dll");
        CHECK(foreign && foreign != executable);
        CHECK(manager->AttachInternalPlugin(foreign, identity) == MMS_E_CONFLICT);
        CHECK(manager->AttachInternalPlugin(foreign, "org.example.foreign") == MMS_E_NOT_FOUND);

        const auto preThreadReads = fixture.reads;
        MmsResult attachResult = MMS_OK, projectionResult = MMS_OK;
        std::thread worker([&] {
            attachResult = manager->AttachInternalPlugin(executable, identity);
            projectionResult = MMSFacadeProjectEditorFlags(refused.Data(), extent);
        });
        worker.join();
        CHECK(attachResult == MMS_E_THREAD && projectionResult == MMS_E_THREAD);
        CHECK(fixture.reads == preThreadReads && fixture.captures == 0);
        CHECK(refused.bytes == original);

        // A second valid identity still cannot manufacture a second singleton.
        // Failed-create retirement must not stop the first native client.
        CHECK(manager->AttachInternalPlugin(executable, "org.example.duplicate") == MMS_E_CONFLICT);
        CHECK(Status(*manager, "org.example.duplicate").stage == "failed");
        CHECK(Status(*manager, identity).stage == "started");
        fixture.Project(MMS_SCENE_EDITOR_CAMERA_LIGHT_TRACKING);
        NoVisibleTestWindow();

        const auto lastRead = fixture.reads;
        CHECK(manager->Stop());
        CHECK(Status(*manager, identity).stage == "stopped");
        CHECK(MMSFacadeProjectEditorFlags(refused.Data(), extent) == MMS_E_NOT_READY);
        CHECK(refused.bytes == original && fixture.reads == lastRead && fixture.captures == 0);
        CHECK(manager->AttachInternalPlugin(executable, identity) == MMS_E_NOT_READY);
        CHECK(manager->Stop());
        NoVisibleTestWindow();
    }
    Image image;
    const auto before = image.bytes;
    CHECK(MMSFacadeProjectEditorFlags(image.Data(), extent) == MMS_E_NOT_READY);
    CHECK(image.bytes == before);
}

void FreshManagerAfterDestroy(const fs::path& root, HMODULE executable) {
    Fixture fixture(root);
    {
        auto manager = fixture.Open();
        CHECK(manager->AttachInternalPlugin(executable, identity) == MMS_OK);
        fixture.Project(MMS_SCENE_EDITOR_WAV_ON_FRAME_MOVE | MMS_SCENE_EDITOR_CHARACTER_HIDDEN);
        CHECK(manager->Stop());
        CHECK(manager->Stop());
    }
    const auto reads = fixture.reads;
    Image image;
    const auto before = image.bytes;
    CHECK(MMSFacadeProjectEditorFlags(image.Data(), extent) == MMS_E_NOT_READY);
    CHECK(image.bytes == before && fixture.reads == reads && fixture.captures == 0);
}

void StopDuringRead(const fs::path& root, HMODULE executable) {
    Fixture fixture(root);
    auto manager = fixture.Open();
    CHECK(manager->AttachInternalPlugin(executable, identity) == MMS_OK);
    bool stopPending = false;
    fixture.duringRead = [&] { stopPending = !manager->Stop(); };
    Image image;
    const auto before = image.bytes;
    CHECK(MMSFacadeProjectEditorFlags(image.Data(), extent) == MMS_E_NOT_READY);
    fixture.duringRead = {};
    CHECK(stopPending);
    CHECK(image.bytes == before && fixture.reads == 1 && fixture.captures == 0);
    CHECK(manager->Stop());
    CHECK(manager->Stop());
    CHECK(MMSFacadeProjectEditorFlags(image.Data(), extent) == MMS_E_NOT_READY);
    CHECK(image.bytes == before && fixture.reads == 1 && fixture.captures == 0);
}

fs::path Scratch(HMODULE executable) {
    std::wstring filename(32768, L'\0');
    const auto length = GetModuleFileNameW(executable, filename.data(), static_cast<DWORD>(filename.size()));
    CHECK(length && length < filename.size());
    filename.resize(length);
    const auto root = fs::path(filename).parent_path() /
        (L"facade-native-host-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
    CHECK(fs::create_directory(root));
    return root;
}
}

int main() {
    try {
        const auto executable = GetModuleHandleW(nullptr);
        CHECK(executable);
        CHECK(GetProcAddress(executable, "MMSPluginGetApi") == reinterpret_cast<FARPROC>(&MMSPluginGetApi));
        const auto scratch = Scratch(executable);
        std::printf("Evidence directory: %s\n", plugins::Utf8(scratch.native()).c_str());
        BindingAndRetirement(scratch / "normal", executable);
        FreshManagerAfterDestroy(scratch / "fresh", executable);
        StopDuringRead(scratch / "inflight", executable);
        NoVisibleTestWindow();
        std::printf("Facade native host integration passed: %u checks; no scene capture or visible window\n", checks);
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAIL: %s\n", error.what());
        return 1;
    }
}
