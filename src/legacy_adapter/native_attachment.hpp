#pragma once
#include "../../sdk/mms/include/mms/scene.h"
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace mikumikustudio::facade_native {
struct LegacyObjectAliases {
    int (MMS_CALL* modelCount)() = nullptr;
    int (MMS_CALL* accessoryCount)() = nullptr;
    unsigned (MMS_CALL* modelId)(int) = nullptr;
    unsigned (MMS_CALL* accessoryId)(int) = nullptr;
};
// Old opaque IDs exist only at this compatibility boundary. Native tables see
// stable object references and element identities, never pointer-derived IDs.
class AttachmentProjection {
    struct IdHash { size_t operator()(MmsId value) const noexcept; };
    struct IdEqual { bool operator()(MmsId a, MmsId b) const noexcept; };
    struct ModelAlias { MmsObjectRef object; uint32_t alias, boneCount, ordinal; };
    struct AccessoryAlias { MmsObjectRef object; uint32_t ordinal; };
    std::unordered_map<uint32_t, AccessoryAlias> accessories_;
    std::unordered_map<MmsId, ModelAlias, IdHash, IdEqual> models_;
    MmsSceneObjectListV1 list_{};
    std::vector<uint32_t> aliases_, observedAliases_, sortedAliases_;
    bool ready_ = false, reading_ = false;
    MmsResult Observe(const MmsSceneApiV1&, const LegacyObjectAliases&, MmsSceneObjectListV1&);
    MmsResult Verify(const MmsSceneApiV1&, const LegacyObjectAliases&,
                     const MmsSceneObjectListV1&, const std::vector<uint32_t>&) const;
    MmsResult Refresh(const MmsSceneApiV1&, const LegacyObjectAliases&, const MmsSceneObjectListV1&);
public:
    MmsResult Resolve(const MmsSceneApiV1&, const LegacyObjectAliases&, uint64_t legacyObject,
                      MmsObjectRef&, uint32_t& kind);
    // Reads validate the complete current identity/alias cohort. Stable reads
    // reuse their scratch and native maps, but still scan metadata and aliases.
    MmsResult Read(const MmsSceneApiV1&, const LegacyObjectAliases&, uint64_t legacyAccessory,
                   uint64_t& legacyModel, int32_t& bone);
};
}
