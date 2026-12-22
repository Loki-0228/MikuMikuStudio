#pragma once
#include "ui_catalog.hpp"
#include <Windows.h>
#include <functional>

namespace mikumikustudio::plugins {
class UiRegistry;
// A host without an editor can omit this source. Only the layout owner
// supplies these custom-painted regions, in main client pixels.
struct NativeEditorRegions {
    RECT ruler{}, grid{}, tracks{}, curve{};
    bool visible = false, interactive = false, curveEditable = false;
    std::vector<std::int32_t> columns, rows;
};
using NativeEditorLayout = std::function<NativeEditorRegions(const RECT&)>;

struct NativeCatalogMenuAlias {
    std::uintptr_t menu = 0, subMenu = 0;
    std::uint32_t commandId = 0; // UINT32_MAX permits an adapter-owned submenu root.
    MmsHandle element = 0;
    std::string id;
};
// Adapter-side capture only. Queries through mms.ui.catalog never call here.
// Owns lifetime observers, never the application's windows or menus.
class NativeUiCatalog {
    struct Impl;
    std::unique_ptr<Impl> impl_;
public:
    NativeUiCatalog(UiRegistry&, HWND main, NativeEditorLayout = {});
    ~NativeUiCatalog();
    MmsResult Observe(const std::vector<NativeCatalogMenuAlias>&) noexcept;
};
}
