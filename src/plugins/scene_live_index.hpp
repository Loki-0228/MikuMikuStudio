#pragma once
#include <mms/scene.h>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace mikumikustudio { class MMDApp; }
namespace mikumikustudio::plugins {
// UI-thread structural discovery and prepared, allocation-free live reads.
// Its revision describes the enumerated object/bone identities only; it is
// neither a pose/material revision nor a substitute for channel revisions.
class SceneLiveIndex {
    struct Impl;
    std::unique_ptr<Impl> impl_;
public:
    using ObjectIdentity = std::function<MmsObjectRef(const void*)>;
    using BoneIdentity = std::function<MmsId(const void*, uint32_t)>;
    using ElementIdentity = std::function<MmsId(const void*, uint32_t, uint32_t)>;
    SceneLiveIndex(MMDApp*, ObjectIdentity, BoneIdentity, ElementIdentity = {});
    ~SceneLiveIndex();
    SceneLiveIndex(const SceneLiveIndex&) = delete;
    SceneLiveIndex& operator=(const SceneLiveIndex&) = delete;
    MmsResult Describe(MmsSceneObjectListV1&) noexcept;
    MmsResult Read(uint64_t revision, uint32_t kind, uint32_t first, uint32_t count,
                   MmsSceneLiveObjectV1*) noexcept;
    MmsResult Attachment(MmsObjectRef, MmsSceneAttachmentV1&) noexcept;
    // Names are live metadata, not a cached snapshot channel. Text conversion
    // and first-use source element identity preparation may allocate.
    MmsResult Name(const MmsSceneNameQueryV1&, MmsSceneNameInfoV1&, std::string&) noexcept;
    MmsResult SourcePath(MmsObjectRef, std::string&) noexcept;
};
}
