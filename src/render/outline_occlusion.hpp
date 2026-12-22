#pragma once

#include "mikumikustudio/model.hpp"

namespace mikumikustudio::outline {

// A filtered cutout can leave one unit of alpha on a transparent overlay.
// Writing depth there hides the fitted outline at grazing angles.
inline constexpr unsigned kOverlayAlphaRef = 2;

inline bool IsOverlay(const mdl::ModelRecord& model, const mdl::ModelMaterialRecord& material) {
    // For PMX, doubleSided holds the edge-enable bit. Exclude additive,
    // display-only, point and line draws.
    return model.physicsMode == 2 && model.edgeScale > 0 && !model.postLoadFlag2 &&
           !model.displayState && !material.doubleSided && !(material.flags & 0xC0);
}

} // namespace mikumikustudio::outline
