#pragma once
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/panel_controls.hpp"
#include "interpolation_settings.hpp"

namespace mikumikustudio::curve_host {
#if !MMD_ORIGINAL_PROFILE
// Model-only edit paths know their owning window, not the app instance.
bool LinkAdjacent(HWND owner) noexcept;
#else
inline bool LinkAdjacent(HWND owner) noexcept {
    return IsDlgButtonChecked(owner, panel::kPhysicsFrameCheckbox) == BST_CHECKED;
}
inline bool LinkAdjacent(MMDApp& app) noexcept {
    return LinkAdjacent(app.MainWindow());
}
inline void SetLinkAdjacent(MMDApp& app, bool enabled) {
    SendDlgItemMessageW(app.MainWindow(), panel::kPhysicsFrameCheckbox, BM_SETCHECK,
                        enabled ? BST_CHECKED : BST_UNCHECKED, 0);
}
#endif
}
