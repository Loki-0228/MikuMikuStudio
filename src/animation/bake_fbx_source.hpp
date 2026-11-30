#pragma once
#include "bake_fbx.hpp"

namespace mikumikustudio::model_motion_bake {
std::vector<bool> ReadFbxMorphInfluences(const unsigned char* model, int first, int last);
FbxBoneCurves ReadFbxSourceCurves(const unsigned char* model, int bone, int first, int last, bool morphDriven);
}
