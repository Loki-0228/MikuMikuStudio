#pragma once
#include <mms/ui_hud.h>

struct _D3DMATRIX;

namespace mikumikustudio {
class MMDApp;

// Main-window client pixels. Picking never changes the selection or attaches a bone.
int PickViewportModel(MMDApp*, int x, int y, MmsUiHudHitV1* out = nullptr) noexcept;
bool ViewportGestureHit(MMDApp*, int x, int y) noexcept;
bool ViewportGesture(MMDApp*, const MmsUiGestureEventV1&, uint32_t dpi = 96) noexcept;
bool CancelActiveViewportGesture(MMDApp*) noexcept;

void SetupFrameWorldTransform(MMDApp*);

namespace model_duplicate {
void SelectViewportModel(MMDApp*, int slot) noexcept;
void RememberViewportCamera(MMDApp*, const _D3DMATRIX& world, const _D3DMATRIX& view,
                            const _D3DMATRIX& projection) noexcept;
}
}
