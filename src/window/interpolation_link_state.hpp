#pragma once
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/panel_controls.hpp"
#include "interpolation_settings.hpp"

namespace mikumikustudio::curve_host {
// Model-only edit paths know their owning window, not the app instance.
bool LinkAdjacent(HWND owner) noexcept;
}
