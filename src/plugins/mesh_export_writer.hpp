#pragma once
#include <mms/mesh_export.h>
#include <filesystem>
#include <memory>
#include <vector>

namespace mikumikustudio::recording_output_path { struct Selection; }
namespace mikumikustudio::plugins {
struct EvaluationSceneSourceData;
struct EvaluationSceneFrameData;
struct AccessoryMeshFrameData;

struct ProjectMeshCacheTarget {
    MmsObjectRef object;
    uint32_t slot, vertexCount;
    bool accessory = false;
};
struct ProjectMeshCachePublication {
    uint64_t sceneGeneration = 0, sceneRevision = 0, cacheRevision = 0;
    std::vector<ProjectMeshCacheTarget> targets;
};

class MeshExportWriter {
public:
    virtual ~MeshExportWriter() = default;
    virtual MmsResult Append(const EvaluationSceneFrameData&) = 0;
    virtual MmsResult AppendAccessory(uint32_t, uint32_t, const AccessoryMeshFrameData&) { return MMS_E_UNSUPPORTED; }
    virtual MmsResult Publish(uint32_t& meshes) = 0;
    virtual const std::filesystem::path* ProjectCacheArchive() const noexcept { return nullptr; }
};

MmsResult CreateAlembicWriter(const EvaluationSceneSourceData&, const std::filesystem::path&,
    const std::vector<uint32_t>&, const MmsAlembicExportV1&, const recording_output_path::Selection*,
    std::unique_ptr<MeshExportWriter>&);
MmsResult CreateProjectMeshCacheWriter(const EvaluationSceneSourceData&, const std::filesystem::path&,
    const std::vector<uint32_t>&, const MmsAlembicExportV1&, const recording_output_path::Selection*,
    std::unique_ptr<MeshExportWriter>&);
MmsResult CreateAccessoryProjectCacheWriter(const MmsAlembicExportV1&, uint32_t accessoryCount,
    std::unique_ptr<MeshExportWriter>&);
}
