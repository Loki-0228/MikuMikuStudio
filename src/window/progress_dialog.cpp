#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <CommCtrl.h>

#include "mikumikustudio/progress_dialog.hpp"
#include "mikumikustudio/system_settings.hpp"
#include "../plugins/json.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <map>
#include <mutex>
#include <string>

namespace mikumikustudio::progress_dialog {
namespace {

constexpr wchar_t kClassName[] = L"MmsRealProgressPopup";
constexpr int kCtrlStage = 1001;
constexpr int kCtrlBar = 1002;
constexpr int kCtrlPercent = 1003;
constexpr int kCtrlItem = 1004;
constexpr int kCtrlTopmost = 1005;
constexpr int kCtrlSubStage = 1006;
constexpr int kCtrlSubBar = 1007;
constexpr int kCtrlSubPercent = 1008;
constexpr ULONGLONG kMinRepaintMs = 16;

std::recursive_mutex& Mutex() noexcept {
    static auto* m = new std::recursive_mutex();
    return *m;
}

struct Entry {
    uint64_t owner = 0;
    uint64_t handle = 0;
    float progress = 0.0f;
    float subProgress = 0.0f;
    float extraComputePct = -1.0f;  // >= 0 when RENDER_COMPUTE auto-allocates 100 + 10/100
    uint64_t current = 0;
    uint64_t total = 0;
    bool topmost = false;
    bool showWindow = true;
    bool dualBar = false;
    bool dragging = false;
    bool classRegistered = false;
    std::wstring title;
    std::wstring stage;
    std::wstring subStage;
    std::wstring item;
    HWND hwnd = nullptr;
    HWND stageCtrl = nullptr;
    HWND barCtrl = nullptr;
    HWND subStageCtrl = nullptr;
    HWND subBarCtrl = nullptr;
    HWND subPercentCtrl = nullptr;
    HWND percentCtrl = nullptr;
    HWND itemCtrl = nullptr;
    HWND topmostCtrl = nullptr;
    HFONT font = nullptr;
    ULONGLONG lastPaintTick = 0;
};

std::map<uint64_t, Entry>& Entries() noexcept {
    static auto* map = new std::map<uint64_t, Entry>();
    return *map;
}

uint64_t& NextHandle() noexcept {
    static uint64_t next = 1;
    return next;
}

int& UiLanguage() noexcept {
    static int lang = 2;  // 0=JA, 1=EN, 2=ZH
    return lang;
}

HWND& OwnerWindowSlot() noexcept {
    static HWND owner = nullptr;
    return owner;
}

bool LoadTopmostPref(bool fallback = false) noexcept {
    try {
        std::string bytes;
        if (system_settings::ReadSection("progress", bytes) != system_settings::Result::Ok) return fallback;
        const auto section = plugins::Json::Parse(bytes);
        const auto field = section.object.find("topmost");
        if (field == section.object.end() || field->second.kind != plugins::Json::Boolean) return fallback;
        return field->second.text == "true";
    } catch (...) {
        return fallback;
    }
}

void SaveTopmostPref(bool enabled) noexcept {
    try {
        (void)system_settings::WriteSection("progress", std::string("{\"topmost\":") + (enabled ? "true" : "false") + "}");
    } catch (...) {}
}

const wchar_t* TopmostLabel() noexcept {
    switch (UiLanguage()) {
        case 0: return L"常に手前に表示（他のウィンドウより前面）";
        case 1: return L"Always on top (float above other windows)";
        default: return L"置顶悬浮（显示在所有窗口上方）";
    }
}

std::wstring FromUtf8(const char* text) {
    if (!text || !text[0]) return {};
    const int needed = MultiByteToWideChar(CP_UTF8, 0, text, -1, nullptr, 0);
    if (needed <= 1) return {};
    std::wstring out(static_cast<size_t>(needed - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text, -1, out.data(), needed);
    return out;
}

std::string ToUtf8(const wchar_t* text) {
    if (!text || !text[0]) return {};
    const int needed = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    if (needed <= 1) return {};
    std::string out(static_cast<size_t>(needed - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text, -1, out.data(), needed, nullptr, nullptr);
    return out;
}

void ApplyTopmostWindow(HWND hwnd, bool topmost) noexcept {
    if (!hwnd || !IsWindow(hwnd)) return;
    SetWindowPos(hwnd, topmost ? HWND_TOPMOST : HWND_NOTOPMOST,
                 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

void RefreshWindowControls(Entry& e) noexcept {
    if (!e.hwnd || !IsWindow(e.hwnd)) return;
    if (e.stageCtrl) SetWindowTextW(e.stageCtrl, e.stage.c_str());
    if (e.itemCtrl) SetWindowTextW(e.itemCtrl, e.item.c_str());
    if (e.barCtrl) {
        const int pos = std::clamp(static_cast<int>(std::lround(e.progress * 1000.0f)), 0, 1000);
        SendMessageW(e.barCtrl, PBM_SETPOS, static_cast<WPARAM>(pos), 0);
    }
    if (e.subStageCtrl) SetWindowTextW(e.subStageCtrl, e.subStage.c_str());
    if (e.subBarCtrl) {
        const int subPos = std::clamp(static_cast<int>(std::lround(e.subProgress * 1000.0f)), 0, 1000);
        SendMessageW(e.subBarCtrl, PBM_SETPOS, static_cast<WPARAM>(subPos), 0);
    }
    if (e.subPercentCtrl) {
        wchar_t sbuf[64]{};
        const float spct = std::clamp(e.subProgress * 100.0f, 0.0f, 100.0f);
        std::swprintf(sbuf, sizeof(sbuf) / sizeof(sbuf[0]), L"%.1f%%", spct);
        SetWindowTextW(e.subPercentCtrl, sbuf);
    }
    if (e.percentCtrl) {
        wchar_t buf[160]{};
        const float pct = std::clamp(e.progress * 100.0f, 0.0f, 100.0f);
        if (e.extraComputePct >= 0.0f) {
            std::swprintf(buf, sizeof(buf) / sizeof(buf[0]), L"100.0%% + %.1f%% / 10.0%%",
                          std::clamp(e.extraComputePct, 0.0f, 10.0f));
        } else if (e.total > 0) {
            std::swprintf(buf, sizeof(buf) / sizeof(buf[0]), L"%.1f%%", pct);
        } else {
            std::swprintf(buf, sizeof(buf) / sizeof(buf[0]), L"%.1f%%", pct);
        }
        SetWindowTextW(e.percentCtrl, buf);
    }
    if (e.topmostCtrl) {
        SendMessageW(e.topmostCtrl, BM_SETCHECK, e.topmost ? BST_CHECKED : BST_UNCHECKED, 0);
    }
    InvalidateRect(e.hwnd, nullptr, FALSE);
    if (!e.dragging) {
        UpdateWindow(e.hwnd);
        MSG msg{};
        int budget = 16;
        while (budget-- > 0 && PeekMessageW(&msg, e.hwnd, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
}

LRESULT CALLBACK ProgressWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    try {
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
            return DefWindowProcW(hwnd, msg, wp, lp);
        }
        const auto handle = static_cast<uint64_t>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (msg == WM_ENTERSIZEMOVE || msg == WM_EXITSIZEMOVE) {
            std::lock_guard<std::recursive_mutex> lock(Mutex());
            auto it = Entries().find(handle);
            if (it != Entries().end()) it->second.dragging = (msg == WM_ENTERSIZEMOVE);
            return 0;
        }
        if (msg == WM_COMMAND && LOWORD(wp) == kCtrlTopmost && HIWORD(wp) == BN_CLICKED) {
            const bool checked = SendMessageW(reinterpret_cast<HWND>(lp), BM_GETCHECK, 0, 0) == BST_CHECKED;
            {
                std::lock_guard<std::recursive_mutex> lock(Mutex());
                auto it = Entries().find(handle);
                if (it != Entries().end()) it->second.topmost = checked;
            }
            SaveTopmostPref(checked);
            ApplyTopmostWindow(hwnd, checked);
            return 0;
        }
        if (msg == WM_CLOSE) {
            // Allow user to hide/minimize instead of terminating the running host task.
            ShowWindow(hwnd, SW_MINIMIZE);
            return 0;
        }
    } catch (...) {
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

bool EnsureWindowClass() noexcept {
    static bool registered = false;
    if (registered) return true;
    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_PROGRESS_CLASS};
    InitCommonControlsEx(&icc);
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = ProgressWndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_ARROW));
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.lpszClassName = kClassName;
    if (RegisterClassExW(&wc) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) {
        registered = true;
        return true;
    }
    return false;
}

void CreatePopupWindow(Entry& e) noexcept {
    if (!e.showWindow || !EnsureWindowClass()) return;
    const DWORD exStyle = e.topmost ? WS_EX_TOPMOST : 0;
    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    const int width = 460;
    const int height = e.dualBar ? 216 : 168;
    const int sx = GetSystemMetrics(SM_CXSCREEN);
    const int sy = GetSystemMetrics(SM_CYSCREEN);
    const int x = std::max(0, (sx - width) / 2);
    const int y = std::max(0, (sy - height) / 2);
    HWND owner = OwnerWindowSlot();
    if (owner && !IsWindow(owner)) owner = nullptr;
    e.hwnd = CreateWindowExW(exStyle, kClassName, e.title.empty() ? L"MikuMikuStudio" : e.title.c_str(),
                             style, x, y, width, height, owner, nullptr,
                             GetModuleHandleW(nullptr), reinterpret_cast<LPVOID>(e.handle));
    if (!e.hwnd) return;
    e.font = CreateFontW(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                         DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                         CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    auto applyFont = [&](HWND c) {
        if (c && e.font) SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(e.font), TRUE);
    };
    const HINSTANCE inst = GetModuleHandleW(nullptr);
    const int barW = 340;
    const int pctX = 16 + barW + 8;
    const int pctW = 64;
    e.stageCtrl = CreateWindowExW(0, L"STATIC", e.stage.c_str(),
                                  WS_CHILD | WS_VISIBLE | SS_LEFT | SS_ENDELLIPSIS | SS_NOPREFIX,
                                  16, 12, 412, 20, e.hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kCtrlStage)), inst, nullptr);
    e.barCtrl = CreateWindowExW(0, PROGRESS_CLASSW, L"",
                                WS_CHILD | WS_VISIBLE | PBS_SMOOTH,
                                16, 36, barW, 20, e.hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kCtrlBar)), inst, nullptr);
    if (e.barCtrl) SendMessageW(e.barCtrl, PBM_SETRANGE32, 0, 1000);
    e.percentCtrl = CreateWindowExW(0, L"STATIC", L"0.0%",
                                    WS_CHILD | WS_VISIBLE | SS_RIGHT | SS_CENTERIMAGE | SS_NOPREFIX,
                                    pctX, 36, pctW, 20, e.hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kCtrlPercent)), inst, nullptr);
    int yNext = 62;
    if (e.dualBar) {
        e.subStageCtrl = CreateWindowExW(0, L"STATIC", e.subStage.c_str(),
                                         WS_CHILD | WS_VISIBLE | SS_LEFT | SS_ENDELLIPSIS | SS_NOPREFIX,
                                         16, 64, 412, 18, e.hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kCtrlSubStage)), inst, nullptr);
        e.subBarCtrl = CreateWindowExW(0, PROGRESS_CLASSW, L"",
                                       WS_CHILD | WS_VISIBLE | PBS_SMOOTH,
                                       16, 84, barW, 18, e.hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kCtrlSubBar)), inst, nullptr);
        if (e.subBarCtrl) SendMessageW(e.subBarCtrl, PBM_SETRANGE32, 0, 1000);
        e.subPercentCtrl = CreateWindowExW(0, L"STATIC", L"0.0%",
                                           WS_CHILD | WS_VISIBLE | SS_RIGHT | SS_CENTERIMAGE | SS_NOPREFIX,
                                           pctX, 84, pctW, 18, e.hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kCtrlSubPercent)), inst, nullptr);
        applyFont(e.subStageCtrl);
        applyFont(e.subPercentCtrl);
        yNext = 108;
    }
    e.itemCtrl = CreateWindowExW(0, L"STATIC", e.item.c_str(),
                                 WS_CHILD | WS_VISIBLE | SS_LEFT | SS_PATHELLIPSIS | SS_NOPREFIX,
                                 16, yNext, 412, 18, e.hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kCtrlItem)), inst, nullptr);
    e.topmostCtrl = CreateWindowExW(0, L"BUTTON", TopmostLabel(),
                                    WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                                    16, yNext + 24, 412, 22, e.hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kCtrlTopmost)), inst, nullptr);
    applyFont(e.stageCtrl);
    applyFont(e.percentCtrl);
    applyFont(e.itemCtrl);
    applyFont(e.topmostCtrl);
    ShowWindow(e.hwnd, SW_SHOWNOACTIVATE);
    RefreshWindowControls(e);
    e.lastPaintTick = GetTickCount64();
}

void DestroyPopupWindow(Entry& e) noexcept {
    if (e.hwnd && IsWindow(e.hwnd)) DestroyWindow(e.hwnd);
    e.hwnd = e.stageCtrl = e.barCtrl = e.subStageCtrl = e.subBarCtrl = e.subPercentCtrl = e.percentCtrl = e.itemCtrl = e.topmostCtrl = nullptr;
    if (e.font) {
        DeleteObject(e.font);
        e.font = nullptr;
    }
}

}  // namespace

void SetDefaultUiLanguage(int lang) noexcept {
    std::lock_guard<std::recursive_mutex> lock(Mutex());
    UiLanguage() = lang;
}

void SetOwnerWindow(void* hwnd) noexcept {
    std::lock_guard<std::recursive_mutex> lock(Mutex());
    OwnerWindowSlot() = static_cast<HWND>(hwnd);
}

bool DefaultTopmost() noexcept {
    return LoadTopmostPref();
}

void SetDefaultTopmost(bool enabled) noexcept {
    SaveTopmostPref(enabled);
    std::lock_guard<std::recursive_mutex> lock(Mutex());
    for (auto& [_, e] : Entries()) {
        e.topmost = enabled;
        if (e.topmostCtrl && IsWindow(e.topmostCtrl)) {
            SendMessageW(e.topmostCtrl, BM_SETCHECK, enabled ? BST_CHECKED : BST_UNCHECKED, 0);
        }
        ApplyTopmostWindow(e.hwnd, enabled);
    }
}

MmsResult Begin(uint64_t owner, const MmsUiProgressDescV1& desc, MmsHandle& outHandle,
                bool showWindow) noexcept {
    outHandle = 0;
    if (desc.h.size != sizeof(MmsUiProgressDescV1) || desc.h.major != 1 || desc.h.minor != 0)
        return MMS_E_ARGUMENT;
    if (desc.reserved != 0) return MMS_E_ARGUMENT;
    try {
        std::lock_guard<std::recursive_mutex> lock(Mutex());
        if (Entries().size() >= MMS_UI_PROGRESS_MAX_TOTAL) return MMS_E_BUSY;
        if (owner != 0) {
            size_t ownedCount = 0;
            for (const auto& [_, e] : Entries()) {
                if (e.owner == owner) ++ownedCount;
            }
            if (ownedCount >= MMS_UI_PROGRESS_MAX_PER_PLUGIN) return MMS_E_BUSY;
        }
        const uint64_t id = NextHandle()++;
        Entry e;
        e.owner = owner;
        e.handle = id;
        // A saved user choice takes precedence over the caller's creation default.
        e.topmost = LoadTopmostPref((desc.flags & MMS_UI_PROGRESS_FLAG_TOPMOST_DEFAULT) != 0);
        e.dualBar = (desc.flags & MMS_UI_PROGRESS_FLAG_DUAL_BAR) != 0;
        e.showWindow = showWindow;
        e.title = FromUtf8(desc.titleUtf8);
        e.stage = FromUtf8(desc.initialStageUtf8);
        auto [it, ok] = Entries().emplace(id, std::move(e));
        if (!ok) return MMS_E_MEMORY;
        CreatePopupWindow(it->second);
        outHandle = static_cast<MmsHandle>(id);
        return MMS_OK;
    } catch (...) {
        return MMS_E_MEMORY;
    }
}

MmsResult Update(uint64_t owner, MmsHandle handle, const MmsUiProgressUpdateV1& state) noexcept {
    if (state.h.size != sizeof(MmsUiProgressUpdateV1) || state.h.major != 1 || state.h.minor != 0)
        return MMS_E_ARGUMENT;
    if (!handle) return MMS_E_ARGUMENT;
    const bool useFraction = (state.flags & MMS_UI_PROGRESS_UPDATE_FRACTION) != 0 || state.total == 0;
    float nextProgress = 0.0f;
    if (useFraction) {
        if (!std::isfinite(state.progress)) return MMS_E_ARGUMENT;
        nextProgress = std::clamp(state.progress, 0.0f, 1.0f);
    } else {
        const double ratio = static_cast<double>(state.current) / static_cast<double>(state.total);
        nextProgress = std::clamp(static_cast<float>(ratio), 0.0f, 1.0f);
    }
    try {
        std::lock_guard<std::recursive_mutex> lock(Mutex());
        auto it = Entries().find(static_cast<uint64_t>(handle));
        if (it == Entries().end()) return MMS_E_NOT_FOUND;
        if (owner != 0 && it->second.owner != owner) return MMS_E_CONFLICT;
        Entry& e = it->second;
        bool textChanged = false;
        e.progress = nextProgress;
        e.current = state.current;
        e.total = state.total;
        if ((state.flags & MMS_UI_PROGRESS_UPDATE_RENDER_COMPUTE) != 0 &&
            !(std::isfinite(state.weightRatio) && state.weightRatio > 0.0f)) {
            // Auto-allocate unspecified plugin render-time compute steps into 100 + 10/100.
            e.progress = 1.0f;
            e.extraComputePct = std::clamp(nextProgress * 10.0f, 0.0f, 10.0f);
            e.subProgress = nextProgress;
        } else {
            e.extraComputePct = -1.0f;
        }
        if ((state.flags & MMS_UI_PROGRESS_UPDATE_SUBSTEP) != 0 && std::isfinite(state.subProgress)) {
            e.subProgress = std::clamp(state.subProgress, 0.0f, 1.0f);
        }
        if (state.subStageTextUtf8) {
            auto next = FromUtf8(state.subStageTextUtf8);
            if (next != e.subStage) { e.subStage = std::move(next); textChanged = true; }
        }
        if (state.stageTextUtf8) {
            auto next = FromUtf8(state.stageTextUtf8);
            if (next != e.stage) { e.stage = std::move(next); textChanged = true; }
        }
        if (state.itemTextUtf8) {
            auto next = FromUtf8(state.itemTextUtf8);
            if (next != e.item) { e.item = std::move(next); textChanged = true; }
        }
        const ULONGLONG now = GetTickCount64();
        const bool force = (state.flags & MMS_UI_PROGRESS_UPDATE_FORCE) != 0 || textChanged ||
                           nextProgress >= 1.0f || (now - e.lastPaintTick >= kMinRepaintMs);
        if (force && e.hwnd) {
            RefreshWindowControls(e);
            e.lastPaintTick = now;
        }
        return MMS_OK;
    } catch (...) {
        return MMS_E_MEMORY;
    }
}

MmsResult End(uint64_t owner, MmsHandle handle, MmsResult finalResult,
              const char* finalTextUtf8) noexcept {
    if (!handle) return MMS_E_ARGUMENT;
    std::lock_guard<std::recursive_mutex> lock(Mutex());
    auto it = Entries().find(static_cast<uint64_t>(handle));
    if (it == Entries().end()) return MMS_E_NOT_FOUND;
    if (owner != 0 && it->second.owner != owner) return MMS_E_CONFLICT;
    Entry& e = it->second;
    if (finalResult == MMS_OK) e.progress = 1.0f;
    if (finalTextUtf8) e.stage = FromUtf8(finalTextUtf8);
    DestroyPopupWindow(e);
    Entries().erase(it);
    return MMS_OK;
}

MmsResult SetTopmost(uint64_t owner, MmsHandle handle, bool enabled) noexcept {
    if (!handle) return MMS_E_ARGUMENT;
    HWND hwnd = nullptr;
    HWND check = nullptr;
    {
        std::lock_guard<std::recursive_mutex> lock(Mutex());
        auto it = Entries().find(static_cast<uint64_t>(handle));
        if (it == Entries().end()) return MMS_E_NOT_FOUND;
        if (owner != 0 && it->second.owner != owner) return MMS_E_CONFLICT;
        it->second.topmost = enabled;
        hwnd = it->second.hwnd;
        check = it->second.topmostCtrl;
    }
    if (check && IsWindow(check))
        SendMessageW(check, BM_SETCHECK, enabled ? BST_CHECKED : BST_UNCHECKED, 0);
    ApplyTopmostWindow(hwnd, enabled);
    return MMS_OK;
}

std::atomic<uint64_t>& VideoExportHandleSlot() noexcept {
    static std::atomic<uint64_t> slot{0};
    return slot;
}

void SetVideoExportHandle(MmsHandle handle) noexcept {
    VideoExportHandleSlot().store(static_cast<uint64_t>(handle), std::memory_order_release);
}

MmsHandle VideoExportHandle() noexcept {
    return static_cast<MmsHandle>(VideoExportHandleSlot().load(std::memory_order_acquire));
}

std::atomic<uint64_t>& ActiveLoadHandleSlot() noexcept {
    static std::atomic<uint64_t> slot{0};
    return slot;
}

void SetActiveLoadHandle(MmsHandle handle) noexcept {
    ActiveLoadHandleSlot().store(static_cast<uint64_t>(handle), std::memory_order_release);
}

MmsHandle ActiveLoadHandle() noexcept {
    return static_cast<MmsHandle>(ActiveLoadHandleSlot().load(std::memory_order_acquire));
}

void ReportLoadSubstep(const wchar_t* stageWide, const wchar_t* itemWide,
                       uint64_t current, uint64_t total,
                       float fraction, bool force) noexcept {
    const MmsHandle handle = ActiveLoadHandle();
    if (!handle) return;
    const std::string stage = ToUtf8(stageWide);
    const std::string item = ToUtf8(itemWide);
    MmsUiProgressUpdateV1 u{};
    u.h = {sizeof(u), 1, 0};
    u.current = current;
    u.total = total;
    if (fraction >= 0.0f) {
        u.progress = std::clamp(fraction, 0.0f, 1.0f);
        u.flags |= MMS_UI_PROGRESS_UPDATE_FRACTION;
    } else if (total > 0) {
        u.progress = std::clamp(static_cast<float>(current) / static_cast<float>(total), 0.0f, 1.0f);
        u.flags |= MMS_UI_PROGRESS_UPDATE_FRACTION;
    }
    if (force) u.flags |= MMS_UI_PROGRESS_UPDATE_FORCE;
    u.stageTextUtf8 = stageWide ? stage.c_str() : nullptr;
    u.itemTextUtf8 = itemWide ? item.c_str() : nullptr;
    Update(0, handle, u);
}

void CloseOwner(uint64_t owner) noexcept {
    if (owner == 0x5649444F455850ull) VideoExportHandleSlot().store(0, std::memory_order_release);
    std::lock_guard<std::recursive_mutex> lock(Mutex());
    for (auto it = Entries().begin(); it != Entries().end();) {
        if (it->second.owner == owner) {
            DestroyPopupWindow(it->second);
            it = Entries().erase(it);
        } else {
            ++it;
        }
    }
}

bool QueryState(MmsHandle handle, SessionState& out) noexcept {
    out = {};
    if (!handle) return false;
    std::lock_guard<std::recursive_mutex> lock(Mutex());
    auto it = Entries().find(static_cast<uint64_t>(handle));
    if (it == Entries().end()) return false;
    const Entry& e = it->second;
    out.handle = e.handle;
    out.progress = e.progress;
    out.current = e.current;
    out.total = e.total;
    out.topmost = e.topmost;
    out.open = true;
    out.title = e.title;
    out.stage = e.stage;
    out.item = e.item;
    return true;
}

ScopedProgress::ScopedProgress(const char* titleUtf8, const char* initialStageUtf8,
                               bool topmostDefault, bool showWindow) noexcept {
    MmsUiProgressDescV1 desc{};
    desc.h = {sizeof(desc), 1, 0};
    desc.flags = MMS_UI_PROGRESS_FLAG_ALLOW_MINIMIZE |
                 (topmostDefault ? MMS_UI_PROGRESS_FLAG_TOPMOST_DEFAULT : 0u);
    desc.titleUtf8 = titleUtf8;
    desc.initialStageUtf8 = initialStageUtf8;
    Begin(0, desc, handle_, showWindow);
}

ScopedProgress::~ScopedProgress() noexcept {
    if (handle_) End(0, handle_, MMS_OK, nullptr);
}

void ScopedProgress::UpdateFraction(float fraction, const char* stageUtf8,
                                    const char* itemUtf8, bool force) noexcept {
    if (!handle_) return;
    MmsUiProgressUpdateV1 u{};
    u.h = {sizeof(u), 1, 0};
    u.progress = fraction;
    u.flags = MMS_UI_PROGRESS_UPDATE_FRACTION | (force ? MMS_UI_PROGRESS_UPDATE_FORCE : 0u);
    u.stageTextUtf8 = stageUtf8;
    u.itemTextUtf8 = itemUtf8;
    Update(0, handle_, u);
}

void ScopedProgress::UpdateCount(uint64_t current, uint64_t total, const char* stageUtf8,
                                 const char* itemUtf8, bool force) noexcept {
    if (!handle_) return;
    MmsUiProgressUpdateV1 u{};
    u.h = {sizeof(u), 1, 0};
    u.current = current;
    u.total = total;
    u.flags = force ? MMS_UI_PROGRESS_UPDATE_FORCE : 0u;
    u.stageTextUtf8 = stageUtf8;
    u.itemTextUtf8 = itemUtf8;
    Update(0, handle_, u);
}

void ScopedProgress::UpdateWide(float fraction, uint64_t current, uint64_t total,
                                const wchar_t* stageWide, const wchar_t* itemWide,
                                bool force) noexcept {
    if (!handle_) return;
    const std::string stage = ToUtf8(stageWide);
    const std::string item = ToUtf8(itemWide);
    MmsUiProgressUpdateV1 u{};
    u.h = {sizeof(u), 1, 0};
    u.progress = fraction;
    u.current = current;
    u.total = total;
    u.flags = (total == 0 ? MMS_UI_PROGRESS_UPDATE_FRACTION : 0u) |
              (force ? MMS_UI_PROGRESS_UPDATE_FORCE : 0u);
    u.stageTextUtf8 = stageWide ? stage.c_str() : nullptr;
    u.itemTextUtf8 = itemWide ? item.c_str() : nullptr;
    Update(0, handle_, u);
}

void ScopedProgress::Finish(MmsResult result, const char* finalTextUtf8) noexcept {
    if (!handle_) return;
    const MmsHandle h = handle_;
    handle_ = 0;
    End(0, h, result, finalTextUtf8);
}

}  // namespace mikumikustudio::progress_dialog
