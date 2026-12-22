#include "settings_dialog.hpp"

#include <cstdio>
#include <limits>
#include <sstream>

#pragma comment(lib, "comctl32.lib")

namespace {
void Check(bool ok, const char* what) {
    if (!ok) throw std::runtime_error(what);
}

ProjectSettings RoundTrip(const ProjectSettings& project, uint32_t expectedSchema) {
    Check(ProjectSchemaFor(project) == expectedSchema, "project schema");
    auto bytes = EncodeProject(project);
    ProjectSettings decoded;
    decoded.layer.sceneDirect = !project.layer.sceneDirect;
    decoded.layer.showEnvironmentBackground = !project.layer.showEnvironmentBackground;
    Check(DecodeProject({bytes.data(), bytes.size()}, decoded, expectedSchema), "project decode");
    Check(decoded.layer.sceneDirect == project.layer.sceneDirect, "scene direct setting");
    Check(decoded.layer.showEnvironmentBackground == project.layer.showEnvironmentBackground, "HDR background setting");
    Check(EncodeProject(decoded) == bytes, "project round trip");
    ProjectSettings truncated;
    Check(!DecodeProject({bytes.data(), bytes.size() - 1}, truncated, expectedSchema), "truncated project");
    return decoded;
}

void TestSettings() {
    const MaterialKey key{L"模型.pmx", 0, 1};
    ProjectSettings project;
    project.materials[key].styles = UseSphere;
    project.materials[{L"模型.pmx", 0, 2}].mode = Subsurface;
    project.lights.emplace_back();
    Check(!RoundTrip(project, 4).layer.lightingTakeover, "v4 takeover default");
    project.previewDenoiser = RrQuality;
    Check(!RoundTrip(project, 5).materials.at(key).HasLightingOverride(), "v5 material defaults");
    project.layer.publishDirectAov = true;
    project.layer.excludedModels.emplace_back(L"背景.pmx", 2);
    const auto legacy = RoundTrip(project, 6);
    Check(!legacy.layer.lightingTakeover && !legacy.materials.at(key).HasLightingOverride(), "v6 defaults");

    project.layer.lightingTakeover = true;
    const auto enabled = RoundTrip(project, 7);
    Check(enabled.layer.lightingTakeover && enabled.layer.autoComposite && enabled.layer.publishDirectAov &&
          enabled.layer.IsModelExcluded(L"背景.pmx", 2), "takeover retains previous layer settings");
    project.layer.lightingTakeover = false;
    auto& mat = project.materials.at(key);
    mat.styles = 0;
    mat.shadowStrength = 0.f;
    mat.indirectStrength = 4.f;
    const auto saved = RoundTrip(project, 7);
    Check(!saved.layer.lightingTakeover && saved.materials.at(key).shadowStrength == 0.f &&
          saved.materials.at(key).indirectStrength == 4.f, "original material keeps overrides when disabled");

    std::ostringstream json;
    settings_export::Materials(json, {{L"模型", {{key, L"材质", 0, 3, false, 0, false}}}},
                               saved.materials, settings_export::MaterialScope::Material, {0});
    Check(json.str().find("\"shadowStrength\": 0") != std::string::npos &&
          json.str().find("\"indirectStrength\": 4") != std::string::npos, "original material export");

    for (const auto& field : takeoverFields) {
        for (float invalid : {field.min - 1.f, field.max + 1.f, std::numeric_limits<float>::quiet_NaN()}) {
            auto bad = saved;
            bad.materials.at(key).*field.field = invalid;
            auto bytes = EncodeProject(bad);
            ProjectSettings result;
            Check(!DecodeProject({bytes.data(), bytes.size()}, result, 7), "invalid strength accepted");
        }
    }

    ProjectSettings takeoverOnly;
    takeoverOnly.layer.lightingTakeover = true;
    auto bytes = EncodeProject(takeoverOnly);
    ProjectSettings old;
    Check(!DecodeProject({bytes.data(), bytes.size()}, old, 6), "v6 accepted takeover flag");

    ProjectSettings direct;
    direct.layer.sceneDirect = true;
    Check(!direct.layer.IsDefault(), "scene direct remembered while takeover is off");
    const auto directOnly = RoundTrip(direct, 8);
    Check(!directOnly.layer.lightingTakeover && !directOnly.layer.publishDirectAov, "independent scene direct flag");
    bytes = EncodeProject(direct);
    for (uint32_t schema : {6u, 7u}) {
        ProjectSettings previous;
        Check(!DecodeProject({bytes.data(), bytes.size()}, previous, schema), "legacy schema accepted scene direct");
    }
    project.layer.lightingTakeover = true;
    project.layer.sceneDirect = true;
    const auto combined = RoundTrip(project, 8);
    Check(combined.layer.lightingTakeover && combined.layer.publishDirectAov &&
          combined.materials.at(key).indirectStrength == 4.f, "scene direct retains other settings");
    project.layer.sceneDirect = false;
    Check(ProjectSchemaFor(project) == 7, "disabling scene direct restores prior schema");
    project.environment.path = LR"(D:\环境贴图\夜の海.png)";
    const auto imported = RoundTrip(project, 9);
    Check(imported.environment.path == project.environment.path && !imported.environment.image,
          "environment reference should round trip without embedding pixels");
    auto previous = imported;
    Check(DecodeProject({bytes.data(), bytes.size()}, previous, 8) && previous.environment.path.empty(),
          "previous project must clear the environment reference");
    project.layer.showEnvironmentBackground = true;
    project.layer.transparentBackground = false;
    const auto backdrop = RoundTrip(project, 10);
    Check(backdrop.environment.path == project.environment.path && backdrop.layer.lightingTakeover &&
          !backdrop.layer.transparentBackground, "HDR background retains takeover and transparency preferences");
    bytes = EncodeProject(project);
    ProjectSettings v9;
    Check(!DecodeProject({bytes.data(), bytes.size()}, v9, 9), "v9 accepted HDR background flag");
    project.layer.showEnvironmentBackground = false;
    Check(ProjectSchemaFor(project) == 9, "background disabled restores environment schema");
    ProjectSettings package;
    package.layer.showEnvironmentBackground = true;
    Check(!package.layer.IsDefault() && RoundTrip(package, 10).environment.path.empty(),
          "package HDR background needs no explicit path");

    // The flags precede the empty exclusion list and environment path in this v10 fixture.
    bytes = EncodeProject(package);
    const auto flags = bytes.size() - 3 * sizeof(uint32_t);
    bytes[flags] |= 64u;
    ProjectSettings migrated;
    Check(DecodeProject({bytes.data(), bytes.size()}, migrated, 10) &&
          EncodeProject(migrated) == EncodeProject(package), "drop retired flag without changing HDR background");
    bytes[flags] &= ~32u;
    Check(DecodeProject({bytes.data(), bytes.size()}, migrated, 10) &&
          ProjectSchemaFor(migrated) == 4 && migrated.environment.path.empty(),
          "v10 with only the retired flag needs no environment map");
    bytes[flags] |= 128u;
    Check(!DecodeProject({bytes.data(), bytes.size()}, migrated, 10), "unknown v10 flag accepted");
    package.layer.showEnvironmentBackground = false;
    package.environment.path = imported.environment.path;
    bytes = EncodeProject(package);
    bytes[flags] |= 64u;
    Check(!DecodeProject({bytes.data(), bytes.size()}, v9, 9), "v9 accepted a v10 flag");
    Check(DecodeProject({bytes.data(), bytes.size()}, migrated, 10) && ProjectSchemaFor(migrated) == 9 &&
          EncodeProject(migrated) == EncodeProject(package), "v10 migration preserves the panorama path");
}

void TestLightingOptionsDialog() {
    using Ui = SettingsDialog;
    const ProjectSettings defaults;
    const std::vector<EditableMaterial> catalog;
    struct State { ProjectSettings saved, preview; bool cancelled = false; } state;
    state.saved.layer.transparentBackground = false;
    const auto open = [&] {
        return Ui(state.saved, defaults, catalog, true, &state,
            [](void* ctx, const ProjectSettings& value) { static_cast<State*>(ctx)->preview = value; },
            [](void* ctx, const ProjectSettings* value) {
                if (value) static_cast<State*>(ctx)->saved = *value;
                else static_cast<State*>(ctx)->cancelled = true;
                return true;
            });
    };
    auto dialog = open();
    const HWND window = dialog.Show(nullptr, SW_HIDE);
    const auto background = GetDlgItem(window, Ui::LayerEnvironmentBackground);
    const auto transparency = GetDlgItem(window, Ui::LayerTransparentBg);
    Check(window && IsWindowEnabled(background) && IsWindowEnabled(transparency) &&
          IsDlgButtonChecked(window, Ui::LayerEnvironmentBackground) == BST_UNCHECKED, "background initially disabled");
    const auto click = [&](HWND control) {
        const int id = GetDlgCtrlID(control);
        CheckDlgButton(window, id, IsDlgButtonChecked(window, id) == BST_CHECKED ? BST_UNCHECKED : BST_CHECKED);
        SendMessageW(window, WM_COMMAND, MAKEWPARAM(id, BN_CLICKED), reinterpret_cast<LPARAM>(control));
        SendMessageW(window, WM_TIMER, Ui::PreviewTimer, 0);
    };
    click(background);
    Check(state.preview.layer.showEnvironmentBackground && !state.saved.layer.showEnvironmentBackground &&
          !state.preview.layer.transparentBackground &&
          !IsWindowEnabled(transparency), "background preview keeps previous transparency");
    click(GetDlgItem(window, Ui::LayerTakeover));
    Check(state.preview.layer.lightingTakeover && state.preview.layer.showEnvironmentBackground &&
          IsWindowEnabled(background), "background available during takeover");
    click(background);
    Check(!state.preview.layer.showEnvironmentBackground && !IsWindowEnabled(transparency), "takeover background toggle");
    click(GetDlgItem(window, Ui::LayerTakeover));
    Check(IsWindowEnabled(transparency) && IsDlgButtonChecked(window, Ui::LayerTransparentBg) == BST_UNCHECKED,
          "restore transparency preference");
    click(background);
    SendMessageW(window, WM_COMMAND, IDOK, 0);
    Check(!dialog.Window() && state.saved.layer.showEnvironmentBackground, "commit HDR background");
    auto reopened = open();
    const HWND editor = reopened.Show(nullptr, SW_HIDE);
    Check(IsDlgButtonChecked(editor, Ui::LayerEnvironmentBackground) == BST_CHECKED, "reload HDR background");
    SendMessageW(editor, WM_COMMAND, Ui::Reset, 0);
    SendMessageW(editor, WM_TIMER, Ui::PreviewTimer, 0);
    Check(!state.preview.layer.showEnvironmentBackground && IsWindowEnabled(GetDlgItem(editor, Ui::LayerTransparentBg)),
          "reset HDR background");
    SendMessageW(editor, WM_COMMAND, IDCANCEL, 0);
    Check(!reopened.Window() && state.cancelled && state.saved.layer.showEnvironmentBackground,
          "cancelling reset preserves HDR background");
}

void TestDialog() {
    const MaterialKey first{L"模型.pmx", 0, 0}, second{L"模型.pmx", 0, 1}, other{L"场景.pmx", 1, 0};
    const std::vector<EditableMaterial> catalog{{first, L"脸", 0, 3, false, 0, false},
        {second, L"头发", 3, 3, false, 1, true}, {other, L"地面", 6, 3, false, 0, false}};
    ProjectSettings initial, preview;
    initial.environment.path = L"测试环境.png";
    initial.environment.image = std::make_shared<EnvironmentImage>(EnvironmentImage{1, 1, {{1, 0, 0, 0}}});
    initial.materials[second].mode = Pbr;
    initial.materials[second].styles = UseSphere;
    initial.layer.publishDirectAov = true;
    using Ui = SettingsDialog;
    Ui dialog(initial, initial, catalog, true, &preview,
        [](void* context, const ProjectSettings& value) { *static_cast<ProjectSettings*>(context) = value; },
        [](void*, const ProjectSettings*) { return true; });
    const auto window = dialog.Show(nullptr, SW_HIDE);
    Check(window && !IsWindowVisible(window), "hidden settings dialog");
    wchar_t environment[128]{};
    GetDlgItemTextW(window, Ui::EnvironmentStatus, environment, ARRAYSIZE(environment));
    Check(GetDlgItem(window, Ui::ImportEnvironment) && IsWindowEnabled(GetDlgItem(window, Ui::ClearEnvironment)) &&
          std::wcsstr(environment, L"测试环境.png"), "environment controls and name");
    SendMessageW(window, WM_COMMAND, MAKEWPARAM(Ui::ClearEnvironment, BN_CLICKED), 0);
    SendMessageW(window, WM_TIMER, Ui::PreviewTimer, 0);
    Check(preview.environment.path.empty() && !preview.environment.image &&
          !IsWindowEnabled(GetDlgItem(window, Ui::ClearEnvironment)) && initial.environment.image,
          "clear environment updates preview without touching initial settings");
    const auto opacity = GetDlgItem(window, Ui::LayerOpacity + Ui::SliderOffset);
    const auto original = SendMessageW(opacity, TBM_GETPOS, 0, 0);
    for (int tick : {530, 529, 531, int(original)}) {
        SendMessageW(opacity, TBM_SETPOS, TRUE, tick);
        SendMessageW(window, WM_HSCROLL, TB_THUMBTRACK, reinterpret_cast<LPARAM>(opacity));
        SendMessageW(opacity, WM_MOUSEWHEEL, MAKEWPARAM(0, WORD(-WHEEL_DELTA)), 0);
        SendMessageW(opacity, WM_MOUSEHWHEEL, MAKEWPARAM(0, WHEEL_DELTA), 0);
        wchar_t number[32]{};
        GetDlgItemTextW(window, Ui::LayerOpacity, number, 32);
        Check(opacity && std::abs(std::wcstod(number, nullptr) * 1000. - tick) < .001 &&
              SendMessageW(opacity, TBM_GETPOS, 0, 0) == tick,
              "layer opacity shows each preview tick without feeding back into the thumb");
    }
    SendMessageW(window, WM_HSCROLL, TB_ENDTRACK, reinterpret_cast<LPARAM>(opacity));
    wchar_t label[64]{};
    GetDlgItemTextW(window, Ui::LayerTakeover, label, 64);
    Check(!wcscmp(label, L"接管间接光"), "indirect takeover label");
    Check(!IsWindowEnabled(GetDlgItem(window, Ui::LayerSceneDirect)) &&
          IsDlgButtonChecked(window, Ui::LayerSceneDirect) == BST_UNCHECKED, "scene direct initially off");
    const auto toggle = [&](bool enabled) {
        CheckDlgButton(window, Ui::LayerTakeover, enabled ? BST_CHECKED : BST_UNCHECKED);
        SendMessageW(window, WM_COMMAND, MAKEWPARAM(Ui::LayerTakeover, BN_CLICKED), 0);
        SendMessageW(window, WM_TIMER, Ui::PreviewTimer, 0);
        Check(preview.layer.lightingTakeover == enabled, "preview takeover mode");
        Check(bool(IsWindowEnabled(GetDlgItem(window, Ui::LayerAutoComposite))) == !enabled,
              "automatic compositing control state");
        Check(bool(IsWindowEnabled(GetDlgItem(window, Ui::LayerSceneDirect))) == enabled &&
              bool(IsWindowEnabled(GetDlgItem(window, Ui::LayerPublishDirect))) == !enabled,
              "separate scene and layer direct controls");
    };
    const auto sceneDirect = [&](bool enabled) {
        CheckDlgButton(window, Ui::LayerSceneDirect, enabled ? BST_CHECKED : BST_UNCHECKED);
        SendMessageW(window, WM_COMMAND, MAKEWPARAM(Ui::LayerSceneDirect, BN_CLICKED), 0);
        SendMessageW(window, WM_TIMER, Ui::PreviewTimer, 0);
        Check(preview.layer.sceneDirect == enabled && preview.layer.publishDirectAov,
              "scene direct independent of direct AOV");
    };
    toggle(true);
    sceneDirect(true);
    Check(IsWindowEnabled(GetDlgItem(window, Ui::Takeover)) != FALSE, "original material controls");
    SetDlgItemTextW(window, Ui::Takeover, L"0.25");
    SetDlgItemTextW(window, Ui::Takeover + 1, L"2.5");
    SendMessageW(window, WM_COMMAND, MAKEWPARAM(Ui::ApplyObjectLighting, BN_CLICKED), 0);
    SendMessageW(window, WM_TIMER, Ui::PreviewTimer, 0);
    Check(preview.materials.size() == 2 && preview.materials.at(first).shadowStrength == .25f &&
          preview.materials.at(second).indirectStrength == 2.5f && preview.materials.at(second).mode == Pbr &&
          preview.materials.at(second).styles == UseSphere && !preview.materials.count(other),
          "copy strengths to selected model only");
    toggle(false);
    Check(preview.layer.publishDirectAov && preview.layer.autoComposite, "restore composite controls");
    Check(preview.layer.sceneDirect && IsDlgButtonChecked(window, Ui::LayerSceneDirect) == BST_CHECKED,
          "retain scene direct when leaving takeover");
    toggle(true);
    Check(preview.layer.sceneDirect, "restore scene direct when reentering takeover");
    sceneDirect(false);
    toggle(false);
    SetDlgItemTextW(window, Ui::Takeover, L"1");
    SetDlgItemTextW(window, Ui::Takeover + 1, L"1");
    SendMessageW(window, WM_TIMER, Ui::PreviewTimer, 0);
    Check(!preview.materials.count(first) && preview.materials.at(second).shadowStrength == .25f,
          "reset just the selected material");
}

void TestLayerWheel() {
    using Ui = SettingsDialog;
    ProjectSettings initial, preview;
    initial.layer.blendMode = 2;
    initial.layer.opacity = .5f;
    const std::vector<EditableMaterial> catalog;
    Ui dialog(initial, initial, catalog, true, &preview,
        [](void* context, const ProjectSettings& value) { *static_cast<ProjectSettings*>(context) = value; },
        [](void*, const ProjectSettings*) { return true; });
    const HWND window = dialog.Show(nullptr, SW_HIDE);
    const HWND tabs = GetDlgItem(window, Ui::Tabs);
    TabCtrl_SetCurSel(tabs, 3);
    NMHDR changed{tabs, Ui::Tabs, TCN_SELCHANGE};
    SendMessageW(window, WM_NOTIFY, Ui::Tabs, reinterpret_cast<LPARAM>(&changed));
    const HWND blend = GetDlgItem(window, Ui::LayerBlendMode);
    const HWND opacity = GetDlgItem(window, Ui::LayerOpacity + Ui::SliderOffset);
    const auto center = [](HWND control) {
        RECT r{};
        Check(IsWindowEnabled(control) && (GetWindowLongW(control, GWL_STYLE) & WS_VISIBLE) &&
              GetWindowRect(control, &r) && !IsRectEmpty(&r), "active layer control has a screen rectangle");
        return MAKELPARAM((r.left + r.right) / 2, (r.top + r.bottom) / 2);
    };
    const auto overSlider = center(opacity), overBlend = center(blend);
    SetFocus(blend);
    SendMessageW(window, WM_TIMER, Ui::PreviewTimer, 0);
    const auto unchanged = [&] {
        return GetFocus() == blend && SendMessageW(blend, CB_GETCURSEL, 0, 0) == 1 &&
               SendMessageW(opacity, TBM_GETPOS, 0, 0) == 500 &&
               preview.layer.blendMode == 2 && preview.layer.opacity == .5f;
    };
    Check(unchanged(), "layer wheel starts with focused blend selector and half opacity");
    for (bool dragging : {false, true}) {
        if (dragging) SetCapture(opacity);
        for (UINT message : {WM_MOUSEWHEEL, WM_MOUSEHWHEEL}) {
            for (int delta : {-WHEEL_DELTA, WHEEL_DELTA}) {
                SendMessageW(blend, message, MAKEWPARAM(dragging ? MK_LBUTTON : 0, WORD(delta)),
                             dragging ? overBlend : overSlider);
                Check(!KillTimer(window, Ui::PreviewTimer), "blocked wheel queued a layer preview");
                SendMessageW(window, WM_TIMER, Ui::PreviewTimer, 0);
                Check(unchanged() && GetCapture() == (dragging ? opacity : nullptr),
                      "focused blend selector ignores wheel over slider and during capture");
            }
        }
        if (dragging) ReleaseCapture();
    }
    SendMessageW(blend, WM_MOUSEWHEEL, MAKEWPARAM(0, WORD(-WHEEL_DELTA)), overBlend);
    SendMessageW(window, WM_TIMER, Ui::PreviewTimer, 0);
    Check(GetFocus() == blend && SendMessageW(blend, CB_GETCURSEL, 0, 0) == 2 &&
          preview.layer.blendMode == 3 && preview.layer.opacity == .5f,
          "wheel over blend selector after release previews one change");
}

void TestDelayedMaterialCatalog() {
    using Ui = SettingsDialog;
    ProjectSettings initial, saved;
    initial.layer.excludedModels.emplace_back(L"模型.pmx", 2);
    initial.layer.sceneDirect = true;
    std::vector<EditableMaterial> catalog;
    const auto makeDialog = [&] {
        return Ui(initial, initial, catalog, true, &saved,
            [](void* context, const ProjectSettings& value) { *static_cast<ProjectSettings*>(context) = value; },
            [](void* context, const ProjectSettings* value) {
                if (value) *static_cast<ProjectSettings*>(context) = *value;
                return true;
            });
    };
    auto empty = makeDialog();
    const auto firstWindow = empty.Show(nullptr, SW_HIDE);
    Check(firstWindow && !IsWindowEnabled(GetDlgItem(firstWindow, Ui::ModelObject)), "empty catalog");
    Check(IsDlgButtonChecked(firstWindow, Ui::LayerSceneDirect) == BST_CHECKED &&
          !IsWindowEnabled(GetDlgItem(firstWindow, Ui::LayerSceneDirect)), "load inactive scene direct preference");
    SendMessageW(firstWindow, WM_COMMAND, IDOK, 0);
    Check(!empty.Window() && saved.layer.excludedModels == initial.layer.excludedModels && saved.layer.sceneDirect,
          "accept before the first frame preserves layer settings");

    auto dialog = makeDialog();
    const auto window = dialog.Show(nullptr, SW_HIDE);
    Check(window && !IsWindowVisible(window), "hidden catalog dialog");
    const auto refresh = [&] {
        dialog.MaterialCatalogChanged();
        SendMessageW(window, WM_TIMER, Ui::CatalogTimer, 0);
    };
    const auto enabled = [&](int id) { return IsWindowEnabled(GetDlgItem(window, id)) != FALSE; };
    const MaterialKey second{L"模型.pmx", 2, 1};
    catalog = {{{L"模型.pmx", 2, 0}, L"脸", 0, 3, false, 0, false},
               {second, L"头发", 3, 3, false, 0, false}};
    refresh();
    Check(enabled(Ui::ModelObject) && enabled(Ui::ModelMaterial) && enabled(Ui::Mode) &&
          SendDlgItemMessageW(window, Ui::ModelMaterial, CB_GETCOUNT, 0, 0) == 2, "catalog selectors");
    Check(enabled(Ui::Takeover) && !enabled(Ui::Material), "original material controls after refresh");
    SendDlgItemMessageW(window, Ui::ModelMaterial, CB_SETCURSEL, 1, 0);
    SendMessageW(window, WM_COMMAND, MAKEWPARAM(Ui::ModelMaterial, CBN_SELCHANGE), 0);
    SendDlgItemMessageW(window, Ui::Mode, CB_SETCURSEL, Pbr, 0);
    SendMessageW(window, WM_COMMAND, MAKEWPARAM(Ui::Mode, CBN_SELCHANGE), 0);
    Check(enabled(Ui::Material) && !enabled(Ui::PickScatteringColor), "PBR material controls");
    SetDlgItemTextW(window, Ui::Material, L"0.25");
    SendMessageW(window, WM_TIMER, Ui::PreviewTimer, 0);
    Check(saved.materials.size() == 1 && saved.materials.at(second).mode == Pbr &&
          saved.materials.at(second).roughness == .25f, "edit selected material after refresh");
    catalog.clear();
    refresh();
    Check(!enabled(Ui::ModelObject) && !enabled(Ui::ModelMaterial) && !enabled(Ui::Mode) &&
          !enabled(Ui::Material) && !enabled(Ui::Takeover), "disable material controls after removal");
}
}

int main() try {
    TestSettings();
    INITCOMMONCONTROLSEX common{sizeof(common), ICC_WIN95_CLASSES};
    Check(InitCommonControlsEx(&common) != FALSE, "register common controls");
    TestDialog();
    TestLayerWheel();
    TestLightingOptionsDialog();
    TestDelayedMaterialCatalog();
    std::puts("Path tracing settings passed");
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "Path tracing settings failed: %s\n", error.what());
    return 1;
}
