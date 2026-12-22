#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <vector>
namespace mikumikustudio {
class MMDApp;
namespace mdl { struct SkinnedVertexBase; }
namespace scene_sampling {
// The callback renders the private evaluated scene through the live object
// identities required by MME. Motion keys and the editor's physics world are
// never changed. Times include preroll, starting at zero.
bool Visit(MMDApp& app, int firstFrame, int lastFrame, int fps,
           const std::function<bool(double seconds, bool output)>& visitor,
           std::string& error);

// CPU-only samples from private posed model records, at exact solver ticks.
// The borrowed records are valid only within the synchronous host visitor.
using ModelSlots = std::vector<unsigned char*>;
bool VisitPlaybackModels(MMDApp&, int firstFrame, int lastFrame, int fps,
    const std::function<bool(const ModelSlots&)>& visitor, std::string& error);
bool SkinPlaybackModel(unsigned char* model, std::vector<mdl::SkinnedVertexBase>& vertices);
// Sample the current editor pose without overwriting the live morph arrays.
bool SkinViewportModel(unsigned char* model, std::vector<mdl::SkinnedVertexBase>& vertices);
}
}
