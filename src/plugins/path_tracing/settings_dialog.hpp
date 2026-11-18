#pragma once

#include <mms/dx12_viewport.h>
#include <commctrl.h>
#include <charconv>
#include <iterator>
#include <stdexcept>
#include <type_traits>
#include "project_settings.hpp"

struct EditableMaterial {
    MaterialKey key;
    std::wstring label;
};

inline void UpdateMaterialCatalog(std::vector<EditableMaterial>& catalog,
                                  const MmsDx12ViewportMaterialIdentityV1* identities, uint32_t count) {
    if (!identities) { catalog.clear(); return; }
    if (catalog.size() == count) {
        uint32_t i = 0;
        for (; i < count; ++i) {
            const auto& identity = identities[i];
            const auto& [path, slot, index] = catalog[i].key;
            if (!identity.modelPath || path != identity.modelPath || slot != identity.modelSlot ||
                index != identity.materialIndex) break;
        }
        if (i == count) return;
    }
    catalog.clear();
    catalog.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        const auto& identity = identities[i];
        if (!identity.modelPath || !*identity.modelPath) continue;
        auto file = std::filesystem::path(identity.modelPath).filename().wstring();
        auto label = file + L" [" + std::to_wstring(identity.modelSlot + 1) + L"]  /  #" +
                     std::to_wstring(identity.materialIndex + 1);
        if (identity.materialName && *identity.materialName) label += L"  " + std::wstring(identity.materialName);
        catalog.push_back({{identity.modelPath, identity.modelSlot, identity.materialIndex}, std::move(label)});
    }
}

class SettingsDialog {
    enum { Tabs = 100, ModelMaterial, Mode, Reset, Skin, Light = 200, Quality = 220, Accumulation = 230, Material = 240,
           SliderOffset = 1000 };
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
    const std::vector<EditableMaterial> catalog_;
    HWND window_ = nullptr;
    size_t selected_ = 0;
    std::vector<HWND> pages_[2];
    std::map<int, NumberControl> numbers_;
    int sliderEdit_ = 0;

    HWND Add(const wchar_t* type, const wchar_t* text, DWORD style, int id,
             int x, int y, int width, int height, int page = -1) {
        RECT rect{x, y, x + width, y + height};
        MapDialogRect(window_, &rect);
        const DWORD extended = std::wcscmp(type, L"EDIT") == 0 ? WS_EX_CLIENTEDGE : 0;
        HWND control = CreateWindowExW(extended, type, text, WS_CHILD | WS_VISIBLE | style,
            rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top, window_,
            reinterpret_cast<HMENU>(INT_PTR(id)), GetModuleHandleW(nullptr), nullptr);
        if (!control) throw std::runtime_error("Settings control creation failed");
        SendMessageW(control, WM_SETFONT, SendMessageW(window_, WM_GETFONT, 0, 0), FALSE);
        if (page >= 0) pages_[page].push_back(control);
        return control;
    }

    template<class T> void AddNumber(const wchar_t* label, int id, int page, int x, int y, T min, T max) {
        Add(L"STATIC", label, 0, -1, x, y, 167, 11, page);
        HWND slider = Add(TRACKBAR_CLASSW, L"", TBS_NOTICKS | WS_TABSTOP, SliderOffset + id,
                          x, y + 11, 121, 14, page);
        const NumberControl number{slider, float(min), float(max), std::is_integral_v<T>};
        numbers_.emplace(id, number);
        SendMessageW(slider, TBM_SETRANGEMAX, FALSE, number.Ticks());
        SendMessageW(slider, TBM_SETLINESIZE, 0, number.integer ? 1 : 10);
        Add(L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP, id, x + 125, y + 11, 42, 14, page);
    }

    void ShowPage(unsigned index) {
        for (unsigned page = 0; page < 2; ++page)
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

    template<class T> bool ReadNumber(int id, T min, T max, T& result) {
        if (ParseNumber(id, min, max, result)) return true;
        wchar_t error[96];
        swprintf_s(error, L"请输入 %g 到 %g 之间的%ls。", double(min), double(max),
                   std::is_integral_v<T> ? L"整数" : L"数值");
        auto tab = GetDlgItem(window_, Tabs);
        const unsigned page = id >= Material ? 1 : 0;
        TabCtrl_SetCurSel(tab, page);
        ShowPage(page);
        MessageBoxW(window_, error, L"检查输入", MB_OK | MB_ICONWARNING);
        SetFocus(GetDlgItem(window_, id));
        SendDlgItemMessageW(window_, id, EM_SETSEL, 0, -1);
        return false;
    }

    void LoadRender() {
        int id = Light;
        for (const auto& field : lightFields) SetNumber(id++, draft.render.lighting.*field.field);
        id = Quality;
        for (const auto& field : qualityFields) SetNumber(id++, float(draft.render.*field.field));
        SetNumber(Accumulation, float(draft.accumulationFrames));
    }

    bool StoreRender() {
        int id = Light;
        for (const auto& field : lightFields)
            if (!ReadNumber(id++, field.min, field.max, draft.render.lighting.*field.field)) return false;
        id = Quality;
        for (const auto& field : qualityFields)
            if (!ReadNumber(id++, field.min, field.max, draft.render.*field.field)) return false;
        return ReadNumber(Accumulation, 1u, AccumulationLimit(draft.render.samplesPerPixel), draft.accumulationFrames);
    }

    void UpdateMaterialFields() {
        const LRESULT mode = SendDlgItemMessageW(window_, Mode, CB_GETCURSEL, 0, 0);
        for (int i = 0; i < int(std::size(materialFields)); ++i) {
            const bool enabled = !catalog_.empty() && mode > 0 && (i < 8 || mode == Subsurface);
            EnableWindow(GetDlgItem(window_, Material + i), enabled);
            EnableWindow(numbers_.at(Material + i).slider, enabled);
        }
    }

    void LoadMaterial(const MaterialSettings& value) {
        int id = Material;
        for (const auto& field : materialFields) SetNumber(id++, value.*field.field);
        SendDlgItemMessageW(window_, Mode, CB_SETCURSEL, value.mode, 0);
        UpdateMaterialFields();
    }

    bool StoreMaterial() {
        if (catalog_.empty()) return true;
        MaterialSettings value;
        value.mode = uint32_t(SendDlgItemMessageW(window_, Mode, CB_GETCURSEL, 0, 0));
        const auto& key = catalog_[selected_].key;
        if (value.mode == Original) { draft.materials.erase(key); return true; }
        int id = Material;
        for (const auto& field : materialFields) {
            if (id < Material + 8 || value.mode == Subsurface)
                if (!ReadNumber(id, field.min, field.max, value.*field.field)) return false;
            ++id;
        }
        if (draft.materials.size() >= maxMaterials && draft.materials.find(key) == draft.materials.end()) {
            MessageBoxW(window_, L"工程材质覆盖数量已达上限。", L"路径追踪设置", MB_OK | MB_ICONWARNING);
            return false;
        }
        draft.materials.insert_or_assign(key, value);
        return true;
    }

    void Initialize() {
        const HWND tabs = Add(WC_TABCONTROLW, L"", WS_TABSTOP, Tabs, 8, 8, 370, 253);
        for (const auto* label : {L"渲染", L"材质"}) {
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

        Add(L"STATIC", L"材质", 0, -1, 21, 43, 42, 12, 1);
        auto selector = Add(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, ModelMaterial, 66, 40, 299, 125, 1);
        for (const auto& item : catalog_) SendMessageW(selector, CB_ADDSTRING, 0, LPARAM(item.label.c_str()));
        if (catalog_.empty()) {
            SendMessageW(selector, CB_ADDSTRING, 0, LPARAM(L"先启用 DXR 预览并加载模型"));
            EnableWindow(selector, FALSE);
        }
        SendMessageW(selector, CB_SETCURSEL, 0, 0);
        Add(L"STATIC", L"类型", 0, -1, 21, 61, 42, 12, 1);
        auto mode = Add(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_TABSTOP, Mode, 66, 58, 145, 80, 1);
        for (auto label : {L"原材质", L"PBR", L"SSS 次表面散射"}) SendMessageW(mode, CB_ADDSTRING, 0, LPARAM(label));
        auto skin = Add(L"BUTTON", L"皮肤预设", WS_TABSTOP, Skin, 285, 57, 80, 16, 1);
        EnableWindow(mode, !catalog_.empty());
        EnableWindow(skin, !catalog_.empty());
        constexpr int materialOrder[] = {0, 1, 2, 6, 7, 3, 4, 5, 8, 9};
        for (int i = 0; i < int(std::size(materialOrder)); ++i) {
            const int index = materialOrder[i];
            const auto& field = materialFields[index];
            AddNumber(field.label, Material + index, 1, i < 5 ? 21 : 198, 82 + (i % 5) * 26, field.min, field.max);
        }

        Add(L"STATIC", L"按确定应用，随 PMM 工程保存", 0, -1, 8, 269, 180, 15);
        Add(L"BUTTON", L"确定", BS_DEFPUSHBUTTON | WS_TABSTOP, IDOK, 269, 267, 51, 17);
        Add(L"BUTTON", L"取消", WS_TABSTOP, IDCANCEL, 327, 267, 51, 17);
        LoadRender();
        LoadSelectedMaterial();
        ShowPage(0);
    }

    void LoadSelectedMaterial() {
        const auto found = catalog_.empty() ? draft.materials.end() : draft.materials.find(catalog_[selected_].key);
        LoadMaterial(found == draft.materials.end() ? MaterialSettings{} : found->second);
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
            if (message == WM_CTLCOLORSTATIC && GetDlgCtrlID(reinterpret_cast<HWND>(data)) == -1) {
                SetBkMode(reinterpret_cast<HDC>(command), TRANSPARENT);
                return INT_PTR(GetStockObject(HOLLOW_BRUSH));
            }
            if (message == WM_NOTIFY && data && reinterpret_cast<NMHDR*>(data)->idFrom == Tabs &&
                reinterpret_cast<NMHDR*>(data)->code == TCN_SELCHANGE) {
                self->ShowPage(unsigned(TabCtrl_GetCurSel(GetDlgItem(window, Tabs))));
                return TRUE;
            }
            if (message == WM_HSCROLL && data && LOWORD(command) != TB_ENDTRACK) {
                const auto slider = reinterpret_cast<HWND>(data);
                const int id = GetDlgCtrlID(slider) - SliderOffset;
                const auto found = self->numbers_.find(id);
                if (found != self->numbers_.end()) {
                    self->sliderEdit_ = id;
                    self->SetNumber(id, found->second.Value(int(SendMessageW(slider, TBM_GETPOS, 0, 0))));
                    self->sliderEdit_ = 0;
                    return TRUE;
                }
            }
            if (message == WM_COMMAND) {
                if (HIWORD(command) == EN_CHANGE) self->NumberEdited(LOWORD(command));
                switch (LOWORD(command)) {
                case IDOK:
                    if (self->StoreRender() && self->StoreMaterial()) EndDialog(window, IDOK);
                    return TRUE;
                case IDCANCEL: EndDialog(window, IDCANCEL); return TRUE;
                case Reset:
                    self->draft.render = self->defaults_.render;
                    self->draft.accumulationFrames = self->defaults_.accumulationFrames;
                    self->LoadRender();
                    return TRUE;
                case Skin: {
                    MaterialSettings skin;
                    skin.mode = Subsurface;
                    skin.roughness = .48f;
                    skin.ior = 1.4f;
                    self->LoadMaterial(skin);
                    return TRUE;
                }
                case Mode:
                    if (HIWORD(command) == CBN_SELCHANGE) self->UpdateMaterialFields();
                    return TRUE;
                case ModelMaterial:
                    if (HIWORD(command) == CBN_SELCHANGE) {
                        const auto selection = SendDlgItemMessageW(window, ModelMaterial, CB_GETCURSEL, 0, 0);
                        if (selection >= 0 && size_t(selection) < self->catalog_.size() && self->StoreMaterial()) {
                            self->selected_ = size_t(selection);
                            self->LoadSelectedMaterial();
                        } else SendDlgItemMessageW(window, ModelMaterial, CB_SETCURSEL, self->selected_, 0);
                    }
                    return TRUE;
                }
            }
        } catch (...) {
            EndDialog(window, -1);
            return TRUE;
        }
        return FALSE;
    }

public:
    ProjectSettings draft;
    SettingsDialog(const ProjectSettings& project, const ProjectSettings& defaults,
                   const std::vector<EditableMaterial>& catalog)
        : defaults_(defaults), catalog_(catalog), draft(project) {}

    INT_PTR Show(HWND owner) {
        struct alignas(DWORD) Template {
            DLGTEMPLATE dialog;
            WORD menu, className, title, pointSize;
            wchar_t font[9];
        } layout{{WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME | DS_CENTER | DS_SETFONT, 0, 0, 0, 0, 386, 291},
                 0, 0, 0, 9, L"Segoe UI"};
        return DialogBoxIndirectParamW(GetModuleHandleW(nullptr), &layout.dialog, owner, Procedure, LPARAM(this));
    }
};
