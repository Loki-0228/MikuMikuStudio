#pragma once
#include <cstdint>

namespace mikumikustudio {
class MMDApp;
namespace curve_host {
#if !MMD_ORIGINAL_PROFILE
// Owned by the editor session. The combo, mode button and checkbox are
// views of these choices, not dependencies of a numeric parameter request.
struct InterpolationSettings {
    int channel = -1, axis = -1;
    bool value = false, linked = false, cameraChannel = false;
    std::uint64_t revision = 1;
    bool Valid(bool camera) const noexcept {
        return camera == cameraChannel && channel >= 0 && channel <= (camera ? 6 : 5);
    }
};
const InterpolationSettings* Settings(const MMDApp&) noexcept;
// History can restore the active panel without a mode-button notification.
bool ReconcileInterpolationMode(MMDApp&);
bool ResettingChannelList(const MMDApp&) noexcept;
void EnterInterpolationMode(MMDApp&);
void ResetInterpolationChannel(MMDApp&);
// The same preference controls adjacent handles, camera reset on
// registration and automatic interpolation for native bone operations.
bool LinkAdjacent(MMDApp&) noexcept;
void SetLinkAdjacent(MMDApp&, bool);
#endif
}
}
