#pragma once

#include "mikumikustudio/model.hpp"
#include "mikumikustudio/recording_output_path.hpp"
#include <vector>

namespace mikumikustudio::legacy_bake_vmd {

struct BoneTrack {
    unsigned bone;
    std::vector<mdl::BoneKey> keys;
};
struct MorphTrack {
    unsigned morph;
    std::vector<mdl::MorphKey> keys;
};

// Write an independent VMD 0002 bone clip. Keys have absolute source frames
// and destination-key native rate controls. The clip starts at frame zero and
// includes the source model's visibility and IK switches over the interval.
bool Save(const recording_output_path::Selection& destination, const mdl::ModelRecord& model,
          const std::vector<BoneTrack>& bones, int first, int last, std::wstring& error,
          unsigned char language = 2, const std::vector<MorphTrack>& morphs = {});
}
