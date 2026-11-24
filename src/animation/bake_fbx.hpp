#pragma once
#include "mikumikustudio/model_motion_bake.hpp"
namespace mikumikustudio::model_motion_bake {
void ExportFbx(MMDApp &, const Request &, Result &, const std::function<void(int)> &tick);
}
