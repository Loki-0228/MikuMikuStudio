#pragma once
#include <mms/ui_hud.h>

struct _D3DMATRIX;

namespace mikumikustudio {
class MMDApp;

// Main-window client pixels. Picking never changes the selection or attaches a bone.
int PickViewportModel(MMDApp*, int x, int y, MmsUiHudHitV1* out = nullptr) noexcept;
bool ViewportGestureHit(MMDApp*, int x, int y) noexcept;
bool ViewportGesture(MMDApp*, const MmsUiGestureEventV1&, uint32_t dpi = 96) noexcept;
bool ResetViewportObservation(MMDApp*) noexcept;

// A display-only rotation and clip-space transform. Never install these
// values in the shared camera fields, which are also written to PMM.
struct ViewportObservation {
    float yaw{}, pitch{}, x{}, y{}, zoom{1};
};
bool ReadViewportObservation(MMDApp*, ViewportObservation&) noexcept;
bool ViewportObservationCurrent(MMDApp*) noexcept;
void UpdateViewportObservationSource(MMDApp*) noexcept;
void SetupFrameWorldTransform(MMDApp*, const ViewportObservation*);

namespace model_duplicate {
void SelectViewportModel(MMDApp*, int slot) noexcept;
void RememberViewportCamera(MMDApp*, const _D3DMATRIX& world, const _D3DMATRIX& view,
                            const _D3DMATRIX& projection) noexcept;
}
}
