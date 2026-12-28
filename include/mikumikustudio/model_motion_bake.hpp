#pragma once
#include "mikumikustudio/motion_reduction.hpp"
#include "mikumikustudio/recording_output_path.hpp"
#include <functional>

namespace mikumikustudio { class MMDApp; }
namespace mikumikustudio::model_motion_bake {
enum class Mode { Resample, Reduce, FkToIk, IkToFk, LegacyFile, FbxFile, FbxSourceCurves, OutsideParentBake };
constexpr bool IsFbxExport(Mode mode) {
    return mode == Mode::FbxFile || mode == Mode::FbxSourceCurves;
}
struct Request {
    Mode mode = Mode::Reduce;
    int first = 0, last = 0;
    std::vector<int> bones, morphs;
    motion_reduction::Tolerances tolerance;
    const recording_output_path::Selection* destination = nullptr;
    bool omitLegacyScale = false;
};
struct Result {
    bool success = false, cancelled = false;
    std::size_t before = 0, after = 0;
    std::wstring message;
    std::size_t fbxBakedChannels = 0;
    std::wstring retainedOutput;
};
using Progress = std::function<bool(int,int)>;
// The dialog releases its sampling lock immediately before synchronous history
// publication. No more progress callbacks or message pumping follow that point.
Result Run(MMDApp&,const Request&,const Progress& = {},const std::function<void()>& finishSampling = {});
}
