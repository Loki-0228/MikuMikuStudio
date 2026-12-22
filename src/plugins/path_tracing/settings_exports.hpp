#pragma once

#include <commctrl.h>
#include <commdlg.h>
#include <atomic>
#include <fstream>
#include <iomanip>
#include <stdexcept>
#include "project_settings.hpp"

struct EditableMaterial {
    MaterialKey key;
    std::wstring name;
    uint32_t firstIndex, indexCount;
    bool accessory;
    uint32_t sphereMode;
    bool hasToon;
};

struct MaterialGroup {
    std::wstring label;
    std::vector<EditableMaterial> materials;
    size_t selected = 0;
};

namespace settings_export {

inline void String(std::ostream& out, std::wstring_view text) {
    const auto utf8 = std::filesystem::path(text).u8string();
    constexpr char digits[] = "0123456789abcdef";
    out.put('"');
    for (const unsigned char c : utf8) {
        if (c == '"' || c == '\\') out.put('\\').put(char(c));
        else if (c < 0x20) out << "\\u00" << digits[c >> 4] << digits[c & 15];
        else out.put(char(c));
    }
    out.put('"');
}

template<class Range> void Numbers(std::ostream& out, const Range& values) {
    out << '[';
    bool first = true;
    for (const auto value : values) {
        if (!first) out << ", ";
        first = false;
        out << value;
    }
    out << ']';
}

enum class MaterialScope { Material, Model, Models };

inline void Materials(std::ostream& out, const std::vector<MaterialGroup>& models,
                      const MaterialOverrides& overrides, MaterialScope scope,
                      const std::vector<size_t>& selection) {
    const char* scopeName = scope == MaterialScope::Material ? "material" :
        scope == MaterialScope::Model ? "model" : "models";
    out << "{\n  \"schemaVersion\": 1,\n  \"kind\": \"mms.dxr.materials\",\n  \"scope\": \"" << scopeName
        << "\",\n  \"models\": [";
    bool firstModel = true;
    for (const size_t index : selection) {
        const auto& model = models.at(index);
        const auto& first = model.materials.front();
        const auto modelStart = std::min_element(model.materials.begin(), model.materials.end(),
            [](const auto& a, const auto& b) { return a.firstIndex < b.firstIndex; })->firstIndex;
        out << (firstModel ? "\n" : ",\n") << "    {\n      \"modelPath\": ";
        firstModel = false;
        String(out, std::get<0>(first.key));
        out << ",\n      \"modelSlot\": " << std::get<1>(first.key)
            << ",\n      \"objectKind\": \"" << (first.accessory ? "accessory" : "model") << '"'
            << ",\n      \"materials\": [";
        const size_t begin = scope == MaterialScope::Material ? model.selected : 0;
        const size_t end = scope == MaterialScope::Material ? begin + 1 : model.materials.size();
        for (size_t i = begin; i < end; ++i) {
            const auto& material = model.materials[i];
            out << (i == begin ? "\n" : ",\n") << "        {\n          \"materialIndex\": " << std::get<2>(material.key)
                << ",\n          \"name\": ";
            String(out, material.name);
            out << ",\n          \"firstIndex\": " << material.firstIndex - modelStart
                << ",\n          \"indexCount\": " << material.indexCount;
            const auto found = overrides.find(material.key);
            const uint32_t styles = found == overrides.end() ? 0 : found->second.styles;
            out << ",\n          \"toon\": " << (styles & UseToon ? "true" : "false")
                << ",\n          \"sphereTexture\": " << (styles & UseSphere ? "true" : "false")
                << ",\n          \"sphereMode\": " << material.sphereMode;
            if (found != overrides.end() && found->second.HasLightingOverride()) {
                for (const auto& field : takeoverFields) {
                    out << ",\n          ";
                    String(out, field.key);
                    out << ": " << found->second.*field.field;
                }
            }
            if (found == overrides.end() || found->second.mode == Original) {
                out << ",\n          \"mode\": \"original\"\n        }";
                continue;
            }
            out << ",\n          \"mode\": \"" << (found->second.mode == Subsurface ? "sss" : "pbr")
                << "\",\n          \"parameters\": {";
            bool firstField = true;
            for (const auto& field : materialFields) {
                out << (firstField ? "\n" : ",\n") << "            ";
                firstField = false;
                String(out, field.key);
                out << ": " << found->second.*field.field;
            }
            if (found->second.mode == Subsurface) {
                const auto color = found->second.scatteringColor;
                wchar_t hex[8];
                swprintf_s(hex, L"#%02X%02X%02X", unsigned(GetRValue(color)), unsigned(GetGValue(color)), unsigned(GetBValue(color)));
                out << ",\n            \"scatteringColor\": ";
                String(out, hex);
            }
            out << "\n          }\n        }";
        }
        out << "\n      ]\n    }";
    }
    out << "\n  ]\n}\n";
}

inline void Lights(std::ostream& out, const std::vector<SceneLight>& lights, size_t begin, bool all) {
    constexpr const char* types[] = {"DirectionalLight", "DiskLight", "PointLight", "PointLightIES",
        "RectangleLight", "RimLight", "SphereLight", "SpotLight", "SpotLightIES", "TubeLight"};
    static_assert(std::size(types) == std::size(sceneLightNames));
    out << "{\n  \"schemaVersion\": 1,\n  \"kind\": \"mms.dxr.lights\",\n  \"scope\": \""
        << (all ? "all" : "light") << "\",\n  \"lights\": [";
    const auto end = all ? lights.size() : begin + 1;
    for (size_t i = begin; i < end; ++i) {
        const auto& light = lights.at(i);
        out << (i == begin ? "\n" : ",\n") << "    {\n      \"lightIndex\": " << i
            << ",\n      \"type\": \"" << types[light.type] << "\",\n      \"enabled\": "
            << (light.enabled ? "true" : "false") << ",\n      \"position\": ";
        Numbers(out, light.position);
        out << ",\n      \"rotationDegrees\": ";
        Numbers(out, light.rotation);
        out << ",\n      \"color\": ";
        Numbers(out, light.color);
        out << ",\n      \"intensity\": " << light.intensity << ",\n      \"range\": " << light.range
            << ",\n      \"width\": " << light.width << ",\n      \"height\": " << light.height
            << ",\n      \"innerAngleDegrees\": " << light.innerAngle
            << ",\n      \"outerAngleDegrees\": " << light.outerAngle
            << ",\n      \"rimPower\": " << light.rimPower;
        if (!light.controller.empty()) {
            out << ",\n      \"controllerPmx\": ";
            String(out, light.controller);
        }
        if (light.ies) {
            out << ",\n      \"ies\": {\n        \"sourceName\": ";
            String(out, light.iesName);
            out << ",\n        \"azimuthSamples\": " << iesAzimuths
                << ",\n        \"elevationSamples\": " << iesElevations
                << ",\n        \"normalizedCandela\": [";
            for (unsigned x = 0; x < iesAzimuths; ++x) {
                out << (x ? ",\n          " : "\n          ");
                const auto first = light.ies->begin() + x * iesElevations;
                struct Row { IesSamples::const_iterator a, b; auto begin() const { return a; } auto end() const { return b; } };
                Numbers(out, Row{first, first + iesElevations});
            }
            out << "\n        ]\n      }";
        }
        out << "\n    }";
    }
    out << "\n  ]\n}\n";
}

template<class Write> void Save(HWND owner, const wchar_t* title, const wchar_t* name, Write write) {
    wchar_t path[32768]{};
    wcscpy_s(path, name);
    OPENFILENAMEW picker{sizeof(picker)};
    picker.hwndOwner = owner;
    picker.lpstrFile = path;
    picker.nMaxFile = ARRAYSIZE(path);
    picker.lpstrTitle = title;
    picker.lpstrFilter = L"JSON 文件 (*.json)\0*.json\0";
    picker.lpstrDefExt = L"json";
    picker.Flags = OFN_EXPLORER | OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetSaveFileNameW(&picker)) {
        if (CommDlgExtendedError()) MessageBoxW(owner, L"无法打开导出文件选择窗口。", title, MB_OK | MB_ICONWARNING);
        return;
    }

    try {
        const std::filesystem::path destination(path);
        static std::atomic<uint64_t> next{0};
        struct TempFile {
            std::filesystem::path path;
            bool created = false;
            ~TempFile() { if (created) DeleteFileW(path.c_str()); }
        } temporary{destination.parent_path() / (L".mms-dxr-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
            std::to_wstring(GetTickCount64()) + L"-" + std::to_wstring(++next) + L".tmp")};
        const auto handle = CreateFileW(temporary.path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                        FILE_ATTRIBUTE_NORMAL, nullptr);
        if (handle == INVALID_HANDLE_VALUE) throw std::runtime_error("export temporary file");
        temporary.created = true;
        CloseHandle(handle);
        std::ofstream output(temporary.path, std::ios::binary | std::ios::trunc);
        output.exceptions(std::ios::badbit | std::ios::failbit);
        output.imbue(std::locale::classic());
        output << std::setprecision(std::numeric_limits<float>::max_digits10);
        write(output);
        output.close();
        if (!MoveFileExW(temporary.path.c_str(), destination.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            throw std::runtime_error("publish export");
        temporary.created = false;
    } catch (...) {
        MessageBoxW(owner, L"无法写入导出文件。请检查输出路径和文件权限。", title, MB_OK | MB_ICONWARNING);
    }
}

struct ModelSelectionResult {
    enum Change { Keep, Enable, Disable };
    std::vector<size_t> models;
    Change toon = Keep, sphere = Keep;
    bool apply = false;
};

class ModelSelection {
    enum { List = 100, CheckAll, CheckNone, Toon, Sphere, Apply, CheckCurrent };
    const std::vector<MaterialGroup>& models_;
    const size_t current_;
    ModelSelectionResult result_;
    HWND list_ = nullptr;
    bool updating_ = false;

    static HWND Add(HWND window, const wchar_t* type, const wchar_t* title, DWORD style,
                    int id, int x, int y, int width, int height) {
        RECT rect{x, y, x + width, y + height};
        MapDialogRect(window, &rect);
        const auto control = CreateWindowExW(0, type, title, style | WS_CHILD | WS_VISIBLE,
            rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top, window,
            reinterpret_cast<HMENU>(INT_PTR(id)), GetModuleHandleW(nullptr), nullptr);
        if (!control) throw std::runtime_error("export selection control");
        SendMessageW(control, WM_SETFONT, SendMessageW(window, WM_GETFONT, 0, 0), FALSE);
        return control;
    }

    void SetAll(HWND window, bool checked) {
        updating_ = true;
        for (int i = 0; i < ListView_GetItemCount(list_); ++i) ListView_SetCheckState(list_, i, checked);
        updating_ = false;
        UpdateActions(window);
    }

    void UpdateActions(HWND window) const {
        bool any = false;
        for (int i = 0; i < ListView_GetItemCount(list_) && !any; ++i) any = ListView_GetCheckState(list_, i);
        EnableWindow(GetDlgItem(window, IDOK), any);
        const bool changed = SendDlgItemMessageW(window, Toon, CB_GETCURSEL, 0, 0) > 0 ||
                             SendDlgItemMessageW(window, Sphere, CB_GETCURSEL, 0, 0) > 0;
        EnableWindow(GetDlgItem(window, Apply), any && changed);
    }

    void Initialize(HWND window) {
        SetWindowTextW(window, L"模型材质批量设置与导出");
        list_ = Add(window, WC_LISTVIEWW, L"", LVS_REPORT | LVS_NOCOLUMNHEADER | LVS_SHOWSELALWAYS |
                    WS_TABSTOP | WS_BORDER, List, 8, 8, 306, 142);
        ListView_SetExtendedListViewStyle(list_, LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT);
        RECT client{};
        GetClientRect(list_, &client);
        LVCOLUMNW column{};
        column.mask = LVCF_WIDTH;
        column.cx = client.right - GetSystemMetrics(SM_CXVSCROLL);
        SendMessageW(list_, LVM_INSERTCOLUMNW, 0, LPARAM(&column));
        for (int i = 0; i < int(models_.size()); ++i) {
            LVITEMW item{};
            item.mask = LVIF_TEXT;
            item.iItem = i;
            item.pszText = const_cast<wchar_t*>(models_[i].label.c_str());
            if (SendMessageW(list_, LVM_INSERTITEMW, 0, LPARAM(&item)) < 0)
                throw std::runtime_error("export selection row");
        }
        ListView_SetItemState(list_, 0, LVIS_FOCUSED | LVIS_SELECTED, LVIS_FOCUSED | LVIS_SELECTED);
        Add(window, L"BUTTON", L"全选", WS_TABSTOP, CheckAll, 8, 158, 55, 17);
        Add(window, L"BUTTON", L"全不选", WS_TABSTOP, CheckNone, 69, 158, 55, 17);
        EnableWindow(Add(window, L"BUTTON", L"仅选当前", WS_TABSTOP, CheckCurrent, 130, 158, 64, 17), current_ < models_.size());
        Add(window, L"BUTTON", L"取消", WS_TABSTOP, IDCANCEL, 260, 158, 54, 17);
        Add(window, L"STATIC", L"Toon", 0, -1, 8, 187, 58, 12);
        Add(window, L"STATIC", L"球面贴图 / 副 Tex", 0, -1, 115, 187, 95, 12);
        for (const int id : {Toon, Sphere}) {
            const auto combo = Add(window, WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_TABSTOP,
                id, id == Toon ? 8 : 115, 202, 95, 70);
            for (const auto* label : {L"保持原设置", L"启用", L"关闭"})
                SendMessageW(combo, CB_ADDSTRING, 0, LPARAM(label));
            SendMessageW(combo, CB_SETCURSEL, 0, 0);
        }
        Add(window, L"BUTTON", L"应用设置", WS_TABSTOP, Apply, 247, 199, 67, 17);
        Add(window, L"STATIC", L"设置应用到勾选模型的子材质", 0, -1, 8, 226, 200, 12);
        Add(window, L"BUTTON", L"导出勾选模型…", BS_DEFPUSHBUTTON | WS_TABSTOP, IDOK, 216, 222, 98, 17);
        SetAll(window, true);
    }

    static INT_PTR CALLBACK Procedure(HWND window, UINT message, WPARAM command, LPARAM data) noexcept {
        auto* self = reinterpret_cast<ModelSelection*>(GetWindowLongPtrW(window, DWLP_USER));
        try {
            if (message == WM_INITDIALOG) {
                self = reinterpret_cast<ModelSelection*>(data);
                SetWindowLongPtrW(window, DWLP_USER, LONG_PTR(self));
                self->Initialize(window);
                return TRUE;
            }
            if (!self) return FALSE;
            if (message == WM_NOTIFY && data && !self->updating_) {
                const auto* header = reinterpret_cast<const NMHDR*>(data);
                if (header->idFrom == List && header->code == LVN_ITEMCHANGED) {
                    const auto* change = reinterpret_cast<const NMLISTVIEW*>(data);
                    if ((change->uChanged & LVIF_STATE) && ((change->uOldState ^ change->uNewState) & LVIS_STATEIMAGEMASK)) {
                        self->UpdateActions(window);
                    }
                }
                return FALSE;
            }
            if (message == WM_CLOSE) { EndDialog(window, IDCANCEL); return TRUE; }
            if (message == WM_COMMAND) {
                switch (LOWORD(command)) {
                case Toon:
                case Sphere:
                    if (HIWORD(command) == CBN_SELCHANGE) self->UpdateActions(window);
                    return TRUE;
                case Apply:
                case IDOK:
                    if (!IsWindowEnabled(GetDlgItem(window, LOWORD(command)))) return TRUE;
                    for (int i = 0; i < ListView_GetItemCount(self->list_); ++i)
                        if (ListView_GetCheckState(self->list_, i)) self->result_.models.push_back(size_t(i));
                    self->result_.apply = LOWORD(command) == Apply;
                    self->result_.toon = static_cast<ModelSelectionResult::Change>(SendDlgItemMessageW(window, Toon, CB_GETCURSEL, 0, 0));
                    self->result_.sphere = static_cast<ModelSelectionResult::Change>(SendDlgItemMessageW(window, Sphere, CB_GETCURSEL, 0, 0));
                    if (!self->result_.models.empty()) EndDialog(window, IDOK);
                    return TRUE;
                case IDCANCEL: EndDialog(window, IDCANCEL); return TRUE;
                case CheckAll: self->SetAll(window, true); return TRUE;
                case CheckNone: self->SetAll(window, false); return TRUE;
                case CheckCurrent:
                    if (self->current_ < self->models_.size()) {
                        self->SetAll(window, false);
                        const auto row = static_cast<int>(self->current_);
                        ListView_SetCheckState(self->list_, row, TRUE);
                        ListView_EnsureVisible(self->list_, row, FALSE);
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
    ModelSelection(const std::vector<MaterialGroup>& models, size_t current)
        : models_(models), current_(current) {}

    ModelSelectionResult Show(HWND owner) {
        struct CommonControls {
            HMODULE module = LoadLibraryExW(L"comctl32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
            ~CommonControls() { if (module) FreeLibrary(module); }
        } library;
        using InitializeControls = BOOL (WINAPI*)(const INITCOMMONCONTROLSEX*);
        const auto initializeControls = library.module ? reinterpret_cast<InitializeControls>(
            GetProcAddress(library.module, "InitCommonControlsEx")) : nullptr;
        const INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_LISTVIEW_CLASSES};
        if (!initializeControls || !initializeControls(&controls)) {
            MessageBoxW(owner, L"无法打开模型选择窗口。", L"导出材质", MB_OK | MB_ICONWARNING);
            return {};
        }
        struct alignas(DWORD) Template {
            DLGTEMPLATE dialog;
            WORD menu, className, title, pointSize;
            wchar_t font[9];
        } layout{{WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME | DS_CENTER | DS_SETFONT, 0, 0, 0, 0, 322, 247},
                 0, 0, 0, 9, L"Segoe UI"};
        const auto result = DialogBoxIndirectParamW(GetModuleHandleW(nullptr), &layout.dialog, owner, Procedure, LPARAM(this));
        if (result == -1) MessageBoxW(owner, L"无法打开模型选择窗口。", L"导出材质", MB_OK | MB_ICONWARNING);
        if (result != IDOK) return {};
        return std::move(result_);
    }
};

} // namespace settings_export
