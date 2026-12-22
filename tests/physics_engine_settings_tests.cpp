#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "../src/physics/physics_engine_settings.hpp"
#include "../src/plugins/physics_solver_registry.hpp"
#include "../src/window/physics_settings_controls.hpp"
#include "../src/window/playback_timing_ui.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/system_settings.hpp"

#include <Windows.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iterator>
#include <memory>
#include <new>
#include <string>
#include <string_view>

namespace pes = mikumikustudio::physics_engine_settings;
namespace ps = mikumikustudio::physics_solver;
namespace plugins = mikumikustudio::plugins;
namespace fs = std::filesystem;

namespace {

int failures = 0;

void Check(bool value, const char* label) {
    if (value) return;
    ++failures;
    std::printf("FAIL %s\n", label);
}

// Temporary settings files live beside the test executable, inside the build
// tree, instead of the sandboxed process temp directory: the host settings
// store replaces files with ReplaceFileW, which the sandbox temp area refuses.
std::filesystem::path TestFile(std::wstring name) {
    wchar_t executable[32768]{};
    const auto size = GetModuleFileNameW(nullptr, executable,
        static_cast<DWORD>(std::size(executable)));
    const auto directory = size && size < std::size(executable)
        ? std::filesystem::path(executable).parent_path() : std::filesystem::path();
    return directory / name;
}

constexpr const char* kSchema = R"({
  "schemaVersion": 1,
  "items": [
    {"id": "computeDevice", "kind": "enum",
     "label": {"zh": "计算设备", "en": "Compute device", "ja": "計算デバイス"},
     "default": "cpu",
     "options": [
       {"value": "cpu", "label": {"zh": "CPU", "en": "CPU", "ja": "CPU"}},
       {"value": "cuda", "label": {"zh": "CUDA", "en": "CUDA", "ja": "CUDA"}, "available": false}
     ]},
    {"id": "maxSubsteps", "kind": "int",
     "label": {"zh": "最大子步", "en": "Maximum substeps", "ja": "最大サブステップ"},
     "default": 8, "min": 1, "max": 8},
    {"id": "damping", "kind": "float",
     "label": {"zh": "阻尼", "en": "Damping", "ja": "減衰"},
     "default": 0.5, "min": 0.0, "max": 1.0},
    {"id": "predict", "kind": "bool",
     "label": {"zh": "预测", "en": "Predict", "ja": "予測"},
     "default": true}
  ]
})";

constexpr const char* kDefaults =
    "{\"computeDevice\":\"cpu\",\"damping\":0.5,\"maxSubsteps\":8,\"predict\":true}";

void CheckSchemaParsing() {
    pes::Schema schema;
    std::string error;
    Check(pes::ParseSchema(kSchema, schema, error), "engine settings schema parses");
    Check(schema.items.size() == 4, "schema keeps every item");
    if (schema.items.size() != 4) return;
    Check(schema.items[0].id == "computeDevice" && schema.items[0].kind == pes::Kind::Enum &&
          schema.items[0].options.size() == 2 && schema.items[0].options[1].available == false,
          "enum item keeps options and availability");
    Check(pes::Pick(schema.items[0].label, 2) == L"计算设备" &&
          pes::Pick(schema.items[0].label, 1) == L"Compute device" &&
          pes::Pick(schema.items[0].label, 0) == L"計算デバイス",
          "schema labels follow the interface language");
    Check(schema.items[1].kind == pes::Kind::Int && schema.items[1].hasMinimum &&
          schema.items[1].hasMaximum && schema.items[1].minimum == 1 &&
          schema.items[1].maximum == 8 && schema.items[1].defaultValue == "8",
          "int item keeps bounds and default");
    Check(schema.items[2].kind == pes::Kind::Float && schema.items[2].defaultValue == "0.5",
          "float item keeps its default");
    Check(schema.items[3].kind == pes::Kind::Bool && schema.items[3].defaultValue == "true",
          "bool item keeps its default");
    // Language fallback: only English and Japanese present.
    pes::Localized text;
    text.en = L"English";
    text.ja = L"Japanese";
    Check(&pes::Pick(text, 2) == &text.en, "a missing Chinese label falls back to English");
}

void CheckSchemaRejections() {
    const auto reject = [](std::string_view json, const char* label) {
        pes::Schema schema;
        std::string error;
        Check(!pes::ParseSchema(json, schema, error) && !error.empty(), label);
    };
    reject("{", "malformed schema JSON is rejected");
    reject(R"({"schemaVersion":2,"items":[]})", "unknown schemaVersion is rejected");
    reject(R"({"schemaVersion":1})", "schema without items is rejected");
    reject(R"({"schemaVersion":1,"items":[{"id":"x","kind":"text","label":{"en":"X"},"default":1}]})",
        "unknown item kind is rejected");
    reject(R"({"schemaVersion":1,"items":[{"id":"x","kind":"bool","label":{"en":"X"},"default":true},{"id":"x","kind":"bool","label":{"en":"Y"},"default":true}]})",
        "duplicate item id is rejected");
    reject(R"({"schemaVersion":1,"items":[{"id":"x","kind":"enum","label":{"en":"X"},"default":"b","options":[{"value":"a","label":{"en":"A"}}]}]})",
        "enum default outside the options is rejected");
    reject(R"({"schemaVersion":1,"items":[{"id":"x","kind":"int","label":{"en":"X"},"default":9,"min":1,"max":8}]})",
        "int default outside min/max is rejected");
    reject(R"({"schemaVersion":1,"items":[{"id":"x","kind":"int","label":{"en":"X"},"default":2,"min":8,"max":1}]})",
        "min above max is rejected");
    reject(R"({"schemaVersion":1,"items":[{"id":"x","kind":"bool","label":{},"default":true}]})",
        "item without a localized label is rejected");
    reject(R"({"schemaVersion":1,"items":[{"id":"x","kind":"enum","label":{"en":"X"},"default":"a","options":[]}]})",
        "enum without options is rejected");
    std::string oversized = R"({"schemaVersion":1,"items":[]})";
    oversized.append(70u * 1024u, ' ');
    reject(oversized, "oversized schema is rejected");
}

void CheckValues() {
    pes::Schema schema;
    std::string error;
    Check(pes::ParseSchema(kSchema, schema, error), "values fixture schema parses");
    if (schema.items.size() != 4) return;
    Check(pes::DefaultValuesJson(schema) == kDefaults, "defaults use the schema defaults");

    bool repaired = true;
    const auto valid = pes::NormalizeValuesJson(schema,
        R"({"computeDevice":"cpu","damping":0.25,"maxSubsteps":4,"predict":false})", &repaired);
    Check(valid ==
          R"({"computeDevice":"cpu","damping":0.25,"maxSubsteps":4,"predict":false})" && !repaired,
        "valid persisted values pass through unchanged");

    repaired = true;
    const auto repairedJson = pes::NormalizeValuesJson(schema,
        R"({"computeDevice":"cuda","damping":9.0,"maxSubsteps":99,"predict":"yes","extra":1})",
        &repaired);
    Check(repairedJson == kDefaults && repaired,
        "unavailable, out-of-range and mistyped values fall back to defaults");

    repaired = true;
    const auto partial = pes::NormalizeValuesJson(schema, R"({"maxSubsteps":2})", &repaired);
    Check(partial ==
          R"({"computeDevice":"cpu","damping":0.5,"maxSubsteps":2,"predict":true})" && !repaired,
        "a partial values object fills the remaining ids with defaults");

    repaired = false;
    const auto broken = pes::NormalizeValuesJson(schema, "{", &repaired);
    Check(broken == kDefaults && repaired, "invalid values JSON becomes the defaults");

    plugins::Json values;
    bool changed = true;
    Check(pes::ParseValues(schema, R"({"computeDevice":"cpu"})", values, changed) &&
          values.kind == plugins::Json::Object && values.object.size() == schema.items.size(),
          "parsed values contain exactly the schema ids");
    Check(pes::SerializeValues(values) ==
          R"({"computeDevice":"cpu","damping":0.5,"maxSubsteps":8,"predict":true})",
        "serialized values are stable and sorted");
}

void CheckPersistence() {
    const auto file = TestFile(L"physics-engine-settings-" +
        std::to_wstring(GetCurrentProcessId()) + L".json");
    const auto lock = fs::path(file.native() + L".lock");
    std::error_code ignored;
    fs::remove(file, ignored);
    fs::remove(lock, ignored);
    Check(pes::LoadPersistedAt(file, "PPF-Bone").empty(),
        "missing settings file has no persisted values");
    Check(pes::SavePersistedAt(file, "PPF-Bone", R"({"maxSubsteps":4})"),
        "persisted values are written");
    Check(pes::LoadPersistedAt(file, "PPF-Bone") == R"({"maxSubsteps":4})",
        "persisted values round-trip");
    Check(pes::SavePersistedAt(file, "Bullet 3", R"({"damping":0.1})"),
        "a second engine gets its own entry");
    Check(pes::LoadPersistedAt(file, "PPF-Bone") == R"({"maxSubsteps":4})" &&
          pes::LoadPersistedAt(file, "Bullet 3") == R"({"damping":0.1})",
        "per-engine values stay independent");
    Check(pes::LoadPersistedAt(file, "").empty() && !pes::SavePersistedAt(file, "", "{}"),
        "an invalid engine key is refused");
    Check(!pes::SavePersistedAt(file, "PPF-Bone", "[]") &&
          !pes::SavePersistedAt(file, "PPF-Bone", "not json"),
        "non-object values are refused");
    {
        std::FILE* stream = nullptr;
        Check(_wfopen_s(&stream, file.c_str(), L"wb") == 0 && stream != nullptr,
              "corrupt settings file opens");
        if (stream) {
            std::fputs("{broken", stream);
            std::fclose(stream);
        }
    }
    Check(pes::LoadPersistedAt(file, "PPF-Bone").empty(),
        "a corrupt settings file yields no values");
    Check(!pes::SavePersistedAt(file, "PPF-Bone", R"({"maxSubsteps":4})"),
        "a corrupt settings file is never replaced");
    fs::remove(file, ignored);
    fs::remove(lock, ignored);
}

struct Probe {
    std::string schema;
    std::string lastJson;
    bool lastNull = false;
    unsigned applies = 0;
    bool busyInsideApply = false;
    bool rejectNext = false;

    MmsPhysicsSolverV1 Api() {
        return {{sizeof(MmsPhysicsSolverV1), 1, 0},
                MMS_PHYSICS_CAP_SPHERE | MMS_PHYSICS_CAP_ENGINE_SETTINGS, this,
                [](void*, const MmsPhysicsSceneV1*, MmsPhysicsWorld*) -> MmsResult { return MMS_E_FAILED; },
                [](void*, MmsPhysicsWorld, const MmsPhysicsStepV1*) -> MmsResult { return MMS_E_FAILED; },
                [](void*, MmsPhysicsWorld) {},
                nullptr,
            [](void* user) -> const char* {
                return static_cast<Probe*>(user)->schema.c_str();
            },
            [](void* user, const char* json) -> MmsResult {
                auto& probe = *static_cast<Probe*>(user);
                ++probe.applies;
                probe.lastNull = json == nullptr;
                probe.lastJson = json ? json : "";
                probe.busyInsideApply = ps::ApplyEngineSettings(0, "{}") == MMS_E_BUSY;
                if (probe.rejectNext) {
                    probe.rejectNext = false;
                    return MMS_E_FAILED;
                }
                return MMS_OK;
            }};
    }
};

void CheckRegistryTables() {
    Probe probe;
    probe.schema = kSchema;
    auto api = probe.Api();
    MmsHandle handle = 0;
    auto shortTable = api;
    shortTable.h.size = sizeof(MmsPhysicsSolverV1) - 8;
    Check(ps::Register(&probe, &shortTable, &handle) == MMS_E_ARGUMENT && !handle,
        "an undersized engine-settings table is rejected");
    auto noCapability = api;
    noCapability.capabilities = MMS_PHYSICS_CAP_SPHERE;
    Check(ps::Register(&probe, &noCapability, &handle) == MMS_E_ARGUMENT && !handle,
        "settings callbacks require the capability bit");
    auto noApply = api;
    noApply.applySettings = nullptr;
    Check(ps::Register(&probe, &noApply, &handle) == MMS_E_ARGUMENT && !handle,
        "the capability bit requires both callbacks");
    auto missingCapability = api;
    missingCapability.capabilities = MMS_PHYSICS_CAP_SPHERE;
    missingCapability.settingsSchema = nullptr;
    missingCapability.applySettings = nullptr;
    Check(ps::Register(&probe, &missingCapability, &handle) == MMS_OK && handle != 0,
        "a table without settings callbacks still registers");
    {
        Probe plain;
        auto plainApi = plain.Api();
        plainApi.capabilities = MMS_PHYSICS_CAP_SPHERE;
        plainApi.settingsSchema = nullptr;
        plainApi.applySettings = nullptr;
        MmsHandle plainHandle = 0;
        Check(ps::Register(&plain, &plainApi, &plainHandle) == MMS_OK &&
              !ps::HasEngineSettings(plainHandle) && ps::EngineSettingsSchemaJson(plainHandle).empty(),
            "a solver without the capability exposes no schema");
        Check(ps::ApplyEngineSettings(plainHandle, "{}") == MMS_E_NOT_FOUND,
            "a solver without applySettings cannot be configured");
        ps::RevokeOwner(&plain);
    }
    ps::RevokeOwner(&probe);

    auto future = api;
    future.h.minor = 1;
    Check(ps::Register(&probe, &future, &handle) == MMS_E_VERSION && !handle,
        "an unknown solver table version is rejected");

    Check(ps::Register(&probe, &api, &handle) == MMS_OK && handle != 0,
        "a unified 1.0 solver table registers");
    MmsPhysicsSolverInfoV1 info{{sizeof(info), 1, 0}};
    Check(ps::Query(&probe, handle, &info) == MMS_OK &&
          (info.capabilities & MMS_PHYSICS_CAP_ENGINE_SETTINGS) != 0,
        "the settings capability is reported to the host");
    Check(ps::HasEngineSettings(handle) && ps::EngineNameUtf8(handle).empty(),
        "settings are available for the unnamed test registration");
    Check(ps::EngineSettingsSchemaJson(handle) == kSchema,
        "the host receives the engine schema document");
    Check(ps::ApplyEngineSettings(handle, R"({"maxSubsteps":2})") == MMS_OK &&
          probe.lastJson == R"({"maxSubsteps":2})" && probe.applies == 1,
        "applying settings calls the solver with the exact JSON text");
    Check(probe.busyInsideApply, "the solver callback is guarded against re-entry");
    Check(ps::ApplyEngineSettings(handle, "") == MMS_OK && probe.lastNull && probe.applies == 2,
        "an empty document resets the solver through a NULL pointer");
    std::string oversized(70u * 1024u, ' ');
    Check(ps::ApplyEngineSettings(handle, oversized) == MMS_E_ARGUMENT,
        "an oversized settings document is refused");
    Check(ps::ApplyEngineSettings(0, "{}") == MMS_E_NOT_FOUND,
        "an unknown solver handle cannot be configured");
    Check(ps::EngineNameUtf8(handle).empty() && ps::EngineSettingsSchemaJson(0).empty(),
        "unknown handles expose no name or schema");
    ps::RevokeOwner(&probe);
}

const wchar_t* draftLimit = nullptr;
int warnings = 0;

LRESULT CALLBACK HideDialog(int code, WPARAM wp, LPARAM lp) {
    if (code == HCBT_CREATEWND) {
        auto* creation = reinterpret_cast<CBT_CREATEWNDW*>(lp)->lpcs;
        if (!(creation->style & WS_CHILD)) creation->style &= ~WS_VISIBLE;
    }
    return CallNextHookEx(nullptr, code, wp, lp);
}

#include "physics_selector_wheel_checks.inc"

bool submitted = false;
void CALLBACK DriveDraft(HWND, UINT, UINT_PTR, DWORD) {
    // Both modal loops run on this test thread. Close the nested warning
    // before cancelling its owner on the next turn through the message loop.
    EnumThreadWindows(GetCurrentThreadId(), [](HWND window, LPARAM) -> BOOL {
        if (GetClassLongW(window, GCW_ATOM) != 32770 || !IsWindowEnabled(window)) return TRUE;
        constexpr int engineId = 3706;
        if (const auto engine = GetDlgItem(window, engineId)) {
            if (submitted) {
                PostMessageW(window, WM_COMMAND, IDCANCEL, 0);
                return FALSE;
            }
            submitted = true;
            Check(SendMessageW(engine, CB_GETCOUNT, 0, 0) == 3, "both registered engines are listed");
            CheckSelectorWheel(window, engine);
            Check(SendMessageW(engine, CB_SETCURSEL, 2, 0) == 2, "select the candidate engine");
            SendMessageW(window, WM_COMMAND, MAKEWPARAM(engineId, CBN_SELCHANGE), reinterpret_cast<LPARAM>(engine));
            constexpr int device = mikumikustudio::playback_timing_ui::kEngineSettingsControlBase;
            CheckSelectorWheel(window, GetDlgItem(window, device));
            constexpr int limit = device + 1;
            Check(SetDlgItemTextW(window, limit, draftLimit) != FALSE, "enter the draft engine parameter");
            PostMessageW(window, WM_COMMAND, IDOK, 0);
        } else {
            ++warnings;
            Check(EndDialog(window, IDOK) != FALSE, "close the nested settings warning");
        }
        return FALSE;
    }, 0);
}

void CheckCancelledEngineChange() {
    using namespace mikumikustudio;
    Probe original, candidate;
    candidate.schema = kSchema;
    auto originalApi = original.Api();
    originalApi.create = [](void* user, const MmsPhysicsSceneV1*, MmsPhysicsWorld* out) -> MmsResult {
        *out = reinterpret_cast<MmsPhysicsWorld>(user);
        return MMS_OK;
    };
    auto candidateApi = candidate.Api();
    MmsHandle before{}, after{};
    Check(ps::Register(&original, &originalApi, &before, L"Original") == MMS_OK &&
          ps::SelectFromHost(before) == MMS_OK, "select the original engine");
    auto world = ps::Create(before, MmsPhysicsSceneV1{}, 0);
    // The overlong engine key forces a save error without touching the settings file.
    const std::wstring unsavable(pes::kMaximumEngineKeyBytes + 1, L'X');
    Check(ps::Register(&candidate, &candidateApi, &after, unsavable) == MMS_OK, "register a draft engine");
    const std::string previous = R"({"maxSubsteps":3})";
    Check(ps::ApplyEngineSettings(after, previous) == MMS_OK, "seed candidate settings");

    auto app = std::make_unique<MMDApp>();
    app->state = MMDAppState{};
    app->EnglishUI() = 1;
    app->PlaybackTiming() = playback_timing::Settings{};
    app->MainWindow() = CreateWindowExW(0, L"STATIC", L"", WS_OVERLAPPED, 0, 0, 100, 100,
        nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    const auto hide = SetWindowsHookExW(WH_CBT, HideDialog, nullptr, GetCurrentThreadId());
    const auto inspect = SetTimer(nullptr, 0, 20, DriveDraft);
    Check(hide && inspect && app->MainWindow(), "install local settings dialog hooks");
    if (hide && inspect && app->MainWindow()) {
        const auto attempt = [&](const wchar_t* limit, unsigned callbacks) {
            draftLimit = limit;
            warnings = 0;
            submitted = false;
            const auto initial = candidate.applies;
            playback_timing_ui::HandleCommand(app.get(), 32925);
            std::printf("draft %ls warnings=%d callbacks=%u active=%llu\n", draftLimit, warnings, candidate.applies - initial, ps::Active());
            Check(warnings == 1, "a failed draft shows one warning before cancellation");
            Check(candidate.applies == initial + callbacks, "the failed draft applies only the expected callbacks");
            Check(candidate.lastJson == previous && ps::AppliedEngineSettings(after) == previous,
                  "a failed draft preserves the previously accepted parameters");
        };
        attempt(L"99", 0);
        candidate.rejectNext = true;
        attempt(L"5", 2);
        attempt(L"6", 2);
        Check(ps::Active() == before && world && world->Available(), "cancelling retains the active engine and world");
        Check(ps::SelectFromHost(after) == MMS_OK, "select the same engine for a failed update");
        candidate.rejectNext = true;
        attempt(L"7", 2);
        Check(ps::Active() == after, "the same engine remains active after a failed update");
    }
    if (inspect) KillTimer(nullptr, inspect);
    if (hide) UnhookWindowsHookEx(hide);
    if (app->MainWindow()) DestroyWindow(app->MainWindow());
    ps::RevokeOwner(&candidate);
    ps::RevokeOwner(&original);
}

void CheckApplyPersisted() {
    const auto file = TestFile(L"physics-engine-apply-" +
        std::to_wstring(GetCurrentProcessId()) + L".json");
    const auto lock = fs::path(file.native() + L".lock");
    std::error_code ignored;
    fs::remove(file, ignored);
    fs::remove(lock, ignored);
    Probe probe;
    probe.schema = kSchema;
    auto api = probe.Api();
    MmsHandle handle = 0;
    Check(ps::Register(&probe, &api, &handle) == MMS_OK, "named probe registers");
    Check(pes::ApplyPersistedAt(file, handle) == MMS_OK &&
          probe.lastJson == kDefaults && probe.applies == 1,
        "a solver without persisted values receives the schema defaults");
    Check(pes::SavePersistedAt(file, "engine-settings-probe", R"({"maxSubsteps":3})"),
        "seed persisted engine values");
    // EngineNameUtf8 needs the display name used at registration.
    ps::RevokeOwner(&probe);
    Probe named;
    named.schema = kSchema;
    auto namedApi = named.Api();
    MmsHandle namedHandle = 0;
    Check(ps::Register(&named, &namedApi, &namedHandle, L"engine-settings-probe") == MMS_OK,
        "named probe registers with a display name");
    Check(pes::ApplyPersistedAt(file, namedHandle) == MMS_OK &&
          named.lastJson ==
              R"({"computeDevice":"cpu","damping":0.5,"maxSubsteps":3,"predict":true})",
        "the persisted values reach the solver before its first world");
    ps::RevokeOwner(&named);
    fs::remove(file, ignored);
    fs::remove(lock, ignored);

    Probe plain;
    plain.schema = "";
    auto plainApi = plain.Api();
    plainApi.capabilities = MMS_PHYSICS_CAP_SPHERE;
    plainApi.settingsSchema = nullptr;
    plainApi.applySettings = nullptr;
    MmsHandle plainHandle = 0;
    Check(ps::Register(&plain, &plainApi, &plainHandle) == MMS_OK,
        "a solver without engine settings registers");
    Check(pes::ApplyPersistedAt(TestFile(L"unused-engine-settings.json"), plainHandle) == MMS_OK &&
          plain.applies == 0,
        "applying persisted settings is a no-op without the capability");
    ps::RevokeOwner(&plain);
}

}  // namespace

int main() {
    CheckSchemaParsing();
    CheckSchemaRejections();
    CheckValues();
    CheckPersistence();
    CheckRegistryTables();
    CheckApplyPersisted();
    CheckCancelledEngineChange();
    std::printf("physics engine settings failures=%d\n", failures);
    return failures ? 1 : 0;
}
