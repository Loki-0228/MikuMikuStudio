#pragma once

namespace mikumikustudio {
class MMDApp;

namespace playback_timing_ui {
// First dialog control id reserved for engine-specific physics settings. The
// physics settings dialog creates one control per schema item, in order.
inline constexpr int kEngineSettingsControlBase = 4000;

void RefreshMenu(MMDApp* app);
bool HandleCommand(MMDApp* app, unsigned command);
}
}
