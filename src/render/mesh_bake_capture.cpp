#include "mesh_bake_capture.hpp"

#include "mikumikustudio/d3d12_native.hpp"
#include "mikumikustudio/legacy_mme.hpp"
#include "mikumikustudio/mmv4mms.hpp"
#include "mikumikustudio/native_mesh.hpp"
#include "mikumikustudio/plugin_runtime.hpp"
#include <algorithm>
#include <cmath>
#include <map>
#include <stdexcept>

namespace mikumikustudio::mesh_bake {

std::string ObjectName(std::string_view name) {
    return std::string(name.substr(0, name.find("_material_")));
}

struct FrameCapture::Provider {
    virtual ~Provider() = default;
    virtual bool AllowsPartialObjects() const { return true; }
    virtual void BeginSampling() {}
    virtual void BeginFrame() {}
    virtual FrameSample ReadFrame() = 0;
    virtual void EndSampling() noexcept {}
    virtual bool Commit(const std::vector<const void*>&, int, int, std::string&) { return true; }
};

namespace {
using Mesh = deformed_mesh_capture::Mesh;

// Compare faces by source vertex rather than draw order. Alpha passes can
// reorder or repeat a surface without changing its geometry.
struct MaterialGeometry {
    std::map<uint32_t,std::array<float,3>> vertices;
    std::set<std::array<uint32_t,3>> triangles;
};
using ObjectGeometry=std::map<std::string,MaterialGeometry>;

bool SamePosition(const std::array<float,3>& a,const std::array<float,3>& b) {
    for(std::size_t axis=0;axis<a.size();++axis)
        if(std::abs(a[axis]-b[axis])>5e-4f+2e-5f*std::max(std::abs(a[axis]),std::abs(b[axis])))return false;
    return true;
}

bool ReadGeometry(const std::vector<Mesh>& meshes,ObjectGeometry& result) {
    for(const auto& mesh:meshes) {
        if(mesh.sourceVertices.size()!=mesh.positions.size())return false;
        auto& material=result[mesh.name.substr(0,mesh.name.find("_shader_"))];
        for(std::size_t i=0;i<mesh.positions.size();++i) {
            const auto id=mesh.sourceVertices[i];
            if(id==UINT32_MAX)return false;
            const auto stored=material.vertices.emplace(id,mesh.positions[i]);
            if(!stored.second&&!SamePosition(stored.first->second,mesh.positions[i]))return false;
        }
        for(std::size_t i=0;i<mesh.indices.size();i+=3) {
            std::array<uint32_t,3> triangle{mesh.sourceVertices[mesh.indices[i]],
                mesh.sourceVertices[mesh.indices[i+1]],mesh.sourceVertices[mesh.indices[i+2]]};
            std::sort(triangle.begin(),triangle.end());
            material.triangles.insert(triangle);
        }
    }
    return true;
}

bool SameGeometry(const std::vector<Mesh>& before,const std::vector<Mesh>& after) {
    ObjectGeometry source,rendered;
    if(!ReadGeometry(before,source)||!ReadGeometry(after,rendered)||source.size()!=rendered.size())return false;
    for(const auto& [name,mat]:source) {
        const auto found=rendered.find(name);
        if(found==rendered.end()||found->second.triangles!=mat.triangles||found->second.vertices.size()!=mat.vertices.size())return false;
        for(const auto& [index,position]:mat.vertices) {
            const auto vertex=found->second.vertices.find(index);
            if(vertex==found->second.vertices.end()||!SamePosition(vertex->second,position))return false;
        }
    }
    return true;
}

std::vector<Mesh> LegacyBakeMeshes(std::vector<Mesh> native,const std::vector<Mesh>& rendered,std::set<std::string>& legacyOwners) {
    std::map<std::string,std::vector<Mesh>> before,after;
    for(auto& mesh:native)before[ObjectName(mesh.name)].push_back(std::move(mesh));
    for(const auto& mesh:rendered)after[ObjectName(mesh.name)].push_back(mesh);
    std::vector<Mesh> output;
    for(auto& [name,parts]:after) {
        auto& original=before[name];
        if(SameGeometry(original,parts)) {
            for(auto& mesh:original)output.push_back(std::move(mesh));
        } else {
            legacyOwners.insert(name);
            for(auto& mesh:parts) {
                // Legacy FX can bind their own streams; only a complete object
                // can be replayed without an authoritative source vertex map.
                mesh.sourceVertices.assign(mesh.positions.size(),UINT32_MAX);
                output.push_back(std::move(mesh));
            }
        }
    }
    for(const auto& [name,parts]:before)if(!parts.empty()&&!after.count(name))legacyOwners.insert(name);
    return output;
}

class NativeCapture : public FrameCapture::Provider {
public:
    void BeginSampling() override {
        native_mesh::SetBakeCapture(true);
        active_ = true;
    }
    FrameSample ReadFrame() override {
        FrameSample frame;
        std::string error;
        if (!native_mesh::ReadBakeCapture(frame.meshes, error)) throw std::runtime_error(error);
        return frame;
    }
    void EndSampling() noexcept override {
        if (active_) native_mesh::SetBakeCapture(false);
        active_ = false;
    }
private:
    bool active_ = false;
};

class DrawCapture final : public FrameCapture::Provider {
public:
    DrawCapture(MMDApp& app, bool selectedOnly, bool compareNative)
        : app_(app), selectedOnly_(selectedOnly), compareNative_(compareNative) {}

    bool AllowsPartialObjects() const override { return !compareNative_; }
    void BeginSampling() override {
        draws_ = std::make_unique<deformed_mesh_capture::Session>(app_, selectedOnly_);
        if (compareNative_) native_.BeginSampling();
    }
    void BeginFrame() override { draws_->BeginFrame(); }
    FrameSample ReadFrame() override {
        const auto& geometry = draws_->EndFrame();
        if (!draws_->Error().empty()) throw std::runtime_error(draws_->Error());
        if (!compareNative_) return {geometry, {}};
        auto frame = native_.ReadFrame();
        frame.meshes = LegacyBakeMeshes(std::move(frame.meshes), geometry, frame.legacyGeometry);
        return frame;
    }
    void EndSampling() noexcept override {
        native_.EndSampling();
        draws_.reset();
    }
private:
    MMDApp& app_;
    bool selectedOnly_, compareNative_;
    NativeCapture native_;
    std::unique_ptr<deformed_mesh_capture::Session> draws_;
};

class MmvCapture final : public FrameCapture::Provider {
public:
    bool AllowsPartialObjects() const override { return false; }
    void BeginSampling() override {
        std::string error;
        if (!mmv4mms::BeginMeshSampling(error)) throw std::runtime_error(error);
        active_ = true;
    }
    FrameSample ReadFrame() override {
        FrameSample frame;
        std::string error;
        if (!mmv4mms::ReadMeshSample(frame.meshes, error)) throw std::runtime_error(error);
        return frame;
    }
    void EndSampling() noexcept override {
        if (active_) mmv4mms::EndMeshSampling();
        active_ = false;
    }
    bool Commit(const std::vector<const void*>& objects, int first, int last, std::string& error) override {
        return mmv4mms::CommitMeshBake(objects, first, last, error);
    }
private:
    bool active_ = false;
};
}

FrameCapture::FrameCapture(MMDApp& app, bool projectBake, bool selectedOnly, bool layerBake) {
    mmv4mms::Initialize(&app);
    if (mmv4mms::Active() && !layerBake) {
        provider_ = std::make_unique<MmvCapture>();
        return;
    }
    const bool legacy = LegacyMmeLoaded();
    if (!legacy && D3D12NativeEligible(&app) && plugins::HasDx12MaterialSelectors(1))
        throw std::runtime_error("The active DX12 geometry program has no mesh readback for baking");
    if (!projectBake || (legacy && !layerBake))
        provider_ = std::make_unique<DrawCapture>(app, selectedOnly, legacy && projectBake);
    else
        provider_ = std::make_unique<NativeCapture>();
}

FrameCapture::~FrameCapture() { EndSampling(); }
bool FrameCapture::AllowsPartialObjects() const { return provider_->AllowsPartialObjects(); }
void FrameCapture::BeginSampling() { provider_->BeginSampling(); }
void FrameCapture::BeginFrame() { provider_->BeginFrame(); }
FrameSample FrameCapture::ReadFrame() { return provider_->ReadFrame(); }
void FrameCapture::EndSampling() noexcept { provider_->EndSampling(); }
bool FrameCapture::Commit(const std::vector<const void*>& objects, int first, int last, std::string& error) {
    return provider_->Commit(objects, first, last, error);
}

}

