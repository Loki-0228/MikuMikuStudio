// MAINTENANCE: regression-keep; rejected PMM candidates never become save targets.
// The shell, dialogs, recent-menu dispatch, HDROP, project-pair store and bound
// journal are real. Only modal dialogs, the background-save request (where a
// quick save captures its destination), effect/localization callbacks and
// accepted native bodies are intercepted. Accepted-body probes
// model the destructive boundary; they are not native PMM parser round trips.
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/background_save.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/plugin_runtime.hpp"
#include "mikumikustudio/plugin_storage.hpp"
#include "mikumikustudio/recent_projects.hpp"
#include "mikumikustudio/effect_api.hpp"
#include "mikumikustudio/scene_ownership.hpp"
#include "mikumikustudio/ui_translation.hpp"
#include "../src/io/project_open.hpp"
#include "../src/io/pmm_input.hpp"
#include "../src/io/pmm_io_common.hpp"
#if !MMD_ORIGINAL_PROFILE
#include "../src/plugins/history_runtime.hpp"
#include "../src/plugins/project_storage.hpp"
#endif
#include <MinHook.h>
#include <commctrl.h>
#include <shellapi.h>
#include <ShlObj.h>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using namespace mikumikustudio;
namespace fs = std::filesystem;
namespace {
unsigned checks = 0, messages = 0, browsers = 0, saves = 0, effects = 0, localized = 0;
unsigned nativeLoads = 0;
MMDApp* app = nullptr;
fs::path root, currentPath, browserPath;
std::wstring savedPath;
bool cancelBrowser = false, cancelConfirmation = false, reenter = false;
std::function<void()> confirmationAction, browserAction, sidecarRecoveryAction;
enum class NativeMode { RefuseBoundary, ThrowMemory, ThrowShortRead, ThrowRecord, Accept, CancelAfterBoundary };
NativeMode nativeMode = NativeMode::RefuseBoundary;
using Body = bool (*)(MMDApp*, pmm_io::Input&, bool&);
Body originalV1 = nullptr, originalV2 = nullptr;
using Begin = bool (*)(MMDApp*);
Begin originalBegin = nullptr;

void Check(bool value, const char* why) {
    ++checks;
    if (!value) { std::printf("FAIL %s\n", why); std::exit(1); }
}
std::string Bytes(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), {}};
}
void Write(const fs::path& path, const std::string& bytes) {
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    output.close(); Check(bool(output), "write disposable project fixture");
}
std::string Header(const char* version = "0002") {
    std::string bytes(30, '\0');
    std::memcpy(bytes.data(), "Polygon Movie maker", 19);
    std::memcpy(bytes.data() + 20, version, 4);
    return bytes;
}
#if !MMD_ORIGINAL_PROFILE
plugins::PluginProject expectedProject;
void Pair(const fs::path& path, const std::string& bytes, const char* owner) {
    const auto stage = fs::path(path.native() + L".stage");
    Write(stage, bytes);
    plugins::PluginProject data;
    data.projectId = plugins::StorageId();
    data.records.emplace(owner, plugins::StoredData{29, {0, 255, 128, 42, 0}});
    data.records.emplace(std::string(owner) + ".empty", plugins::StoredData{31, {}});
    plugins::PublishProjectPair(path, stage, data, false);
    fs::remove(stage);
}
void CheckPluginIdentity() {
    static unsigned copy = 0;
    const auto destination = root / (L"probe-" + std::to_wstring(++copy) + L".pmm");
    const auto stage = fs::path(destination.native() + L".stage");
    Write(stage, Header());
    plugins::ProjectSave capture(app);
    Check(capture.Publish(stage.c_str(), destination.c_str(), true), "capture live plugin data through the paired copy writer");
    const auto restored = plugins::ReadPluginProject(destination);
    Check(restored.projectId == expectedProject.projectId && restored.records.size() == expectedProject.records.size(),
        "failed candidate preserves the live plugin project and unknown records");
    for (const auto& [id, record] : expectedProject.records) {
        const auto found = restored.records.find(id);
        Check(found != restored.records.end() && found->second.schema == record.schema && found->second.bytes == record.bytes,
            "failed candidate preserves plugin schemas and binary payloads");
    }
    fs::remove(stage);
}
class ScalarChange final : public plugins::HistoryChange {
    int& value_;
    class Candidate final : public plugins::PreparedHistoryChange {
        int& value_; int source_, target_;
    public:
        Candidate(int& value, int source, int target) : value_(value), source_(source), target_(target) {}
        bool IsCurrent() const noexcept override { return value_ == source_; }
        void Publish() noexcept override { value_ = target_; }
    };
public:
    explicit ScalarChange(int& value) : value_(value) {}
    MmsResult Prepare(bool forward, std::unique_ptr<plugins::PreparedHistoryChange>& out) override {
        if (value_ != (forward ? 0 : 1)) return MMS_E_STALE;
        out = std::make_unique<Candidate>(value_, forward ? 0 : 1, forward ? 1 : 0); return MMS_OK;
    }
    std::uint64_t RetainedBytes() const noexcept override { return sizeof(*this); }
    bool RequiresPhysicsReset() const noexcept override { return false; }
};
int journalValue = 0;
void SeedHistory() {
    auto* history = plugins::NativeHistory(app); Check(history != nullptr, "real bound project journal exists");
    std::unique_ptr<plugins::SharedHistory::NativeTransaction> candidate;
    Check(history->PrepareNative("project-open-identity", std::make_shared<ScalarChange>(journalValue), candidate) == MMS_OK,
        "prepare real native history fixture");
    Check(history->CommitNative(std::move(candidate)) == MMS_OK && journalValue == 1,
        "publish native history fixture");
}
#else
void Pair(const fs::path& path, const std::string& bytes, const char*) { Write(path, bytes); }
void CheckPluginIdentity() {}
#endif

int ConfirmationResult(UINT flags) {
    if ((flags & MB_TYPEMASK) == MB_YESNO) {
        if (auto action = std::exchange(sidecarRecoveryAction, {})) {
            action();
            return IDYES;
        }
        return IDNO;
    }
    if ((flags & MB_TYPEMASK) != MB_OKCANCEL) return IDOK;
    if (auto action = std::exchange(confirmationAction, {})) action();
    return cancelConfirmation ? IDCANCEL : IDOK;
}
int WINAPI DialogW(HWND, LPCWSTR, LPCWSTR, UINT flags) {
    ++messages;
    if (reenter) {
        reenter = false;
        Check(!LoadSceneFile(currentPath.c_str()), "a modal-error callback cannot reenter project open");
    }
    return ConfirmationResult(flags);
}
int WINAPI DialogA(HWND, LPCSTR, LPCSTR, UINT flags) {
    ++messages;
    return ConfirmationResult(flags);
}
BOOL Browser(LPOPENFILENAMEW parameters) {
    ++browsers;
    Check(parameters && parameters->hwndOwner == app->MainWindow() &&
        parameters->lpstrDefExt && !std::wcscmp(parameters->lpstrDefExt, L"pmm"),
        "actual Open menu reaches the PMM browser");
    if (auto action = std::exchange(browserAction, {})) action();
    if (cancelBrowser) return FALSE;
    Check(browserPath.native().size() < parameters->nMaxFile, "browser fixture fits the native buffer");
    wcscpy_s(parameters->lpstrFile, parameters->nMaxFile, browserPath.c_str()); return TRUE;
}
// Command 207 routes its stored project through background_save::Request,
// which captures the destination before any scene snapshot or worker write.
// Record exactly the destination passed in and accept without saving for real.
bool SaveRequest(MMDApp*, const wchar_t* destination, background_save::Options) {
    ++saves;
    savedPath = destination != nullptr ? destination : L"";
    return true;
}
void Effect(const wchar_t*) { ++effects; }
void Localize(MMDApp*) { ++localized; }
bool BeginReplacement(MMDApp* value) {
    return nativeMode == NativeMode::RefuseBoundary ? false : originalBegin(value);
}
bool LoadBody(Body original, MMDApp* value, pmm_io::Input& input, bool& replaced) {
    ++nativeLoads;
    if (nativeMode == NativeMode::RefuseBoundary) {
#if MMD_ORIGINAL_PROFILE
        // Original's BeginProjectSceneReplacement is a constant true stub and
        // can be shorter than a detour. The full profile exercises both real
        // V1/V2 bodies through the actual rejected Begin boundary below.
        throw std::runtime_error("fixture boundary refusal in original profile");
#else
        return original(value, input, replaced);
#endif
    }
    if (nativeMode == NativeMode::ThrowMemory) throw std::bad_alloc();
    if (nativeMode == NativeMode::ThrowShortRead) throw pmm_io::ShortRead(30, 4, 0);
    if (nativeMode == NativeMode::ThrowRecord) throw std::runtime_error("fixture record rejection before replacement");
    Check(originalBegin(value), "accepted-body probe crosses the real common-history replacement boundary");
    replaced = true;
    // Both PMM readers accept the frozen candidate at this boundary.
    AcceptProjectSceneReplacement(value, input.CandidatePath());
    Check(value->SceneModified() == 0 && value->WindowLayoutReady() == 0,
        "identity acceptance occurs only at the destructive boundary");
    input.Close();
    if (nativeMode == NativeMode::CancelAfterBoundary) {
        Check(plugins::ResetPluginProject(value), "simulate the native loader's empty-scene reset after cancellation");
        value->EnvFileName()[0] = 0;
        SetWindowTextW(value->MainWindow(), L"MikuMikuDance");
        return false;
    }
    SetWindowTextW(value->MainWindow(), value->EnvFileName());
    value->WindowLayoutReady() = 1;
    plugins::CommitProjectLoad(value);
    recent_projects::Record(value, value->EnvFileName());
    return true;
}
bool LoadV1(MMDApp* value, pmm_io::Input& input, bool& replaced) { return LoadBody(originalV1, value, input, replaced); }
bool LoadV2(MMDApp* value, pmm_io::Input& input, bool& replaced) { return LoadBody(originalV2, value, input, replaced); }

template<class Function, class Replacement>
void Hook(Function function, Replacement replacement, void** original = nullptr) {
    auto* address = reinterpret_cast<void*>(function);
    Check(MH_CreateHook(address, reinterpret_cast<void*>(replacement), original) == MH_OK, "install isolated regression hook");
    Check(MH_EnableHook(address) == MH_OK, "enable isolated regression hook");
}
struct Identity {
    std::array<wchar_t, 256> file{}, project{}, executable{};
    std::array<wchar_t, 1000> user{};
    std::wstring title;
    unsigned char dirty, layout;
    int frame;
    float camera;
    unsigned effectCount = effects, localizeCount = localized;
#if !MMD_ORIGINAL_PROFILE
    std::uint64_t revision = 0;
    std::size_t undo = 0, redo = 0;
#endif
    Identity() : dirty(app->SceneModified()), layout(app->WindowLayoutReady()),
        frame(app->CurrentFrame()), camera(app->CameraDistance()) {
        std::memcpy(file.data(), app->EnvFileName(), sizeof file);
        std::memcpy(project.data(), app->PathWorkspace().projectDirectory, sizeof project);
        std::memcpy(executable.data(), app->PathWorkspace().executableDirectory, sizeof executable);
        std::memcpy(user.data(), app->DirUser(), sizeof user);
        wchar_t text[512]{}; GetWindowTextW(app->MainWindow(), text, 512); title = text;
#if !MMD_ORIGINAL_PROFILE
        auto* history = plugins::NativeHistory(app);
        Check(history && history->Revision(revision) == MMS_OK, "capture common-history source revision");
        undo = history->UndoCount(); redo = history->RedoCount();
#endif
    }
    void Same() const {
        Check(!std::memcmp(file.data(), app->EnvFileName(), sizeof file), "rejected open preserves all save-target bytes");
        Check(!std::memcmp(project.data(), app->PathWorkspace().projectDirectory, sizeof project), "rejected open preserves project-relative asset base");
        Check(!std::memcmp(executable.data(), app->PathWorkspace().executableDirectory, sizeof executable), "rejected open does not use executable base as directory scratch");
        Check(!std::memcmp(user.data(), app->DirUser(), sizeof user), "rejected open preserves the remembered PMM directory");
        wchar_t text[512]{}; GetWindowTextW(app->MainWindow(), text, 512);
        Check(title == text, "rejected open preserves the exact visible project title");
        Check(app->SceneModified() == dirty && app->WindowLayoutReady() == layout &&
            app->CurrentFrame() == frame && app->CameraDistance() == camera, "rejected open preserves dirty, layout, playhead and live pose");
        Check(effects == effectCount && localized == localizeCount, "rejected open sends no accepted-project effect or localization callbacks");
#if !MMD_ORIGINAL_PROFILE
        auto* history = plugins::NativeHistory(app); std::uint64_t now = 0;
        Check(history && history->Revision(now) == MMS_OK && now == revision &&
            history->UndoCount() == undo && history->RedoCount() == redo && journalValue == 1,
            "rejected open preserves journal revision, nodes and authored state");
#endif
        const auto previousSaves = saves;
        CommandDispatch(nullptr, 207);
        Check(saves == previousSaves + 1 && savedPath == file.data(), "actual quick-save command still selects the original PMM");
        CheckPluginIdentity();
    }
};
void Released(const fs::path& path) {
    if (!fs::exists(path)) return;
    const auto handle = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    Check(handle != INVALID_HANDLE_VALUE, "rejected open releases the PMM descriptor and pair read lock");
    CloseHandle(handle);
}
void Drop(const fs::path& path) {
    const auto bytes = sizeof(DROPFILES) + (path.native().size() + 2) * sizeof(wchar_t);
    auto handle = GlobalAlloc(GHND, bytes); Check(handle != nullptr, "allocate a real Unicode HDROP");
    auto* data = static_cast<DROPFILES*>(GlobalLock(handle));
    data->pFiles = sizeof(DROPFILES); data->fWide = TRUE;
    std::memcpy(reinterpret_cast<unsigned char*>(data) + sizeof(DROPFILES), path.c_str(), (path.native().size() + 1) * sizeof(wchar_t));
    GlobalUnlock(handle); HandleDropFiles(static_cast<HDROP>(handle));
}
LRESULT CALLBACK Owner(HWND window, UINT message, WPARAM wp, LPARAM lp) {
    return DefWindowProcW(window, message, wp, lp);
}
} // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    wchar_t temporary[MAX_PATH]{}; Check(GetTempPathW(MAX_PATH, temporary) != 0, "locate test temp directory");
    root = fs::path(temporary) / (L"MMS-project-open-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
    fs::create_directories(root / L"候选目录");
    currentPath = root / L"当前原稿.pmm";
    const auto unsupported = root / L"候选目录/不支持版本.pmm";
    const auto badMagic = root / L"错误头.pmm", shortHeader = root / L"短头.pmm";
    const auto v1 = root / L"原生版本一.pmm", v2 = root / L"原生版本二.pmm";
    const auto missing = root / L"不存在.pmm";
    Pair(currentPath, Header(), "test.current"); Pair(unsupported, Header("9999"), "test.candidate");
    Pair(badMagic, std::string(30, '!'), "test.bad"); Pair(shortHeader, Header().substr(0, 12), "test.short");
    Pair(v1, Header("0001"), "test.v1"); Pair(v2, Header(), "test.v2");
    const auto originalMain = Bytes(currentPath), rejectedMain = Bytes(unsupported);
#if !MMD_ORIGINAL_PROFILE
    expectedProject = plugins::ReadPluginProject(currentPath);
    const auto originalSide = Bytes(plugins::PluginSidecar(currentPath)), rejectedSide = Bytes(plugins::PluginSidecar(unsupported));
#endif
    SetEnvironmentVariableW(L"MMS_RECENT_PROJECTS_FILE", (root / L"recent.txt").c_str());
    INITCOMMONCONTROLSEX controls{sizeof controls, ICC_STANDARD_CLASSES | ICC_WIN95_CLASSES}; InitCommonControlsEx(&controls);
    Check(MH_Initialize() == MH_OK, "initialize isolated function interception");
    Hook(&MessageBoxW, &DialogW); Hook(&MessageBoxA, &DialogA); Hook(&GetUiOpenFileNameW, &Browser);
    Hook(&background_save::Request, &SaveRequest);
    Hook(&NotifyEffectFileOpen, &Effect); Hook(&LocalizeUI, &Localize);
#if !MMD_ORIGINAL_PROFILE
    Hook(&plugins::BeginProjectSceneReplacement, &BeginReplacement, reinterpret_cast<void**>(&originalBegin));
#else
    originalBegin = &plugins::BeginProjectSceneReplacement;
#endif
    Hook(&TryLoadSceneV1, &LoadV1, reinterpret_cast<void**>(&originalV1));
    Hook(&TryLoadSceneV2, &LoadV2, reinterpret_cast<void**>(&originalV2));

    auto instance = std::make_unique<MMDApp>(); app = instance.get(); app->state = MMDAppState{}; g_Block = app;
    const auto module = GetModuleHandleW(nullptr); app->HInstance() = module;
    wchar_t clsName[80]{}; swprintf_s(clsName, L"MMS-project-open-%lu", GetCurrentProcessId());
    WNDCLASSW cls{}; cls.hInstance = module; cls.lpszClassName = clsName; cls.lpfnWndProc = Owner;
    Check(RegisterClassW(&cls) != 0, "register isolated owner window");
    const auto window = CreateWindowW(clsName, L"当前原稿 - MMS", WS_OVERLAPPEDWINDOW, 0, 0, 640, 480, nullptr, nullptr, module, nullptr);
    Check(window != nullptr, "create hidden real owner window"); app->Hwnd() = window;
    auto menu = CreateMenu(), file = CreatePopupMenu();
    AppendMenuW(file, MF_STRING, 205, L"Open"); AppendMenuW(file, MF_STRING, 207, L"Save");
    AppendMenuW(file, MF_STRING | MF_CHECKED, 301, L"Remember directory");
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(file), L"File"); SetMenu(window, menu);
    GetCurrentDirectoryW(256, app->ExeDir());
    wcscpy_s(app->EnvFileName(), 256, currentPath.c_str());
    wcscpy_s(app->PathWorkspace().projectDirectory, 256, L"D:\\old-project-base\\");
    wcscpy_s(app->PathWorkspace().executableDirectory, 256, L"D:\\untouched-executable-base\\");
    wcscpy_s(app->DirUser(), 1000, L"D:\\old-dialog-directory\\");
    app->EnglishUI() = 1; app->CameraMode() = 1; app->SidebarWidth() = 260;
    app->WindowLayoutReady() = 1; app->SceneModified() = 1; app->CurrentFrame() = 37; app->CameraDistance() = -53.25f;
#if !MMD_ORIGINAL_PROFILE
    Check(plugins::InitializeHistoryTestRuntime(app), "initialize the production bound journal and project runtime");
    nativeMode = NativeMode::Accept;
    Check(plugins::PrepareProjectLoad(app, currentPath.c_str()) && originalBegin(app), "seed the current sidecar through real preparation and replacement");
    plugins::CommitProjectLoad(app); SeedHistory();
#endif
    nativeMode = NativeMode::RefuseBoundary;

    std::puts("STAGE rejected candidates and all UI entry points");
    for (const auto& candidate : {missing, shortHeader, badMagic, unsupported}) {
        const Identity before;
        reenter = true;
        Check(!LoadSceneFile(candidate.c_str()), "candidate preflight reports failure"); before.Same(); Released(candidate);
    }
    for (const auto& candidate : {v1, v2}) for (const auto mode : {NativeMode::RefuseBoundary, NativeMode::ThrowMemory,
        NativeMode::ThrowShortRead, NativeMode::ThrowRecord}) {
        const Identity before; nativeMode = mode;
        Check(!LoadSceneFile(candidate.c_str()), "native refusal or exception before replacement reports failure");
        before.Same(); Released(candidate);
    }
    nativeMode = NativeMode::RefuseBoundary;
    const auto openFrom = [&](unsigned entry, const fs::path& candidate) {
        if (entry == 0) {
            browserPath = candidate;
            CmdOpenScene(app);
        }
        else if (entry == 1) Drop(candidate);
        else {
#if !MMD_ORIGINAL_PROFILE
            recent_projects::Record(app, candidate.c_str());
            recent_projects::HandleMessage(app, WM_ENTERMENULOOP, 0, 0);
            Check(recent_projects::HandleMessage(app, WM_COMMAND, 34800, 0), "actual recent-project item consumes the selected candidate");
            recent_projects::HandleMessage(app, WM_EXITMENULOOP, 0, 0);
#endif
        }
    };
    for (unsigned entry = 0; entry != 3; ++entry) {
        const Identity before;
        openFrom(entry, unsupported);
        before.Same(); Released(unsupported);
    }
    { const Identity before; cancelBrowser = true; CmdOpenScene(app); cancelBrowser = false; before.Same(); }
    { const Identity before; const auto old = browsers; cancelConfirmation = true; CmdOpenScene(app); cancelConfirmation = false;
      Check(browsers == old, "canceling unsaved-scene confirmation never opens the browser"); before.Same(); }
    { const Identity before; Check(!LoadSceneFile(nullptr) && !LoadSceneFile(L""), "invalid empty candidate is refused");
      std::wstring longPath(256, L'x'); Check(!LoadSceneFile(longPath.c_str()), "oversized candidate is refused without truncation"); before.Same(); }
    {
        const Identity before;
        { ScopedSceneMutation active(*app);
          Check(!LoadSceneFile(v2.c_str()), "an existing scene mutation excludes nested project replacement"); }
        before.Same();
    }
    {
        const auto locked = CreateFileW(v2.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        Check(locked != INVALID_HANDLE_VALUE, "hold an inaccessible native PMM fixture");
        const Identity before; Check(!LoadSceneFile(v2.c_str()), "sharing failure cannot accept a new save target");
        before.Same(); CloseHandle(locked); Released(v2);
    }
#if !MMD_ORIGINAL_PROFILE
    std::puts("STAGE mismatched plugin data and canceled prepared identity");
    const auto badPair = root / L"不匹配的扩展.pmm", badPairV1 = root / L"不匹配的扩展一.pmm";
    Pair(badPair, Header(), "test.wrong-pair"); Write(badPair, Header() + "changed after sidecar publication");
    Pair(badPairV1, Header("0001"), "test.wrong-pair-v1"); Write(badPairV1, Header("0001") + "changed after sidecar publication");
    {
        const Identity before; const auto oldLoads = nativeLoads;
        Check(!LoadSceneFile(badPair.c_str()), "a mismatched sidecar still permits the native loader to decide acceptance");
        Check(nativeLoads == oldLoads + 1, "a mismatched sidecar reaches native PMM loading");
        before.Same(); Released(badPair);
    }
    {
        const Identity before;
        Check(plugins::PrepareProjectLoad(app, v2.c_str()), "prepare a paired candidate without accepting it");
        Check(!LoadSceneFile(v1.c_str()), "an existing prepared project excludes a second open");
        plugins::CancelProjectLoad(app); before.Same(); Released(v2);
    }
    {
        std::puts("STAGE edit during the missing plugin metadata confirmation");
        const auto candidate = root / L"损坏的插件元数据.pmm";
        Pair(candidate, Header(), "test.unreadable-pair");
        const auto sidecar = plugins::PluginSidecar(candidate);
        const std::string damaged = R"({"schemaVersion":1,"plugins":)";
        Write(sidecar, damaged);
        Identity expected;
        expected.camera -= 4.0f;
        const auto generation = app->SceneGeneration(), revision = app->SceneRevision();
        const auto oldLoads = nativeLoads, oldMessages = messages;
        const auto fov = app->CameraFov() + 3.0f;
        sidecarRecoveryAction = [&] {
            app->CameraDistance() = expected.camera;
            app->CameraFov() = fov;
            app->SceneModified() = 1;
        };
        nativeMode = NativeMode::Accept;
        Check(!LoadSceneFile(candidate.c_str()), "approval after editing the current scene refuses the stale recovery");
        nativeMode = NativeMode::RefuseBoundary;
        Check(!sidecarRecoveryAction && messages == oldMessages + 1 && nativeLoads == oldLoads,
            "the recovery dialog runs once and a stale approval never starts native replacement");
        Check(app->SceneGeneration() == generation && app->SceneRevision() == revision + 1 && app->CameraFov() == fov,
            "the current scene retains the camera change and its revision");
        expected.Same();
        Check(Bytes(sidecar) == damaged, "a stale recovery leaves the unreadable sidecar byte-for-byte intact");
        Released(candidate);
        CheckPluginIdentity();
    }
    auto* history = plugins::NativeHistory(app);
    Check(history->History(false) == MMS_OK && journalValue == 0, "old journal still undoes after every rejected candidate");
    Check(history->History(true) == MMS_OK && journalValue == 1, "old journal still redoes after every rejected candidate");
#endif
    Check(Bytes(currentPath) == originalMain && Bytes(unsupported) == rejectedMain, "failed opens and quick-save routing probes never rewrite either PMM");
#if !MMD_ORIGINAL_PROFILE
    Check(Bytes(plugins::PluginSidecar(currentPath)) == originalSide && Bytes(plugins::PluginSidecar(unsupported)) == rejectedSide,
        "failed opens preserve original and candidate sidecars byte-for-byte");
#endif
    std::puts("STAGE File > Open modal edits, replacement and reentry");
    nativeMode = NativeMode::Accept;
    const auto editWhileOpening = [&](unsigned entry, bool editInBrowser, const char* noLoad) {
        Identity expected;
        const auto oldBrowsers = browsers, oldLoads = nativeLoads;
        const auto generation = app->SceneGeneration(), revision = app->SceneRevision();
        expected.camera -= 10.0f;
        const float fov = app->CameraFov() + 5.0f;
        Check(expected.dirty == 1, "the modal edit starts with an already dirty scene");
        auto& action = editInBrowser ? browserAction : confirmationAction;
        action = [&] {
            app->CameraDistance() = expected.camera;
            app->CameraFov() = fov;
            app->SceneModified() = 1;
        };
        openFrom(entry, v2);
        Check(!action, "the edit ran inside the requested modal hook");
        Check(browsers == oldBrowsers + unsigned(editInBrowser),
            editInBrowser ? "the same-project edit runs inside one PMM browser" :
                "IDOK after editing the dirty scene never opens the PMM browser");
        Check(nativeLoads == oldLoads, noLoad);
        Check(app->SceneGeneration() == generation && app->SceneRevision() == revision + 1 && app->CameraFov() == fov,
            "the modal edit preserves the new scene revision and camera payload");
        expected.Same();
    };
    editWhileOpening(0, false, "a stale File > Open confirmation never loads the V2 candidate");
    editWhileOpening(0, true, "a same-project edit inside the PMM browser prevents loading its stale candidate");
    editWhileOpening(1, false, "a stale Drop confirmation never loads the V2 candidate");
#if !MMD_ORIGINAL_PROFILE
    editWhileOpening(2, false, "a stale Recent confirmation never loads the V2 candidate");
#endif
    {
        const auto oldBrowsers = browsers, oldLoads = nativeLoads;
        const auto generation = app->SceneGeneration();
        const std::wstring rememberedDirectory = app->DirUser();
        browserAction = [&] {
            Check(LoadSceneFile(v1.c_str()), "the PMM browser callback directly loads the V1 project");
        };
        CmdOpenScene(app);
        Check(!browserAction && browsers == oldBrowsers + 1, "the replacement runs inside the one PMM browser");
        Check(nativeLoads == oldLoads + 1, "the browser's direct V1 load is the only load after it returns the stale V2 choice");
        wchar_t title[512]{}; GetWindowTextW(window, title, 512);
        Check(app->SceneGeneration() == generation + 1, "the direct V1 load advances the scene generation once");
        Check(!std::wcscmp(app->EnvFileName(), v1.c_str()), "the direct V1 load keeps its save identity");
        Check(!std::wcscmp(title, v1.c_str()), "the direct V1 load keeps its accepted project title");
        Check(app->SceneModified() == 0, "the direct V1 load remains clean");
        Check(rememberedDirectory == app->DirUser(), "the stale V2 choice cannot change the remembered directory");
    }
    {
        const auto oldBrowsers = browsers, oldLoads = nativeLoads;
        // The browser consumes its callback before invoking it, so a missing
        // command guard would visit the hook twice and still return normally.
        browserAction = [] { CmdOpenScene(app); };
        cancelBrowser = true;
        CmdOpenScene(app);
        cancelBrowser = false;
        Check(!browserAction && browsers == oldBrowsers + 1 && nativeLoads == oldLoads,
            "a reentrant Open command does not open another PMM browser");
    }

    std::puts("STAGE accepted boundary and destructive cancellation policy");
    nativeMode = NativeMode::Accept; browserPath = v2;
    CmdOpenScene(app);
    Check(!std::wcscmp(app->EnvFileName(), v2.c_str()) && app->SceneModified() == 0, "successful Open menu accepts the new save target");
    wchar_t directory[256]{}; ExtractDirFromPath(directory, v2.c_str(), 256);
    Check(!std::wcscmp(app->DirUser(), directory), "successful Open menu updates its remembered directory");
#if !MMD_ORIGINAL_PROFILE
    Check(history->UndoCount() == 0 && history->RedoCount() == 0, "accepted replacement clears the former scene journal");
    std::puts("STAGE open native PMM without mismatched plugin data");
    for (const auto& candidate : {badPair, badPairV1}) {
        const auto mainBefore = Bytes(candidate), sideBefore = Bytes(plugins::PluginSidecar(candidate));
        const auto unrelated = plugins::DecodeProject(sideBefore);
        for (unsigned entry = 0; entry != 3; ++entry) {
            const auto oldLoads = nativeLoads, oldMessages = messages;
            const auto generation = app->SceneGeneration();
            openFrom(entry, candidate);
            Check(nativeLoads == oldLoads + 1 && messages == oldMessages &&
                app->SceneGeneration() == generation + 1 && !std::wcscmp(app->EnvFileName(), candidate.c_str()) &&
                app->SceneModified() == 0, "Open, Drop and Recent accept an unmatched PMM without a plugin error dialog");
            const auto copy = root / (candidate.stem().native() + L"-copy-" + std::to_wstring(entry) + L".pmm");
            const auto stage = fs::path(copy.native() + L".stage");
            Write(stage, Header());
            plugins::ProjectSave capture(app);
            Check(!capture.CanPublishTo(candidate.c_str()) && !capture.Publish(stage.c_str(), candidate.c_str(), false),
                "a scene opened without its sidecar cannot overwrite the original project");
            if (entry == 0) {
                const auto alias = fs::path(LR"(\\?\)" + candidate.native());
                Check(!plugins::SamePath(alias, candidate) && fs::equivalent(alias, candidate),
                    "the extended DOS alias addresses the same source through a different path");
                Check(!capture.CanPublishTo(alias.c_str()) && !capture.Publish(stage.c_str(), alias.c_str(), false),
                    "the same source reached by a filesystem alias remains protected");
            }
            Check(capture.Publish(stage.c_str(), copy.c_str(), true), "an unmatched PMM can save a new paired copy");
            const auto loaded = plugins::ReadPluginProject(copy);
            Check(loaded.records.empty() && loaded.projectId != unrelated.projectId &&
                loaded.mainHash == plugins::FileHash(copy), "unmatched plugin records and the previous project's records are not adopted");
            fs::remove(stage); Released(candidate);
        }
        Check(Bytes(candidate) == mainBefore && Bytes(plugins::PluginSidecar(candidate)) == sideBefore,
            "opening an unmatched pair preserves both source files byte-for-byte");
    }
    Check(LoadSceneFile(v2.c_str()), "matching plugin data still loads after unmatched PMMs");
    expectedProject = plugins::ReadPluginProject(v2); CheckPluginIdentity();
    Check(plugins::ProjectSave(app).CanPublishTo(v2.c_str()), "a newly opened matching pair accepts its own save path");
#endif
    nativeMode = NativeMode::CancelAfterBoundary;
    Check(!LoadSceneFile(v1.c_str()), "destructive cancellation reports failure");
    wchar_t title[256]{}; GetWindowTextW(window, title, 256);
    Check(!app->EnvFileName()[0] && !app->PathWorkspace().projectDirectory[0] && !std::wcscmp(title, L"MikuMikuDance"),
        "destructive cancellation leaves an unnamed empty scene rather than reusing either save target");
    Released(v1); Released(v2);
    plugins::Shutdown(); recent_projects::HandleMessage(app, WM_DESTROY, 0, 0);
    SetMenu(window, nullptr); DestroyMenu(menu); DestroyWindow(window); UnregisterClassW(clsName, module);
    g_Block = nullptr; app = nullptr; instance.reset(); MH_Uninitialize();
    SetEnvironmentVariableW(L"MMS_RECENT_PROJECTS_FILE", nullptr);
    std::printf("PASS project-open identity: %u checks; messages=%u browsers=%u save-routing=%u\n", checks, messages, browsers, saves);
    // Keep the disposable directory as evidence. The parent chooses its lifetime.
    return 0;
}
