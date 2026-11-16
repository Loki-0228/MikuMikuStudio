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
    RECT viewport{};
    bool cameraValid = false;
    unsigned char *model = nullptr;
    mdl::BoneRecord *table = nullptr;
    int frame = 0, indices[2]{-1, -1}, x = 0, y = 0;
    bool undoCaptured = false;
    mdl::BoneRecord start[2]{};
    float origin[2][3]{}, tip[3]{}, clip[4]{};
    D3DMATRIX inverseCamera{};
};
void CacheCamera(MMDApp *, unsigned char *, const D3DMATRIX &, const D3DMATRIX &, const D3DMATRIX &,
                 const RECT &);
void Begin(MMDApp *);
void Update(MMDApp *);
void End(MMDApp *);
} // namespace bone_selection_drag
} // namespace mikumikustudio
