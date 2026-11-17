#pragma once

#include <Windows.h>
#include <d3d9.h>
#include "mikumikustudio/bone_layout.hpp"

namespace mikumikustudio {
class MMDApp;
namespace bone_selection_drag {
// Transient input state, outside the serialized application/model layouts.
struct State {
    unsigned char *cameraModel = nullptr;
    D3DMATRIX camera{};
    float cameraPosition[3]{};
    RECT viewport{};
    bool cameraValid = false;
    unsigned char *model = nullptr;
    mdl::BoneRecord *table = nullptr;
    int frame = 0, picked = -1, target = -1, x = 0, y = 0, modifiers = 0;
    DWORD pressTime = 0;
    bool undoCaptured = false;
    bool haveDirection = false;
    mdl::BoneRecord start{};
    float pivot[2]{}, axis[3]{};
    double angle = 0;
};
void CacheCamera(MMDApp *, unsigned char *, const D3DMATRIX &, const D3DMATRIX &, const D3DMATRIX &,
                 const RECT &);
void Begin(MMDApp *);
void Update(MMDApp *);
void End(MMDApp *);
} // namespace bone_selection_drag
} // namespace mikumikustudio
