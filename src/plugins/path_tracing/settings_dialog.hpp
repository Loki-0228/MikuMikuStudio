#pragma once

#include <mms/dx12_viewport.h>
#include <mms/win32_trackbar.hpp>
#include <commctrl.h>
#pragma comment(lib, "comctl32.lib")
#include <commdlg.h>
#include <uxtheme.h>
#include <vsstyle.h>
#include <charconv>
#include <iterator>
#include <stdexcept>
#include <type_traits>
#include "settings_exports.hpp"

inline bool UpdateMaterialCatalog(std::vector<EditableMaterial>& catalog,
                                  const MmsDx12ViewportMaterialIdentityV1* identities,
                                  const MmsDx12ViewportMaterialV1* materials, uint32_t count,
                                  const MmsDx12ViewportMaterialStyleV1* styles) {
    if (!identities || !materials || count > maxMaterials) count = 0;
    size_t row = 0;
    uint32_t i = 0;
    for (; i < count; ++i) {
        const auto& identity = identities[i];
        if (!identity.modelPath || !*identity.modelPath) continue;
        if (row == catalog.size()) break;
        const auto& entry = catalog[row++];
        const auto& [path, slot, index] = entry.key;
        const auto& material = materials[i];
        if (path != identity.modelPath || slot != identity.modelSlot || index != identity.materialIndex ||
            entry.name != (identity.materialName ? identity.materialName : L"") ||
            entry.firstIndex != material.firstIndex || entry.indexCount != material.indexCount ||
            entry.accessory != bool(material.flags & MMS_DX12_VIEWPORT_MATERIAL_ACCESSORY) ||
            entry.sphereMode != (styles && styles[i].sphereMap ? styles[i].sphereMode : 0) ||
            entry.hasToon != bool(styles && styles[i].toonRamp)) break;
    }
    if (i == count && row == catalog.size()) return false;

    std::vector<EditableMaterial> next;
    next.reserve(count);
    for (i = 0; i < count; ++i) {
        const auto& identity = identities[i];
        if (!identity.modelPath || !*identity.modelPath) continue;
        next.push_back({{identity.modelPath, identity.modelSlot, identity.materialIndex},
                           identity.materialName ? identity.materialName : L"", materials[i].firstIndex,
                           materials[i].indexCount, bool(materials[i].flags & MMS_DX12_VIEWPORT_MATERIAL_ACCESSORY),
                           styles && styles[i].sphereMap ? styles[i].sphereMode : 0, bool(styles && styles[i].toonRamp)});
    }
    catalog.swap(next);
    return true;
}

class SettingsDialog {
public:
    enum { Tabs = 100, ModelMaterial, Mode, Reset, Skin, ModelObject, Light = 200, Quality = 220, Accumulation = 230, Material = 240,
           Takeover = 250, ApplyObjectLighting = 252,
           LightList = 260, AddLight, DeleteLight, LightType, LightEnabled, ImportIes, ExportController, UnlinkController,
           IesName, ControllerName, ExportOneLight, ExportAllLights, ExportOneMaterial, ExportModel, ExportModels,
           ScatteringSwatch, PickScatteringColor, ToonStyle, SphereStyle, StyleStatus, PreviewDenoiserChoice, PreviewDenoiserStatus,
           ImportEnvironment, ClearEnvironment, EnvironmentStatus,
           LightPosition = 300, LightRotation = 303, LightColor = 306, LightValue = 310,
           LayerBlendMode = 400, LayerOpacity, LayerOrder, LayerAutoComposite, LayerTransparentBg,
           LayerPublishDirect, LayerModelList, LayerSelectAll, LayerInvertSelection, LayerTakeover, LayerSceneDirect,
           LayerEnvironmentBackground,
           SliderOffset = 1000 };
    enum { PreviewTimer = 1, CatalogTimer = 2 };

private:
    struct LightField { const wchar_t* label; float SceneLight::*value; float min, max; };
    static constexpr LightField lightParameters[] = {
        {L"强度", &SceneLight::intensity, 0, 100000}, {L"范围（0 为不限）", &SceneLight::range, 0, 100000},
        {L"宽度／半径", &SceneLight::width, .001f, 10000}, {L"高度／管半径", &SceneLight::height, .001f, 10000},
        {L"内锥半角（度）", &SceneLight::innerAngle, 0, 179}, {L"外锥半角（度）", &SceneLight::outerAngle, .1f, 179},
        {L"轮廓指数", &SceneLight::rimPower, .1f, 16},
    };
    struct NumberControl {
        HWND slider;
        float min, max;
        bool integer;

        int Ticks() const { return integer ? int(max - min) : 1000; }

        float Value(int position) const {
            if (integer) return min + float(position);
            const double t = double(position) / Ticks();
            const double span = double(max) - min;
            const double value = min + (span > 4 ? .1 * std::expm1(t * std::log1p(span * 10)) : t * span);
            return std::clamp(float(std::round(value * 1000) / 1000), min, max);
        }

        int Position(float value) const {
            if (integer) return int(value - min);
            const double span = double(max) - min;
            const double offset = double(value) - min;
            const double fraction = span > 4 ? std::log1p(offset * 10) / std::log1p(span * 10) : offset / span;
            return int(std::lround(fraction * Ticks()));
        }
    };
    const ProjectSettings& defaults_;
    const std::vector<EditableMaterial>& catalog_;
    const bool materialStyleService_;
    std::vector<MaterialGroup> objects_;
    HWND window_ = nullptr;
    size_t selectedObject_ = 0;
    size_t selectedLight_ = 0;
    std::vector<HWND> pages_[4];
    std::map<int, NumberControl> numbers_;
    int sliderEdit_ = 0;
    void* context_;
    void (*preview_)(void*, const ProjectSettings&);
    bool (*finish_)(void*, const ProjectSettings*);
    bool ready_ = false;
    bool pending_ = false;
    bool loadingMaterial_ = false;
    bool loadingLight_ = false;
    bool loadingLayer_ = false;
    COLORREF scatteringColor_ = RGB(255, 255, 255);
    COLORREF customScatteringColors_[16]{};

    static std::vector<MaterialGroup> GroupMaterials(const std::vector<EditableMaterial>& catalog) {
        std::vector<MaterialGroup> objects;
        std::map<std::tuple<bool, uint32_t, std::wstring_view>, size_t> byObject;
        for (const auto& material : catalog) {
            const auto& [path, slot, index] = material.key;
            const auto [entry, inserted] = byObject.try_emplace({material.accessory, slot, path}, objects.size());
            if (inserted) {
                const auto file = std::filesystem::path(path).filename().wstring();
                objects.push_back({file + L" [" + std::to_wstring(slot + 1) + L"]", {}});
            }
            objects[entry->second].materials.push_back(material);
        }
        for (auto& object : objects) {
            std::sort(object.materials.begin(), object.materials.end(), [](const auto& a, const auto& b) {
                return std::get<2>(a.key) < std::get<2>(b.key);
            });
        }
        return objects;
    }

    void ApplyMaterialStyles(const std::vector<MaterialGroup>& models, const settings_export::ModelSelectionResult& batch) {
        using Selection = settings_export::ModelSelectionResult;
        auto overrides = draft.materials;
        for (const auto index : batch.models) {
            for (const auto& material : models[index].materials) {
                const auto found = overrides.find(material.key);
                MaterialSettings value = found != overrides.end() ? found->second : MaterialSettings{};
                const auto apply = [&](MaterialStyle style, Selection::Change change) {
                    if (change == Selection::Enable) value.styles |= style;
                    if (change == Selection::Disable) value.styles &= ~uint32_t(style);
                };
                apply(UseToon, batch.toon);
                apply(UseSphere, batch.sphere);
                if (value.mode != Original || value.styles || value.HasLightingOverride())
                    overrides.insert_or_assign(material.key, value);
                else if (found != overrides.end()) overrides.erase(found);
            }
        }
        if (overrides.size() > maxMaterials) {
            MessageBoxW(window_, L"工程材质覆盖数量已达上限。", L"模型材质批量设置", MB_OK | MB_ICONWARNING);
            return;
        }
        draft.materials.swap(overrides);
        LoadSelectedMaterial();
        QueuePreview();
    }

    void ApplyLightingToObject() {
        if (objects_.empty() || !StoreMaterial()) return;
        const auto& object = objects_[selectedObject_];
        const auto selected = draft.materials.find(object.materials[object.selected].key);
        const auto source = selected == draft.materials.end() ? MaterialSettings{} : selected->second;
        auto overrides = draft.materials;
        for (const auto& item : object.materials) {
            auto& value = overrides[item.key];
            value.shadowStrength = source.shadowStrength;
            value.indirectStrength = source.indirectStrength;
            if (value.mode == Original && !value.styles && !value.HasLightingOverride()) overrides.erase(item.key);
        }
        if (overrides.size() > maxMaterials) {
            MessageBoxW(window_, L"工程材质覆盖数量已达上限。", L"接管间接光", MB_OK | MB_ICONWARNING);
            return;
        }
        draft.materials.swap(overrides);
        QueuePreview();
    }

    void ExportMaterials(settings_export::MaterialScope scope) {
        using settings_export::MaterialScope;
        if (objects_.empty() || !StoreMaterial()) return;
        // Freeze the editor state before opening the modal selection and file dialogs.
        const HWND owner = window_;
        const auto overrides = draft.materials;
        std::vector<MaterialGroup> models;
        std::vector<size_t> selection;
        if (scope == MaterialScope::Models) {
            size_t current = objects_.size();
            for (size_t i = 0; i < objects_.size(); ++i) {
                if (objects_[i].materials.front().accessory) continue;
                if (i == selectedObject_) current = models.size();
                models.push_back(objects_[i]);
            }
            if (models.empty()) return;
            auto batch = settings_export::ModelSelection(models, current).Show(owner);
            if (batch.models.empty() || !IsWindow(owner)) return;
            if (batch.apply) { ApplyMaterialStyles(models, batch); return; }
            selection = std::move(batch.models);
        } else {
            models.push_back(objects_[selectedObject_]);
            selection.push_back(0);
        }
        const wchar_t* name = scope == MaterialScope::Material ? L"DXR-单个材质.json" :
            scope == MaterialScope::Model ? L"DXR-模型材质.json" : L"DXR-多模型材质.json";
        settings_export::Save(owner, L"导出材质", name, [&](std::ostream& out) {
            settings_export::Materials(out, models, overrides, scope, selection);
        });
    }

    void ExportLights(bool all) {
        if (draft.lights.empty() || !StoreLight()) return;
        const auto lights = draft.lights;
        const size_t begin = all ? 0 : selectedLight_;
        settings_export::Save(window_, L"导出灯光", all ? L"DXR-全部灯光.json" : L"DXR-单盏灯光.json",
            [&](std::ostream& out) { settings_export::Lights(out, lights, begin, all); });
    }

    void QueuePreview() {
        if (ready_ && !pending_) pending_ = SetTimer(window_, PreviewTimer, 33, nullptr) != 0;
    }

    void Finish(bool accept) {
        if (accept && (!StoreRender() || !StoreMaterial() || !StoreLight() || !StoreLayer())) return;
        if (finish_(context_, accept ? &draft : nullptr)) Close();
    }

    HWND Add(const wchar_t* type, const wchar_t* text, DWORD style, int id,
             int x, int y, int width, int height, int page = -1) {
        RECT rect{x, y, x + width, y + height};
        MapDialogRect(window_, &rect);
        const DWORD extended = std::wcscmp(type, L"EDIT") == 0 ? WS_EX_CLIENTEDGE : 0;
        HWND control = CreateWindowExW(extended, type, text, WS_CHILD | WS_VISIBLE | style,
            rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top, window_,
            reinterpret_cast<HMENU>(INT_PTR(id)), GetModuleHandleW(nullptr), nullptr);
        if (!control) throw std::runtime_error("Settings control creation failed");
        if (_wcsicmp(type, WC_COMBOBOXW) == 0 && !mms::win32::GuardTrackbarSelector(control))
            throw std::runtime_error("selector input");
        SendMessageW(control, WM_SETFONT, SendMessageW(window_, WM_GETFONT, 0, 0), FALSE);
        if (page >= 0) pages_[page].push_back(control);
        return control;
    }

    template<class T> void AddNumber(const wchar_t* label, int id, int page, int x, int y, T min, T max,
                                     int width = 167, int editWidth = 42) {
        Add(L"STATIC", label, 0, -1, x, y, width, 11, page);
        HWND slider = Add(TRACKBAR_CLASSW, L"", TBS_NOTICKS | WS_TABSTOP, SliderOffset + id,
                          x, y + 11, width - editWidth - 4, 14, page);
        if (!mms::win32::GuardTrackbarWheel(slider)) throw std::runtime_error("slider input");
        const NumberControl number{slider, float(min), float(max), std::is_integral_v<T>};
        numbers_.emplace(id, number);
        SendMessageW(slider, TBM_SETRANGEMAX, FALSE, number.Ticks());
        SendMessageW(slider, TBM_SETLINESIZE, 0, number.integer ? 1 : 10);
        Add(L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP, id, x + width - editWidth, y + 11, editWidth, 14, page);
    }

    // Page controls are siblings of the tab. Match the pane even when Windows
    // repaints a single control after its enabled state or text changes.
    bool PaintTabBackground(HWND control, HDC dc) const {
        const HWND tabs = GetDlgItem(window_, Tabs);
        const HTHEME theme = OpenThemeData(tabs, L"TAB");
        if (!theme) return false;
        RECT pane{}, client{};
        GetClientRect(control, &client);
        GetClientRect(tabs, &pane);
        TabCtrl_AdjustRect(tabs, FALSE, &pane);
        MapWindowPoints(tabs, control, reinterpret_cast<POINT*>(&pane), 2);
        const auto result = DrawThemeBackground(theme, dc, TABP_PANE, 0, &pane, &client);
        CloseThemeData(theme);
        return SUCCEEDED(result);
    }

    LRESULT DrawSlider(const NMCUSTOMDRAW& draw) const {
        if (draw.dwDrawStage == CDDS_PREPAINT) {
            HIGHCONTRASTW contrast{sizeof(contrast), 0, nullptr};
            if (SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0) &&
                (contrast.dwFlags & HCF_HIGHCONTRASTON)) return CDRF_DODEFAULT;

            return CDRF_NOTIFYITEMDRAW;
        }
        if (draw.dwDrawStage != CDDS_ITEMPREPAINT) return CDRF_DODEFAULT;

        const bool enabled = IsWindowEnabled(draw.hdr.hwndFrom) != FALSE;
        RECT rect = draw.rc;
        if (draw.dwItemSpec == TBCD_CHANNEL) {
            PaintTabBackground(draw.hdr.hwndFrom, draw.hdc);
            const LONG center = rect.top + (rect.bottom - rect.top) / 2;
            const LONG halfHeight = std::max(1L, (rect.bottom - rect.top) / 4);
            rect.top = center - halfHeight;
            rect.bottom = center + halfHeight;
            FillRect(draw.hdc, &rect, GetSysColorBrush(enabled ? COLOR_3DSHADOW : COLOR_3DLIGHT));
            return CDRF_SKIPDEFAULT;
        }
        if (draw.dwItemSpec != TBCD_THUMB) return CDRF_DODEFAULT;

        const bool active = (draw.uItemState & (CDIS_HOT | CDIS_SELECTED)) != 0;
        const int color = enabled ? (active ? COLOR_BTNTEXT : COLOR_GRAYTEXT) : COLOR_3DSHADOW;
        const LONG height = rect.bottom - rect.top;
        InflateRect(&rect, 0, -height / 5);
        const LONG diameter = std::min(rect.right - rect.left, rect.bottom - rect.top);
        const int saved = SaveDC(draw.hdc);
        if (!saved) return CDRF_DODEFAULT;
        SelectObject(draw.hdc, GetSysColorBrush(color));
        SelectObject(draw.hdc, GetStockObject(NULL_PEN));
        RoundRect(draw.hdc, rect.left, rect.top, rect.right, rect.bottom, diameter, diameter);
        RestoreDC(draw.hdc, saved);
        return CDRF_SKIPDEFAULT;
    }

    void ShowPage(unsigned index) {
        for (unsigned page = 0; page < std::size(pages_); ++page)
            for (HWND control : pages_[page]) ShowWindow(control, page == index ? SW_SHOW : SW_HIDE);
    }

    void SetNumber(int id, float value) {
        char ascii[32];
        const auto encoded = std::to_chars(ascii, ascii + sizeof(ascii), value);
        if (encoded.ec != std::errc{}) return;
        wchar_t text[32]{};
        for (const char* p = ascii; p != encoded.ptr; ++p) text[p - ascii] = wchar_t(*p);
        SetDlgItemTextW(window_, id, text);
    }

    template<class T> bool ParseNumber(int id, T min, T max, T& result) const {
        wchar_t text[64]{};
        const int length = GetDlgItemTextW(window_, id, text, ARRAYSIZE(text));
        wchar_t* end;
        const double value = std::wcstod(text, &end);
        if (end == text) return false;
        while (*end == L' ' || *end == L'\t') ++end;
        const bool inRange = std::is_integral_v<T> ? value >= min && value <= max && value == std::floor(value)
                                                  : static_cast<float>(value) >= min && static_cast<float>(value) <= max;
        if (length <= 0 || length >= int(ARRAYSIZE(text)) - 1 || *end ||
            !std::isfinite(value) || !inRange) return false;
        result = static_cast<T>(value);
        return true;
    }

    void NumberEdited(int id) {
        const auto found = numbers_.find(id);
        if (found == numbers_.end()) return;
        auto& number = found->second;
        float value;
        if (!ParseNumber(id, number.min, number.max, value) || (number.integer && value != std::floor(value))) return;
        if (id != sliderEdit_) SendMessageW(number.slider, TBM_SETPOS, TRUE, number.Position(value));
        if (id == Quality) {
            auto& accumulation = numbers_.at(Accumulation);
            if (const auto limit = float(AccumulationLimit(uint32_t(value))); accumulation.max != limit) {
                accumulation.max = limit;
                SendMessageW(accumulation.slider, TBM_SETRANGEMAX, TRUE, accumulation.Ticks());
                uint32_t frames;
                if (ParseNumber(Accumulation, 1u, maxAccumulationFrames, frames))
                    SetNumber(Accumulation, std::min(float(frames), limit));
            }
        }
    }

    template<class T> bool ReadNumber(int id, T min, T max, T& result, bool report = true) {
        if (ParseNumber(id, min, max, result)) return true;
        if (!report) return false;
        wchar_t error[96];
        swprintf_s(error, L"请输入 %g 到 %g 之间的%ls。", double(min), double(max),
                   std::is_integral_v<T> ? L"整数" : L"数值");
        auto tab = GetDlgItem(window_, Tabs);
        const unsigned page = id >= LayerBlendMode ? 3 : id >= LightPosition ? 2 : id >= Material ? 1 : 0;
        TabCtrl_SetCurSel(tab, page);
        ShowPage(page);
        MessageBoxW(window_, error, L"检查输入", MB_OK | MB_ICONWARNING);
        SetFocus(GetDlgItem(window_, id));
        SendDlgItemMessageW(window_, id, EM_SETSEL, 0, -1);
        return false;
    }

    void ShowEnvironment() const {
        const auto& map = draft.environment;
        std::wstring label = L"默认环境（建议导入 2:1 全景图）";
        if (!map.path.empty()) {
            label = map.image ? std::to_wstring(map.image->width) + L" × " + std::to_wstring(map.image->height)
                              : L"无法读取，已用默认环境";
            label += L"  " + std::filesystem::path(map.path).filename().wstring();
        }
        SetDlgItemTextW(window_, EnvironmentStatus, label.c_str());
        EnableWindow(GetDlgItem(window_, ClearEnvironment), !map.path.empty());
    }

    void PickEnvironment() {
        std::vector<wchar_t> path(32768);
        OPENFILENAMEW picker{sizeof(picker)};
        picker.hwndOwner = window_;
        picker.lpstrTitle = L"导入 HDR、EXR 或普通环境贴图";
        picker.lpstrFilter =
            L"环境贴图\0*.hdr;*.exr;*.rgbe;*.pfm;*.png;*.jpg;*.jpeg;*.bmp;*.tif;*.tiff;*.gif;*.webp;*.jxr;*.wdp\0"
            L"浮点环境贴图 (*.hdr;*.exr;*.rgbe;*.pfm)\0*.hdr;*.exr;*.rgbe;*.pfm\0"
            L"常用图片\0*.png;*.jpg;*.jpeg;*.bmp;*.tif;*.tiff;*.gif;*.webp;*.jxr;*.wdp\0"
            L"所有文件 (*.*)\0*.*\0";
        picker.lpstrFile = path.data();
        picker.nMaxFile = DWORD(path.size());
        picker.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_EXPLORER;
        if (!GetOpenFileNameW(&picker)) return;
        try {
            EnvironmentMap next;
            next.path = path.data();
            next.Load();
            draft.environment = std::move(next);
        } catch (const std::exception&) {
            MessageBoxW(window_, L"无法读取这张环境贴图，已保留原设置。\n请检查图片是否完整、尺寸是否过大或系统是否支持该格式。",
                        L"导入环境贴图", MB_OK | MB_ICONWARNING);
            return;
        }
        ShowEnvironment();
        QueuePreview();
    }

    void LoadRender() {
        ShowEnvironment();
        int id = Light;
        for (const auto& field : lightFields) SetNumber(id++, draft.render.lighting.*field.field);
        id = Quality;
        for (const auto& field : qualityFields) SetNumber(id++, float(draft.render.*field.field));
        SetNumber(Accumulation, float(draft.accumulationFrames));
        SendDlgItemMessageW(window_, PreviewDenoiserChoice, CB_SETCURSEL, draft.previewDenoiser, 0);
    }

    bool StoreRender(bool report = true) {
        auto values = draft.render;
        int id = Light;
        for (const auto& field : lightFields)
            if (!ReadNumber(id++, field.min, field.max, values.lighting.*field.field, report)) return false;
        id = Quality;
        for (const auto& field : qualityFields)
            if (!ReadNumber(id++, field.min, field.max, values.*field.field, report)) return false;
        uint32_t frames;
        if (!ReadNumber(Accumulation, 1u, AccumulationLimit(values.samplesPerPixel), frames, report)) return false;
        draft.render = values;
        draft.accumulationFrames = frames;
        const auto preview = SendDlgItemMessageW(window_, PreviewDenoiserChoice, CB_GETCURSEL, 0, 0);
        if (preview >= SpatialDenoiser && preview <= RrQuality) draft.previewDenoiser = static_cast<uint32_t>(preview);
        return true;
    }

    void UpdateMaterialFields() {
        const LRESULT mode = SendDlgItemMessageW(window_, Mode, CB_GETCURSEL, 0, 0);
        for (int i = 0; i < int(std::size(materialFields)); ++i) {
            const bool enabled = !objects_.empty() && mode > 0 && (i < 8 || mode == Subsurface);
            EnableWindow(GetDlgItem(window_, Material + i), enabled);
            EnableWindow(numbers_.at(Material + i).slider, enabled);
        }
        for (int i = 0; i < int(std::size(takeoverFields)); ++i) {
            EnableWindow(GetDlgItem(window_, Takeover + i), !objects_.empty());
            EnableWindow(numbers_.at(Takeover + i).slider, !objects_.empty());
        }
        EnableWindow(GetDlgItem(window_, ApplyObjectLighting), !objects_.empty());
        const bool sss = !objects_.empty() && mode == Subsurface;
        const HWND swatch = GetDlgItem(window_, ScatteringSwatch);
        EnableWindow(swatch, sss);
        EnableWindow(GetDlgItem(window_, PickScatteringColor), sss);
        InvalidateRect(swatch, nullptr, FALSE);
    }

    void ChooseScatteringColor() {
        if (!IsWindowEnabled(GetDlgItem(window_, PickScatteringColor))) return;
        CHOOSECOLORW picker{sizeof(picker)};
        picker.hwndOwner = window_;
        picker.rgbResult = scatteringColor_;
        picker.lpCustColors = customScatteringColors_;
        picker.Flags = CC_RGBINIT | CC_FULLOPEN;
        if (ChooseColorW(&picker)) {
            scatteringColor_ = picker.rgbResult;
            InvalidateRect(GetDlgItem(window_, ScatteringSwatch), nullptr, FALSE);
            QueuePreview();
        }
    }

    void DrawScatteringColor(const DRAWITEMSTRUCT& item) const {
        const auto color = IsWindowEnabled(item.hwndItem) ? scatteringColor_ : GetSysColor(COLOR_BTNFACE);
        if (const auto brush = CreateSolidBrush(color)) {
            FillRect(item.hDC, &item.rcItem, brush);
            DeleteObject(brush);
        }
        FrameRect(item.hDC, &item.rcItem, GetSysColorBrush(COLOR_3DSHADOW));
    }

    void LoadMaterial(const MaterialSettings& value) {
        loadingMaterial_ = true;
        scatteringColor_ = value.scatteringColor;
        int id = Material;
        for (const auto& field : materialFields) SetNumber(id++, value.*field.field);
        id = Takeover;
        for (const auto& field : takeoverFields) SetNumber(id++, value.*field.field);
        SendDlgItemMessageW(window_, Mode, CB_SETCURSEL, value.mode, 0);
        CheckDlgButton(window_, ToonStyle, value.styles & UseToon ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(window_, SphereStyle, value.styles & UseSphere ? BST_CHECKED : BST_UNCHECKED);
        UpdateStyleStatus();
        loadingMaterial_ = false;
        UpdateMaterialFields();
    }

    void UpdateStyleStatus() const {
        const auto* material = objects_.empty() ? nullptr :
            &objects_[selectedObject_].materials[objects_[selectedObject_].selected];
        constexpr const wchar_t* labels[]{L"球面贴图 / 副 Tex", L"乘法 Spa", L"加法 Spa", L"副 Tex（UV2）"};
        SetDlgItemTextW(window_, SphereStyle, labels[material ? std::min(material->sphereMode, 3u) : 0]);
        EnableWindow(GetDlgItem(window_, ToonStyle), material != nullptr);
        EnableWindow(GetDlgItem(window_, SphereStyle), material != nullptr);
        const wchar_t* status = L"";
        if (material) {
            if (!materialStyleService_) status = L"当前宿主未提供 DXR 的 Toon 和球面贴图接口";
            else if (!material->hasToon && !material->sphereMode) status = L"当前材质没有可用的 Toon 或球面贴图";
            else if (!material->hasToon) status = L"当前材质没有可用的 Toon 贴图";
            else if (!material->sphereMode) status = L"当前材质没有可用的球面贴图";
        }
        SetDlgItemTextW(window_, StyleStatus, status);
    }

    bool ReadLighting(MaterialSettings& value, bool report = true) {
        int id = Takeover;
        for (const auto& field : takeoverFields)
            if (!ReadNumber(id++, field.min, field.max, value.*field.field, report)) return false;
        return true;
    }

    bool StoreMaterial(bool report = true) {
        if (objects_.empty()) return true;
        MaterialSettings value;
        value.mode = uint32_t(SendDlgItemMessageW(window_, Mode, CB_GETCURSEL, 0, 0));
        const auto& object = objects_[selectedObject_];
        const auto& key = object.materials[object.selected].key;
        value.styles = ReadMaterialStyles();
        if (!ReadLighting(value, report)) return false;
        if (value.mode == Original && !value.styles && !value.HasLightingOverride()) {
            draft.materials.erase(key);
            return true;
        }
        value.scatteringColor = scatteringColor_;
        int id = Material;
        for (const auto& field : materialFields) {
            if ((value.mode != Original && id < Material + 8) || value.mode == Subsurface)
                if (!ReadNumber(id, field.min, field.max, value.*field.field, report)) return false;
            ++id;
        }
        if (draft.materials.size() >= maxMaterials && draft.materials.find(key) == draft.materials.end()) {
            if (report) MessageBoxW(window_, L"工程材质覆盖数量已达上限。", L"路径追踪设置", MB_OK | MB_ICONWARNING);
            return false;
        }
        draft.materials.insert_or_assign(key, value);
        return true;
    }

    uint32_t ReadMaterialStyles() const {
        return (IsDlgButtonChecked(window_, ToonStyle) == BST_CHECKED ? UseToon : 0u) |
               (IsDlgButtonChecked(window_, SphereStyle) == BST_CHECKED ? UseSphere : 0u);
    }

    bool StoreLight(bool report = true) {
        if (draft.lights.empty()) return true;
        auto light = draft.lights[selectedLight_];
        const auto type = size_t(SendDlgItemMessageW(window_, LightType, CB_GETCURSEL, 0, 0));
        if (type >= std::size(sceneLightNames)) return false;
        light.type = SceneLightType(type);
        light.enabled = IsDlgButtonChecked(window_, LightEnabled) == BST_CHECKED;
        for (int i = 0; i < 3; ++i) {
            if (!ReadNumber(LightPosition + i, -100000.f, 100000.f, light.position[i], report) ||
                !ReadNumber(LightRotation + i, -360.f, 360.f, light.rotation[i], report) ||
                !ReadNumber(LightColor + i, 0.f, 1.f, light.color[i], report)) return false;
        }
        for (int i = 0; i < int(std::size(lightParameters)); ++i) {
            const auto& field = lightParameters[i];
            if (!ReadNumber(LightValue + i, field.min, field.max, light.*field.value, report)) return false;
        }
        draft.lights[selectedLight_] = std::move(light);
        return true;
    }

    std::wstring LightLabel(size_t index, SceneLightType type) const {
        return std::to_wstring(index + 1) + L"  " + sceneLightNames[type];
    }

    void LoadLights() {
        const auto list = GetDlgItem(window_, LightList);
        SendMessageW(list, LB_RESETCONTENT, 0, 0);
        for (size_t i = 0; i < draft.lights.size(); ++i) {
            const auto label = LightLabel(i, draft.lights[i].type);
            SendMessageW(list, LB_ADDSTRING, 0, LPARAM(label.c_str()));
        }
        SendMessageW(list, LB_SETCURSEL, draft.lights.empty() ? WPARAM(-1) : selectedLight_, 0);
        LoadLight();
    }

    void LoadLight() {
        const bool hasLight = !draft.lights.empty();
        const SceneLight empty;
        const auto& light = hasLight ? draft.lights[selectedLight_] : empty;
        loadingLight_ = true;
        SendDlgItemMessageW(window_, LightType, CB_SETCURSEL, light.type, 0);
        CheckDlgButton(window_, LightEnabled, light.enabled && hasLight ? BST_CHECKED : BST_UNCHECKED);
        for (const int id : {LightType, LightEnabled, DeleteLight, ExportController, ExportOneLight, ExportAllLights})
            EnableWindow(GetDlgItem(window_, id), hasLight);
        EnableWindow(GetDlgItem(window_, ImportIes), hasLight && IsIes(light.type));
        EnableWindow(GetDlgItem(window_, UnlinkController), hasLight && !light.controller.empty());
        SetDlgItemTextW(window_, IesName, light.iesName.c_str());
        SetDlgItemTextW(window_, ControllerName, light.controller.c_str());
        for (int i = 0; i < 3; ++i) {
            for (const int base : {LightPosition, LightRotation, LightColor})
                EnableWindow(GetDlgItem(window_, base + i), hasLight);
            SetNumber(LightPosition + i, light.position[i]);
            SetNumber(LightRotation + i, light.rotation[i]);
            SetNumber(LightColor + i, light.color[i]);
        }
        const bool local = light.type != DirectionalLight && light.type != RimLight;
        const bool area = light.type == DiskLight || light.type == RectangleLight || light.type == SphereLight || light.type == TubeLight;
        const bool spot = light.type == SpotLight || light.type == SpotLightIes;
        const bool enabled[] = {true, local, area, light.type == RectangleLight || light.type == TubeLight,
                                spot, spot, light.type == RimLight};
        for (int i = 0; i < int(std::size(lightParameters)); ++i) {
            SetNumber(LightValue + i, light.*lightParameters[i].value);
            EnableWindow(GetDlgItem(window_, LightValue + i), hasLight && enabled[i]);
            EnableWindow(numbers_.at(LightValue + i).slider, hasLight && enabled[i]);
        }
        loadingLight_ = false;
    }

    void PickLightFile(bool controller) {
        if (draft.lights.empty() || !StoreLight()) return;
        auto& light = draft.lights[selectedLight_];
        wchar_t path[32768]{};
        if (controller) {
            static unsigned serial = 0;
            swprintf_s(path, L"MMS-DXR-Light-%llu-%u.pmx", GetTickCount64(), ++serial);
        }
        OPENFILENAMEW picker{sizeof(picker)};
        picker.hwndOwner = window_;
        picker.lpstrFile = path;
        picker.nMaxFile = ARRAYSIZE(path);
        picker.lpstrFilter = controller ? L"PMX 模型 (*.pmx)\0*.pmx\0" : L"IES 配光文件 (*.ies)\0*.ies\0";
        picker.lpstrDefExt = controller ? L"pmx" : L"ies";
        picker.Flags = OFN_EXPLORER | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR |
            (controller ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
        if (!(controller ? GetSaveFileNameW(&picker) : GetOpenFileNameW(&picker))) return;
        try {
            const auto filename = std::filesystem::path(path).filename().wstring();
            if (controller) {
                for (auto& other : draft.lights) {
                    if (&other != &light && !other.controller.empty() &&
                        CompareStringOrdinal(filename.c_str(), -1, other.controller.c_str(), -1, TRUE) == CSTR_EQUAL)
                        throw std::runtime_error("controller filename already used");
                }
                if (!WriteLightController(path, light.position)) throw std::runtime_error("failed to write controller");
                light.controller = filename;
            } else {
                auto profile = ReadIesProfile(path);
                if (!profile) throw std::runtime_error("unsupported IES profile");
                light.ies = std::move(profile);
                light.iesName = filename;
            }
            LoadLight();
            QueuePreview();
        } catch (...) {
            MessageBoxW(window_, controller ? L"无法写入或绑定该控制器。请使用可写路径和未绑定的文件名。"
                                           : L"无法读取配光文件。请选择 Type C、TILT=NONE 的有效 IES 文件。",
                        L"灯光设置", MB_OK | MB_ICONWARNING);
        }
    }

    void InitializeLights() {
        Add(L"BUTTON", L"添加灯光", WS_TABSTOP, AddLight, 21, 40, 65, 16, 2);
        Add(L"BUTTON", L"删除", WS_TABSTOP, DeleteLight, 92, 40, 66, 16, 2);
        Add(L"LISTBOX", L"", LBS_NOTIFY | LBS_NOINTEGRALHEIGHT | WS_TABSTOP | WS_VSCROLL | WS_BORDER,
            LightList, 21, 61, 137, 144, 2);
        Add(L"BUTTON", L"导入 IES…", WS_TABSTOP, ImportIes, 21, 211, 65, 16, 2);
        Add(L"BUTTON", L"生成控制器 PMX…", WS_TABSTOP, ExportController, 21, 233, 137, 16, 2);
        Add(L"STATIC", L"类型", 0, -1, 169, 43, 27, 12, 2);
        auto types = Add(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP,
                         LightType, 197, 40, 128, 125, 2);
        for (const wchar_t* name : sceneLightNames) SendMessageW(types, CB_ADDSTRING, 0, LPARAM(name));
        Add(L"BUTTON", L"启用", BS_AUTOCHECKBOX | WS_TABSTOP, LightEnabled, 329, 41, 37, 14, 2);
        const wchar_t* labels[] = {L"位置 X Y Z", L"旋转 X Y Z", L"颜色 R G B"};
        for (int row = 0; row < 3; ++row) {
            const int y = 60 + 18 * row;
            Add(L"STATIC", labels[row], 0, -1, 169, y + 2, 60, 12, 2);
            for (int i = 0; i < 3; ++i)
                Add(L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP, LightPosition + row * 3 + i, 228 + i * 46, y, 42, 14, 2);
        }
        for (int i = 0; i < int(std::size(lightParameters)); ++i) {
            const auto& field = lightParameters[i];
            AddNumber(field.label, LightValue + i, 2, 169 + 101 * (i % 2), 115 + 26 * (i / 2),
                      field.min, field.max, 96, 34);
        }
        Add(L"STATIC", L"", SS_ENDELLIPSIS, IesName, 92, 213, 66, 12, 2);
        Add(L"STATIC", L"载入 PMX 后，用 Light 骨骼和表情调整", 0, -1, 169, 219, 197, 12, 2);
        Add(L"STATIC", L"", SS_ENDELLIPSIS, ControllerName, 169, 235, 133, 12, 2);
        Add(L"BUTTON", L"解除绑定", WS_TABSTOP, UnlinkController, 308, 233, 58, 16, 2);
        Add(L"BUTTON", L"导出当前灯光…", WS_TABSTOP, ExportOneLight, 21, 257, 104, 16, 2);
        Add(L"BUTTON", L"导出全部灯光…", WS_TABSTOP, ExportAllLights, 133, 257, 104, 16, 2);
        LoadLights();
    }

    void PopulateLayerModels() {
        const HWND list = GetDlgItem(window_, LayerModelList);
        if (!list) return;
        loadingLayer_ = true;
        ListView_DeleteAllItems(list);
        for (size_t i = 0; i < objects_.size(); ++i) {
            const auto& obj = objects_[i];
            LVITEMW item{};
            item.mask = LVIF_TEXT;
            item.iItem = int(i);
            item.pszText = const_cast<wchar_t*>(obj.label.c_str());
            SendMessageW(list, LVM_INSERTITEMW, 0, LPARAM(&item));
            const auto& [path, slot, unusedIdx] = obj.materials.front().key;
            (void)unusedIdx;
            const bool included = !draft.layer.IsModelExcluded(path, slot);
            ListView_SetCheckState(list, int(i), included ? TRUE : FALSE);
        }
        loadingLayer_ = false;
    }

    void UpdateLayerControls() {
        const bool composite = IsDlgButtonChecked(window_, LayerTakeover) != BST_CHECKED;
        EnableWindow(GetDlgItem(window_, LayerSceneDirect), !composite);
        EnableWindow(GetDlgItem(window_, LayerTransparentBg),
                     composite && IsDlgButtonChecked(window_, LayerEnvironmentBackground) != BST_CHECKED);
        for (int id : {LayerBlendMode, LayerAutoComposite, LayerPublishDirect,
                       LayerOpacity, LayerOrder})
            EnableWindow(GetDlgItem(window_, id), composite);
        for (int id : {LayerOpacity, LayerOrder}) EnableWindow(numbers_.at(id).slider, composite);
    }

    void LoadLayer() {
        loadingLayer_ = true;
        CheckDlgButton(window_, LayerTakeover, draft.layer.lightingTakeover ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(window_, LayerSceneDirect, draft.layer.sceneDirect ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(window_, LayerEnvironmentBackground, draft.layer.showEnvironmentBackground ? BST_CHECKED : BST_UNCHECKED);
        const int blendSel = std::clamp(int(draft.layer.blendMode) - 1, 0, 4);
        SendDlgItemMessageW(window_, LayerBlendMode, CB_SETCURSEL, blendSel, 0);
        SetNumber(LayerOpacity, draft.layer.opacity);
        SetNumber(LayerOrder, float(draft.layer.order));
        CheckDlgButton(window_, LayerAutoComposite, draft.layer.autoComposite ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(window_, LayerTransparentBg, draft.layer.transparentBackground ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(window_, LayerPublishDirect, draft.layer.publishDirectAov ? BST_CHECKED : BST_UNCHECKED);
        UpdateLayerControls();
        loadingLayer_ = false;
        PopulateLayerModels();
    }

    bool StoreLayer(bool report = true) {
        draft.layer.lightingTakeover = IsDlgButtonChecked(window_, LayerTakeover) == BST_CHECKED;
        draft.layer.sceneDirect = IsDlgButtonChecked(window_, LayerSceneDirect) == BST_CHECKED;
        draft.layer.showEnvironmentBackground = IsDlgButtonChecked(window_, LayerEnvironmentBackground) == BST_CHECKED;
        // Preserve the most recent valid compositing options even when switching modes mid-edit.
        const bool required = !draft.layer.lightingTakeover;
        float opacity = draft.layer.opacity;
        int32_t order = draft.layer.order;
        if (!ReadNumber(LayerOpacity, 0.f, 1.f, opacity, report && required) && required) return false;
        if (!ReadNumber(LayerOrder, -100, 100, order, report && required) && required) return false;
        const LRESULT sel = SendDlgItemMessageW(window_, LayerBlendMode, CB_GETCURSEL, 0, 0);
        if (sel >= 0 && sel <= 4) draft.layer.blendMode = uint32_t(sel) + 1u;
        draft.layer.opacity = opacity;
        draft.layer.order = order;
        draft.layer.autoComposite = IsDlgButtonChecked(window_, LayerAutoComposite) == BST_CHECKED;
        draft.layer.transparentBackground = IsDlgButtonChecked(window_, LayerTransparentBg) == BST_CHECKED;
        draft.layer.publishDirectAov = IsDlgButtonChecked(window_, LayerPublishDirect) == BST_CHECKED;
        if (const HWND list = GetDlgItem(window_, LayerModelList); list && !objects_.empty()) {
            std::vector<ModelFilterKey> excluded;
            for (size_t i = 0; i < objects_.size(); ++i) {
                if (!ListView_GetCheckState(list, int(i))) {
                    const auto& [path, slot, unusedIdx] = objects_[i].materials.front().key;
                    (void)unusedIdx;
                    excluded.emplace_back(path, slot);
                }
            }
            draft.layer.excludedModels.swap(excluded);
        }
        return true;
    }

    void InitializeLayerPage() {
        Add(L"BUTTON", L"接管间接光", BS_AUTOCHECKBOX | WS_TABSTOP, LayerTakeover, 21, 38, 167, 15, 3);
        Add(L"BUTTON", L"接管直接光（MMS 主灯与场景灯）", BS_AUTOCHECKBOX | WS_TABSTOP,
            LayerSceneDirect, 21, 55, 171, 15, 3);
        Add(L"BUTTON", L"显示 HDR 环境背景", BS_AUTOCHECKBOX | WS_TABSTOP, LayerEnvironmentBackground, 21, 72, 167, 15, 3);
        Add(L"STATIC", L"混合模式（dxr.beauty）", 0, -1, 21, 88, 145, 12, 3);
        const HWND blend = Add(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP,
                               LayerBlendMode, 21, 101, 152, 120, 3);
        for (const wchar_t* label : {L"正常（Normal）", L"叠加（Add）", L"正片叠底（Multiply）",
                                     L"滤色（Screen）", L"深度合成（Depth）"})
            SendMessageW(blend, CB_ADDSTRING, 0, LPARAM(label));
        AddNumber(L"不透明度", LayerOpacity, 3, 21, 122, 0.f, 1.f);
        AddNumber(L"叠加顺序", LayerOrder, 3, 21, 150, -100, 100);
        Add(L"BUTTON", L"自动合成到主视口", BS_AUTOCHECKBOX | WS_TABSTOP, LayerAutoComposite, 21, 181, 155, 15, 3);
        Add(L"BUTTON", L"透明背景（仅抠出已选模型）", BS_AUTOCHECKBOX | WS_TABSTOP, LayerTransparentBg, 21, 199, 165, 15, 3);
        Add(L"BUTTON", L"同时发布直接光层（dxr.direct）", BS_AUTOCHECKBOX | WS_TABSTOP, LayerPublishDirect, 21, 217, 165, 15, 3);
        Add(L"STATIC", L"请在菜单中启用「命名层叠加」。\r\n阴影和间接光强度可在「材质」页调整。", 0, -1, 21, 242, 174, 30, 3);

        Add(L"STATIC", L"参与 DXR 渲染的模型 / 附件", 0, -1, 198, 40, 165, 12, 3);
        const HWND list = Add(WC_LISTVIEWW, L"",
                              LVS_REPORT | LVS_NOCOLUMNHEADER | LVS_SHOWSELALWAYS | WS_BORDER | WS_TABSTOP,
                              LayerModelList, 198, 54, 167, 194, 3);
        ListView_SetExtendedListViewStyle(list, LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT);
        RECT rc{};
        GetClientRect(list, &rc);
        LVCOLUMNW col{};
        col.mask = LVCF_WIDTH;
        col.cx = std::max(120, int(rc.right - rc.left) - 4);
        ListView_InsertColumn(list, 0, &col);
        Add(L"BUTTON", L"全选", WS_TABSTOP, LayerSelectAll, 198, 254, 78, 17, 3);
        Add(L"BUTTON", L"反选", WS_TABSTOP, LayerInvertSelection, 287, 254, 78, 17, 3);
        LoadLayer();
    }

    void Initialize() {
        const HWND tabs = Add(WC_TABCONTROLW, L"", WS_TABSTOP, Tabs, 8, 8, 370, 275);
        for (const auto* label : {L"渲染", L"材质", L"灯光", L"图层叠加"}) {
            TCITEMW item{};
            item.mask = TCIF_TEXT;
            item.pszText = const_cast<wchar_t*>(label);
            SendMessageW(tabs, TCM_INSERTITEMW, TabCtrl_GetItemCount(tabs), LPARAM(&item));
        }
        for (int i = 0; i < int(std::size(lightFields)); ++i) {
            const auto& field = lightFields[i];
            AddNumber(field.label, Light + i, 0, 21, 40 + i * 26, field.min, field.max);
        }
        for (int i = 0; i < int(std::size(qualityFields)); ++i) {
            const auto& field = qualityFields[i];
            AddNumber(field.label, Quality + i, 0, 198, 40 + i * 26, field.min, field.max);
        }
        AddNumber(L"累计帧数", Accumulation, 0, 198, 118, 1u, maxAccumulationFrames);
        const auto budget = L"累计最多 " + std::to_wstring(maxAccumulatedSamples) + L" 样本/像素";
        Add(L"STATIC", budget.c_str(), 0, -1, 198, 151, 167, 12, 0);
        Add(L"BUTTON", L"恢复工程初始值", WS_TABSTOP, Reset, 278, 171, 87, 16, 0);
        Add(L"STATIC", L"预览降噪", 0, -1, 198, 199, 167, 12, 0);
        const auto denoiser = Add(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_TABSTOP,
            PreviewDenoiserChoice, 198, 214, 167, 90, 0);
        for (const auto* name : {L"现有降噪（默认）", L"DLSS RR"})
            SendMessageW(denoiser, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name));
        Add(L"STATIC", L"RR 需要 NVIDIA RTX 和运行库", SS_NOPREFIX, PreviewDenoiserStatus, 198, 237, 167, 12, 0);
        Add(L"BUTTON", L"导入 HDR / EXR / 图片…", WS_TABSTOP, ImportEnvironment, 21, 255, 108, 17, 0);
        Add(L"BUTTON", L"清除", WS_TABSTOP, ClearEnvironment, 134, 255, 39, 17, 0);
        Add(L"STATIC", L"", SS_NOPREFIX | SS_ENDELLIPSIS, EnvironmentStatus, 180, 258, 185, 14, 0);

        Add(L"STATIC", L"物体", 0, -1, 21, 43, 42, 12, 1);
        Add(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, ModelObject, 66, 40, 299, 125, 1);
        Add(L"STATIC", L"子材质", 0, -1, 21, 61, 42, 12, 1);
        Add(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, ModelMaterial, 66, 58, 299, 125, 1);
        Add(L"STATIC", L"类型", 0, -1, 21, 79, 42, 12, 1);
        auto mode = Add(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_TABSTOP, Mode, 66, 76, 145, 80, 1);
        for (auto label : {L"原材质", L"PBR", L"SSS 次表面散射"}) SendMessageW(mode, CB_ADDSTRING, 0, LPARAM(label));
        Add(L"BUTTON", L"皮肤预设", WS_TABSTOP, Skin, 285, 75, 80, 16, 1);
        for (int i = 0; i < int(std::size(materialFields)); ++i) {
            const auto& field = materialFields[i];
            AddNumber(field.label, Material + i, 1, 21 + i % 3 * 118, 100 + i / 3 * 26,
                      field.min, field.max, 108, 36);
        }
        Add(L"STATIC", L"SSS 散射颜色", 0, -1, 139, 185, 70, 12, 1);
        Add(L"STATIC", L"", SS_OWNERDRAW | SS_NOTIFY, ScatteringSwatch, 215, 181, 32, 17, 1);
        Add(L"BUTTON", L"选择颜色…", WS_TABSTOP, PickScatteringColor, 257, 181, 108, 17, 1);
        for (int i = 0; i < int(std::size(takeoverFields)); ++i) {
            const auto& field = takeoverFields[i];
            AddNumber(field.label, Takeover + i, 1, 21 + i * 118, 204, field.min, field.max, 108, 36);
        }
        Add(L"BUTTON", L"将强度应用到全部子材质", WS_TABSTOP, ApplyObjectLighting, 257, 211, 108, 17, 1);
        Add(L"BUTTON", L"Toon", BS_AUTOCHECKBOX | WS_TABSTOP, ToonStyle, 21, 233, 48, 16, 1);
        Add(L"BUTTON", L"球面贴图 / 副 Tex", BS_AUTOCHECKBOX | WS_TABSTOP, SphereStyle, 76, 233, 108, 16, 1);
        Add(L"BUTTON", L"导出当前材质…", WS_TABSTOP, ExportOneMaterial, 21, 257, 104, 16, 1);
        Add(L"BUTTON", L"导出当前物体…", WS_TABSTOP, ExportModel, 133, 257, 104, 16, 1);
        Add(L"BUTTON", L"模型批量设置 / 导出…", WS_TABSTOP, ExportModels, 245, 257, 120, 16, 1);
        Add(L"STATIC", L"", SS_NOPREFIX, StyleStatus, 190, 235, 175, 15, 1);
        InitializeLights();
        InitializeLayerPage();

        Add(L"STATIC", L"按确定保留设置", 0, -1, 8, 291, 180, 15);
        Add(L"BUTTON", L"确定", BS_DEFPUSHBUTTON | WS_TABSTOP, IDOK, 269, 289, 51, 17);
        Add(L"BUTTON", L"取消", WS_TABSTOP, IDCANCEL, 327, 289, 51, 17);
        LoadRender();
        LoadObjects();
        LoadSelectedMaterial();
        ShowPage(0);
    }

    void LoadObjects() {
        const HWND selector = GetDlgItem(window_, ModelObject);
        SendMessageW(selector, CB_RESETCONTENT, 0, 0);
        for (const auto& object : objects_) SendMessageW(selector, CB_ADDSTRING, 0, LPARAM(object.label.c_str()));
        if (objects_.empty()) SendMessageW(selector, CB_ADDSTRING, 0, LPARAM(L"当前 DX12 视口暂无可编辑的模型或附件"));
        SendMessageW(selector, CB_SETCURSEL, selectedObject_, 0);
        PopulateLayerModels();
        for (int id : {ModelObject, ModelMaterial, Mode, Skin, ExportOneMaterial, ExportModel})
            EnableWindow(GetDlgItem(window_, id), !objects_.empty());
        EnableWindow(GetDlgItem(window_, ExportModels), std::any_of(objects_.begin(), objects_.end(),
            [](const auto& object) { return !object.materials.front().accessory; }));
        LoadObjectMaterials();
    }

    void RefreshMaterialCatalog() {
        auto next = GroupMaterials(catalog_);
        size_t selection = 0;
        bool retained = false;
        std::map<std::tuple<bool, uint32_t, std::wstring_view>, size_t> previous;
        for (size_t i = 0; i < objects_.size(); ++i) {
            const auto& material = objects_[i].materials.front();
            previous.emplace(std::make_tuple(material.accessory, std::get<1>(material.key),
                                             std::wstring_view(std::get<0>(material.key))), i);
        }
        for (size_t i = 0; i < next.size(); ++i) {
            auto& object = next[i];
            const auto& material = object.materials.front();
            const auto found = previous.find({material.accessory, std::get<1>(material.key), std::get<0>(material.key)});
            if (found == previous.end()) continue;
            const auto& old = objects_[found->second];
            const auto& key = old.materials[old.selected].key;
            const auto selected = std::find_if(object.materials.begin(), object.materials.end(),
                [&](const auto& item) { return item.key == key; });
            if (selected != object.materials.end()) object.selected = selected - object.materials.begin();
            if (found->second == selectedObject_) {
                selection = i;
                retained = selected != object.materials.end();
            }
        }
        if (!retained) StoreMaterial(false);
        objects_.swap(next);
        selectedObject_ = selection;
        LoadObjects();
        if (retained) UpdateStyleStatus();
        else LoadSelectedMaterial();
    }

    void LoadObjectMaterials() {
        const HWND selector = GetDlgItem(window_, ModelMaterial);
        SendMessageW(selector, CB_RESETCONTENT, 0, 0);
        if (objects_.empty()) return;
        const auto& object = objects_[selectedObject_];
        for (const auto& item : object.materials) {
            auto label = L"#" + std::to_wstring(std::get<2>(item.key) + 1);
            if (!item.name.empty()) label += L"  " + item.name;
            SendMessageW(selector, CB_ADDSTRING, 0, LPARAM(label.c_str()));
        }
        SendMessageW(selector, CB_SETCURSEL, object.selected, 0);
    }

    void LoadSelectedMaterial() {
        auto found = draft.materials.end();
        if (!objects_.empty()) {
            const auto& object = objects_[selectedObject_];
            found = draft.materials.find(object.materials[object.selected].key);
        }
        LoadMaterial(found == draft.materials.end() ? MaterialSettings{} : found->second);
    }

    void ChangeMaterialSelection(int control) {
        if (objects_.empty()) return;
        auto& object = objects_[selectedObject_];
        const bool changeObject = control == ModelObject;
        const auto previous = changeObject ? selectedObject_ : object.selected;
        const auto count = changeObject ? objects_.size() : object.materials.size();
        const auto selection = size_t(SendDlgItemMessageW(window_, control, CB_GETCURSEL, 0, 0));
        if (selection == previous) return;
        if (selection >= count || !StoreMaterial()) {
            SendDlgItemMessageW(window_, control, CB_SETCURSEL, previous, 0);
            return;
        }
        if (changeObject) {
            selectedObject_ = selection;
            LoadObjectMaterials();
        } else {
            object.selected = selection;
        }
        LoadSelectedMaterial();
    }

    static INT_PTR CALLBACK Procedure(HWND window, UINT message, WPARAM command, LPARAM data) noexcept {
        auto* self = reinterpret_cast<SettingsDialog*>(GetWindowLongPtrW(window, DWLP_USER));
        try {
            if (message == WM_INITDIALOG) {
                self = reinterpret_cast<SettingsDialog*>(data);
                self->window_ = window;
                SetWindowLongPtrW(window, DWLP_USER, LONG_PTR(self));
                SetWindowTextW(window, L"路径追踪设置");
                self->Initialize();
                return TRUE;
            }
            if (!self) return FALSE;
            if (message == WM_CLOSE) { self->Finish(false); return TRUE; }
            if (message == WM_NCDESTROY) {
                self->draft.environment.image.reset();
                self->window_ = nullptr;
                return FALSE;
            }
            if (message == WM_TIMER && command == CatalogTimer) {
                if (IsWindowEnabled(window) &&
                    !SendDlgItemMessageW(window, ModelObject, CB_GETDROPPEDSTATE, 0, 0) &&
                    !SendDlgItemMessageW(window, ModelMaterial, CB_GETDROPPEDSTATE, 0, 0)) {
                    KillTimer(window, CatalogTimer);
                    self->RefreshMaterialCatalog();
                }
                return TRUE;
            }
            if (message == WM_TIMER && command == PreviewTimer) {
                KillTimer(window, PreviewTimer);
                self->pending_ = false;
                if (self->StoreRender(false) && self->StoreMaterial(false) &&
                    self->StoreLight(false) && self->StoreLayer(false))
                    self->preview_(self->context_, self->draft);
                return TRUE;
            }
            if (message == WM_CTLCOLORSTATIC || message == WM_CTLCOLORBTN) {
                const auto control = reinterpret_cast<HWND>(data);
                const auto dc = reinterpret_cast<HDC>(command);
                const int id = GetDlgCtrlID(control);
                const bool pageText = id == StyleStatus || id == PreviewDenoiserStatus || id == EnvironmentStatus ||
                    id == IesName || id == ControllerName || id == ToonStyle || id == SphereStyle ||
                    id == LightEnabled || id == LayerTakeover || id == LayerSceneDirect || id == LayerEnvironmentBackground ||
                    id == LayerAutoComposite || id == LayerTransparentBg || id == LayerPublishDirect;
                if (id == -1 || (pageText && self->PaintTabBackground(control, dc))) {
                    SetBkMode(dc, TRANSPARENT);
                    return INT_PTR(GetStockObject(HOLLOW_BRUSH));
                }
            }
            if (message == WM_DRAWITEM && command == ScatteringSwatch && data) {
                self->DrawScatteringColor(*reinterpret_cast<const DRAWITEMSTRUCT*>(data));
                return TRUE;
            }
            if (message == WM_NOTIFY && data) {
                const auto& header = *reinterpret_cast<const NMHDR*>(data);
                if (header.idFrom == Tabs && header.code == TCN_SELCHANGE) {
                    self->ShowPage(unsigned(TabCtrl_GetCurSel(header.hwndFrom)));
                    return TRUE;
                }
                if (header.idFrom == LayerModelList && header.code == LVN_ITEMCHANGED && !self->loadingLayer_) {
                    const auto& item = *reinterpret_cast<const NMLISTVIEW*>(data);
                    if ((item.uChanged & LVIF_STATE) &&
                        ((item.uOldState ^ item.uNewState) & LVIS_STATEIMAGEMASK)) {
                        self->QueuePreview();
                    }
                    return TRUE;
                }
                if (header.code == NM_CUSTOMDRAW && header.idFrom >= SliderOffset) {
                    const auto result = self->DrawSlider(*reinterpret_cast<const NMCUSTOMDRAW*>(data));
                    SetWindowLongPtrW(window, DWLP_MSGRESULT, result);
                    return TRUE;
                }
            }
            if (message == WM_HSCROLL && data && LOWORD(command) != TB_ENDTRACK) {
                const auto slider = reinterpret_cast<HWND>(data);
                const int id = GetDlgCtrlID(slider) - SliderOffset;
                const auto found = self->numbers_.find(id);
                if (found != self->numbers_.end()) {
                    self->sliderEdit_ = id;
                    self->SetNumber(id, found->second.Value(int(SendMessageW(slider, TBM_GETPOS, 0, 0))));
                    self->sliderEdit_ = 0;
                    if (const auto edit = GetDlgItem(window, id); edit && IsWindowVisible(edit))
                        UpdateWindow(edit);
                    return TRUE;
                }
            }
            if (message == WM_COMMAND) {
                if (HIWORD(command) == EN_CHANGE) {
                    self->NumberEdited(LOWORD(command));
                    if (!self->loadingMaterial_ && !self->loadingLight_ && !self->loadingLayer_) self->QueuePreview();
                }
                switch (LOWORD(command)) {
                case IDOK:
                    self->Finish(true);
                    return TRUE;
                case IDCANCEL: self->Finish(false); return TRUE;
                case ImportEnvironment: self->PickEnvironment(); return TRUE;
                case ClearEnvironment:
                    self->draft.environment = {};
                    self->ShowEnvironment();
                    self->QueuePreview();
                    return TRUE;
                case Reset:
                    self->draft.render = self->defaults_.render;
                    self->draft.environment = self->defaults_.environment;
                    self->draft.accumulationFrames = self->defaults_.accumulationFrames;
                    self->draft.previewDenoiser = SpatialDenoiser;
                    self->draft.layer = self->defaults_.layer;
                    self->LoadRender();
                    self->LoadLayer();
                    self->QueuePreview();
                    return TRUE;
                case LayerBlendMode:
                    if (HIWORD(command) == CBN_SELCHANGE && !self->loadingLayer_) self->QueuePreview();
                    return TRUE;
                case LayerTakeover:
                case LayerEnvironmentBackground:
                    self->UpdateLayerControls();
                    self->QueuePreview();
                    return TRUE;
                case LayerAutoComposite:
                case LayerTransparentBg:
                case LayerSceneDirect:
                case LayerPublishDirect:
                    if (!self->loadingLayer_) self->QueuePreview();
                    return TRUE;
                case LayerSelectAll:
                case LayerInvertSelection: {
                    if (const HWND list = GetDlgItem(window, LayerModelList)) {
                        self->loadingLayer_ = true;
                        const int count = ListView_GetItemCount(list);
                        for (int idx = 0; idx < count; ++idx) {
                            const BOOL cur = ListView_GetCheckState(list, idx);
                            ListView_SetCheckState(list, idx, LOWORD(command) == LayerSelectAll ? TRUE : !cur);
                        }
                        self->loadingLayer_ = false;
                        self->QueuePreview();
                    }
                    return TRUE;
                }
                case PreviewDenoiserChoice:
                    if (HIWORD(command) == CBN_SELCHANGE) self->QueuePreview();
                    return TRUE;
                case Skin: {
                    MaterialSettings skin;
                    if (!self->ReadLighting(skin)) return TRUE;
                    skin.mode = Subsurface;
                    skin.roughness = .48f;
                    skin.ior = 1.4f;
                    skin.scatteringColor = RGB(255, 158, 124);
                    skin.styles = self->ReadMaterialStyles();
                    self->LoadMaterial(skin);
                    self->QueuePreview();
                    return TRUE;
                }
                case ScatteringSwatch:
                case PickScatteringColor:
                    if (HIWORD(command) == BN_CLICKED) self->ChooseScatteringColor();
                    return TRUE;
                case ToonStyle:
                case SphereStyle:
                    if (HIWORD(command) == BN_CLICKED) self->QueuePreview();
                    return TRUE;
                case Mode:
                    if (HIWORD(command) == CBN_SELCHANGE) {
                        self->UpdateMaterialFields();
                        self->QueuePreview();
                    }
                    return TRUE;
                case ModelObject:
                case ModelMaterial:
                    if (HIWORD(command) == CBN_SELCHANGE) self->ChangeMaterialSelection(LOWORD(command));
                    return TRUE;
                case AddLight:
                    if (self->StoreLight()) {
                        self->draft.lights.emplace_back();
                        self->selectedLight_ = self->draft.lights.size() - 1;
                        self->LoadLights();
                        self->QueuePreview();
                    }
                    return TRUE;
                case DeleteLight:
                    if (!self->draft.lights.empty()) {
                        self->draft.lights.erase(self->draft.lights.begin() + self->selectedLight_);
                        self->selectedLight_ = self->draft.lights.empty() ? 0 :
                            std::min(self->selectedLight_, self->draft.lights.size() - 1);
                        self->LoadLights();
                        self->QueuePreview();
                    }
                    return TRUE;
                case LightList:
                    if (HIWORD(command) == LBN_SELCHANGE) {
                        const auto selection = size_t(SendDlgItemMessageW(window, LightList, LB_GETCURSEL, 0, 0));
                        if (selection != self->selectedLight_ && selection < self->draft.lights.size() && self->StoreLight()) {
                            self->selectedLight_ = selection;
                            self->LoadLight();
                        } else {
                            SendDlgItemMessageW(window, LightList, LB_SETCURSEL, self->selectedLight_, 0);
                        }
                    }
                    return TRUE;
                case LightType:
                    if (HIWORD(command) == CBN_SELCHANGE && !self->draft.lights.empty() && self->StoreLight()) {
                        const auto list = GetDlgItem(window, LightList);
                        const auto label = self->LightLabel(self->selectedLight_, self->draft.lights[self->selectedLight_].type);
                        SendMessageW(list, LB_DELETESTRING, self->selectedLight_, 0);
                        SendMessageW(list, LB_INSERTSTRING, self->selectedLight_, LPARAM(label.c_str()));
                        SendMessageW(list, LB_SETCURSEL, self->selectedLight_, 0);
                        self->LoadLight();
                        self->QueuePreview();
                    }
                    return TRUE;
                case LightEnabled:
                    self->QueuePreview();
                    return TRUE;
                case ImportIes: self->PickLightFile(false); return TRUE;
                case ExportController: self->PickLightFile(true); return TRUE;
                case ApplyObjectLighting: self->ApplyLightingToObject(); return TRUE;
                case ExportOneMaterial: self->ExportMaterials(settings_export::MaterialScope::Material); return TRUE;
                case ExportModel: self->ExportMaterials(settings_export::MaterialScope::Model); return TRUE;
                case ExportModels: self->ExportMaterials(settings_export::MaterialScope::Models); return TRUE;
                case ExportOneLight: self->ExportLights(false); return TRUE;
                case ExportAllLights: self->ExportLights(true); return TRUE;
                case UnlinkController:
                    if (!self->draft.lights.empty() && self->StoreLight()) {
                        self->draft.lights[self->selectedLight_].controller.clear();
                        self->LoadLight();
                        self->QueuePreview();
                    }
                    return TRUE;
                }
            }
        } catch (...) {
            if (self) self->Finish(false);
            return TRUE;
        }
        return FALSE;
    }

public:
    ProjectSettings draft;
    SettingsDialog(const ProjectSettings& project, const ProjectSettings& defaults,
                   const std::vector<EditableMaterial>& catalog, bool materialStyleService, void* context,
                   void (*preview)(void*, const ProjectSettings&), bool (*finish)(void*, const ProjectSettings*))
        : defaults_(defaults), catalog_(catalog), materialStyleService_(materialStyleService),
          objects_(GroupMaterials(catalog)), context_(context), preview_(preview), finish_(finish), draft(project) {}
    ~SettingsDialog() { Close(); }

    HWND Window() const { return window_; }

    void ShowDenoiserStatus(const wchar_t* status) const {
        if (window_) SetDlgItemTextW(window_, PreviewDenoiserStatus, status);
    }

    void MaterialCatalogChanged() const {
        if (window_) SetTimer(window_, CatalogTimer, 50, nullptr);
    }

    void Close() {
        if (!window_) return;
        ready_ = false;
        KillTimer(window_, PreviewTimer);
        KillTimer(window_, CatalogTimer);
        DestroyWindow(window_);
    }

    HWND Show(HWND owner, int showCommand = SW_SHOW) {
        struct alignas(DWORD) Template {
            DLGTEMPLATE dialog;
            WORD menu, className, title, pointSize;
            wchar_t font[9];
        } layout{{WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME | DS_CENTER | DS_SETFONT, 0, 0, 0, 0, 386, 313},
                 0, 0, 0, 9, L"Segoe UI"};
        if (!CreateDialogIndirectParamW(GetModuleHandleW(nullptr), &layout.dialog, owner, Procedure, LPARAM(this)))
            return nullptr;
        if (!window_) return nullptr;
        ready_ = true;
        ShowWindow(window_, showCommand);
        return window_;
    }
};
