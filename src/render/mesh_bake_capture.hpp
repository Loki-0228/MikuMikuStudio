#pragma once

#include "mikumikustudio/deformed_mesh_capture.hpp"
#include <set>
#include <string_view>

namespace mikumikustudio::mesh_bake {

// All capture providers return material-partitioned, posed triangles in the
// same coordinate system, with source-vertex indices when available.
struct FrameSample {
    std::vector<deformed_mesh_capture::Mesh> meshes;
    std::set<std::string> legacyGeometry;
};

std::string ObjectName(std::string_view meshName);

class FrameCapture {
public:
    struct Provider;
    FrameCapture(MMDApp&, bool projectBake, bool selectedOnly, bool layerBake);
    ~FrameCapture();
    FrameCapture(const FrameCapture&) = delete;
    FrameCapture& operator=(const FrameCapture&) = delete;

    bool AllowsPartialObjects() const;
    void BeginSampling();
    void BeginFrame();
    FrameSample ReadFrame();
    void EndSampling() noexcept;
    bool Commit(const std::vector<const void*>&, int firstFrame, int lastFrame, std::string& error);
private:
    std::unique_ptr<Provider> provider_;
};

}
