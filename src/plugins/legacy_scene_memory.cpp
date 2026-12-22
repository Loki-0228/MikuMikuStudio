#include "legacy_scene_memory.hpp"
#include "local_bone_sample.hpp"
#include "legacy_accessory_mesh.hpp"
#include "../window/timeline_press.hpp"
#include "../legacy_adapter/native_scene.hpp"
#include "mikumikustudio/accessory_layout.hpp"
#include "mikumikustudio/global_key_layout.hpp"
#include "mikumikustudio/frame_limits.hpp"
#include "mikumikustudio/owned_text.hpp"
#include "mikumikustudio/pmx21_morph.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <limits>
#include <stdexcept>
#include <map>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>

namespace mikumikustudio::plugins {
struct LegacySceneMemory::MeshResource {
    uintptr_t sourceIdentity = 0;
    std::vector<size_t> allocations;
    std::shared_ptr<ID3DXMesh> source, baseline, current;
    std::shared_ptr<const LegacyMeshImage> image;
};
namespace {
constexpr size_t kByteLimit = 128 * 1024 * 1024;
constexpr size_t kItemLimit = 2 * 1024 * 1024;
// Keep derived mark storage distinct from writable pose flags, including
// when both have the same byte count. Only the private view owns this array.
enum class ProjectedBoneMark : uint8_t {};
enum class ProjectedBoneEdit : uint8_t {};
enum class ProjectedKeyIndex : uint32_t {};
enum class ProjectedBoneCursor : uint32_t {};
enum class ProjectedBoneActive : uint8_t {};
enum class ProjectedMorphCursor : uint32_t {};
enum class ProjectedMorphActive : uint8_t {};
std::unique_ptr<unsigned char[]> CopyBlock(const void* source, size_t bytes) {
    // Only complete copies can skip zeroing. Projected structs and sparse key
    // pools must keep zero-filled padding and unpopulated entries.
    std::unique_ptr<unsigned char[]> block(new unsigned char[bytes]);
    std::memcpy(block.get(), source, bytes);
    return block;
}
void Require(bool valid, const char* message = "legacy scene memory: invalid or oversized source") {
    if (!valid) throw std::runtime_error(message);
}
void ChargeViewBlock(size_t reservation, size_t capacity, size_t pageSize, size_t& reserved, size_t& committed) {
    constexpr size_t maxReserved = size_t(16) * 1024 * 1024 * 1024;
    constexpr size_t maxCommitted = size_t(1024) * 1024 * 1024;
    Require(capacity <= reservation && reservation <= maxReserved - reserved, "legacy view: reservation budget exceeded");
    reserved += reservation;
    const auto pages = (capacity + pageSize - 1) / pageSize * pageSize;
    Require(committed <= maxCommitted && pages <= maxCommitted - committed, "legacy view: committed memory budget exceeded");
    committed += pages;
}
struct SelectionRecord {
    int32_t key, objectKey, object, frame;
};
struct SelectionBand {
    int32_t count, reserved;
    SelectionRecord* list;
};
constexpr size_t selectionOffset = 0xA1380;
static_assert(sizeof(SelectionRecord) == 16 && sizeof(SelectionBand) == 16 && offsetof(SelectionBand, list) == 8);
static_assert(selectionOffset == offsetof(MMDAppState, timelineSelectionSlots));
static_assert(selectionOffset + 8 * sizeof(SelectionBand) == offsetof(MMDAppState, mainModelComboSelection));

template<class T> const void* AllocationType() { static unsigned char tag; return &tag; }
bool BoneTrackArray(const void* type) noexcept {
    return type == AllocationType<ProjectedBoneCursor>() || type == AllocationType<ProjectedBoneActive>();
}
bool MorphTrackArray(const void* type) noexcept {
    return type == AllocationType<ProjectedMorphCursor>() || type == AllocationType<ProjectedMorphActive>();
}
// Keep address space for reference-sized pools. The readable range, commit
// budget and write detection always stop at the capacity reported by the ABI.
size_t Reservation(const void* type, size_t capacity) noexcept {
    if (type == AllocationType<mdl::BoneKey>())
        return (std::max)(capacity, mdl::kBoneKeyCapacity * sizeof(mdl::BoneKey));
    if (type == AllocationType<mdl::MorphKey>())
        return (std::max)(capacity, mdl::kMorphKeyCapacity * sizeof(mdl::MorphKey));
    if (type == AllocationType<mdl::DisplayKey>())
        return (std::max)(capacity, mdl::kDisplayKeyCapacity * sizeof(mdl::DisplayKey));
    return capacity;
}
template<class T, class Visit> void Pointers(T&, Visit) {}
template<class T, class Visit> void Pointers(T*& value, Visit visit) { visit(&value); }
template<class Visit> void Pointers(MMDAppState& value, Visit visit) {
    for (auto& pointer : value.modelSlots) visit(&pointer);
    for (auto& pointer : value.objectSlots) visit(&pointer);
    for (auto& pointer : value.accKeyTracks) visit(&pointer);
    visit(&value.axisMeshObject); visit(&value.cameraKeyTrack); visit(&value.lightKeyTrack);
    visit(&value.selfShadowKeyTrack); visit(&value.gravityKeyTrack);
    auto* clipPtrs = reinterpret_cast<void**>(reinterpret_cast<unsigned char*>(&value) + 0x388);
    for (size_t i = 0; i < 9; ++i) visit(&clipPtrs[i]);
    auto* bands = reinterpret_cast<unsigned char*>(&value) + selectionOffset;
    for (size_t i = 0; i < 8; ++i) visit(bands + i * sizeof(SelectionBand) + offsetof(SelectionBand, list));
}
struct BonePoseClipboardRecord {
    char name[20];
    float footIkOffset[3];
    float localRotation[4];
};
static_assert(sizeof(BonePoseClipboardRecord) == 48, "bone pose clipboard ABI");
template<class Visit> void Pointers(mdl::DisplayClipboardRecord& value, Visit visit) {
    visit(&value.ikStates);
    visit(&value.selectorStates);
}
template<class Visit> void Pointers(mdl::ModelRecord& value, Visit visit) {
#define POINTER(field) visit(&value.field)
    POINTER(hwnd); POINTER(vertexBuffer); POINTER(vertexBuffer2); POINTER(indexBuffer);
    POINTER(indices); POINTER(materials); POINTER(boneKeyCursors); POINTER(boneTrackActive);
    POINTER(morphKeyCursors); POINTER(morphTrackActive); POINTER(scenePtr); POINTER(poseTraceBuffer);
    POINTER(morph0Table); POINTER(boneMorphTable); POINTER(morphTableGap);
    for (auto& pointer : value.uvMorphTables.byFamily) visit(&pointer);
    POINTER(materialMorphPools.base); POINTER(materialMorphPools.additive); POINTER(materialMorphPools.multiplicative);
    for (auto& pointer : value.pmxTextBuffers) visit(&pointer);
    POINTER(boneTable); POINTER(ikChains); POINTER(morphs); POINTER(rawVertices); POINTER(pmxVertices);
    POINTER(groupNames); POINTER(rbGroups); POINTER(displayFrames); POINTER(boneKeys); POINTER(morphKeys);
    POINTER(displayKeys); POINTER(boneSelection); POINTER(bonePhysicsState); POINTER(boneKeyIndices);
    POINTER(morphKeyIndices); POINTER(rigidTable); POINTER(jointTable); POINTER(boneOrderTable);
#undef POINTER
}
template<class Visit> void Pointers(mdl::BoneRecord& value, Visit visit) {
    visit(&value.jpText); visit(&value.enText); visit(&value.ikLinks);
}
template<class Visit> void Pointers(mdl::RigidRecord& value, Visit visit) {
    visit(&value.jpText); visit(&value.enText);
}
template<class Visit> void Pointers(mdl::JointRecord& value, Visit visit) {
    visit(&value.jpText); visit(&value.enText);
}
// Keep the projection and its history guard on the same typed fields. Local
// authoring comes from mms.pose. Pointers and native padding never transfer.
template<class Row, class Visit>
bool BoneMetadata(Row& target, const mdl::BoneRecord& source, Visit visit) {
#define FIELD(name) visit(target.name, source.name)
    return FIELD(name) && FIELD(nameEn) && FIELD(parent) &&
        FIELD(matInit) && FIELD(matLocal) && FIELD(matWorld) && FIELD(matExtra) && FIELD(position) &&
        FIELD(rotQuat2) && FIELD(physicsOffset) && FIELD(physicsQuat) &&
        FIELD(rigidIdx) && FIELD(ikWorkingPos) && FIELD(ikWorkingQuat) && FIELD(selState) &&
        FIELD(selState2) && FIELD(tailBone) && FIELD(tailOffset) && FIELD(tailScreenX) &&
        FIELD(tailScreenY) && FIELD(type) && FIELD(tailIdx) && FIELD(layer) && FIELD(flags) &&
        FIELD(inheritRatio) && FIELD(axis) && FIELD(localAxes) && FIELD(extParent) &&
        FIELD(ikTarget) && FIELD(ikLoop) && FIELD(ikAngle) && FIELD(ikLinkCount) &&
        FIELD(twistEnable) && FIELD(ikLimitMin) && FIELD(ikLimitMax) && FIELD(hasFlag) && FIELD(slotIndex);
#undef FIELD
}
template<class Row, class Visit>
bool MorphMetadata(Row& target, const mdl::MorphRecord& source, Visit visit) {
#define FIELD(name) visit(target.name, source.name)
    return FIELD(name) && FIELD(nameEn) && FIELD(offsetCount) && FIELD(uvCounts) &&
        FIELD(boneCount) && FIELD(groupCount) && FIELD(materialCount) && FIELD(panel) && FIELD(type);
#undef FIELD
}
template<class Visit> void Pointers(mdl::MorphRecord& value, Visit visit) {
    visit(&value.jpText); visit(&value.enText); visit(&value.vertexEntries); visit(&value.boneEntries);
    visit(&value.groupEntries); visit(&value.materialEntries); visit(&value.impulseEntries); visit(&value.impulse2Entries);
    for (auto& pointer : value.uvEntries) visit(&pointer);
}
template<class Visit> void Pointers(mdl::IkChain& value, Visit visit) { visit(&value.links); }
template<class Visit> void Pointers(mdl::DisplayKey& value, Visit visit) {
    visit(&value.ikStates); visit(&value.selectorStates);
}
template<class Visit> void Pointers(mdl::AccessoryRecord& value, Visit visit) {
    visit(&value.mesh); visit(&value.materials); visit(&value.texturePaths); visit(&value.textureTypes);
}
template<class T> void EnumeratePointers(void* data, size_t count, void* context, void (*visit)(void*, void*)) {
    auto* values = static_cast<T*>(data);
    for (size_t i = 0; i < count; ++i) Pointers(values[i], [&](void* pointer) { visit(context, pointer); });
}
}

template<class T, LegacySceneMemory::Init init>
T* LegacySceneMemory::Allocate(size_t count, const void* source, size_t capacity) {
    Require(count <= kByteLimit / sizeof(T) && count <= (byteLimit_ - bytes_) / sizeof(T),
            "legacy scene memory: snapshot byte limit exceeded");
    if (!count) return nullptr;
    const auto size = count * sizeof(T);
    auto block = init == Init::Copy ? CopyBlock(source, size) : std::make_unique<unsigned char[]>(size);
    return Adopt<T>(count,source,capacity,std::move(block));
}

template<class T>
T* LegacySceneMemory::Adopt(size_t count, const void* source, size_t capacity, std::unique_ptr<unsigned char[]> block) {
    Require(block && count && count <= kByteLimit / sizeof(T) && count <= (byteLimit_ - bytes_) / sizeof(T),
            "legacy scene memory: invalid projected allocation");
    const auto size = count * sizeof(T);
    auto* result = reinterpret_cast<T*>(block.get());
    ranges_.push_back({reinterpret_cast<uint64_t>(result), size});
    blocks_.push_back(std::move(block));
    Require((!capacity || capacity >= count) && capacity <= SIZE_MAX / sizeof(T),
            "legacy scene memory: allocation capacity overflow");
    allocations_.push_back({source, AllocationType<T>(), &typeid(T), count, sizeof(T), (capacity ? capacity : count) * sizeof(T),
                           &EnumeratePointers<T>, {}});
    bytes_ += size;
    return result;
}
template<class T> T* LegacySceneMemory::Copy(const T* source, size_t count) {
    if (!source || !count) return nullptr;
    return Allocate<T, Init::Copy>(count, source);
}

wchar_t* LegacySceneMemory::Text(const wchar_t* source) {
    if (!source) return nullptr;
    owned_text::Allocation allocation;
    // The scene mutation gate keeps registered text alive for this copy. Do
    // not scan an untracked or retired PMX pointer looking for a terminator.
    Require(owned_text::Find(source, allocation), "legacy scene memory: unregistered text allocation");
    Require(allocation.bytes >= sizeof(wchar_t) &&
            allocation.bytes % sizeof(wchar_t) == 0 && allocation.bytes <= byteLimit_ - bytes_);
    const auto count = allocation.bytes / sizeof(wchar_t);
    Require(std::find(source, source + count, L'\0') != source + count);
    return Copy(source, count);
}

void LegacySceneMemory::Geometry(mdl::ModelRecord& out, const mdl::ModelRecord& source) {
    Require(!source.vertexCount || source.rawVertices || source.pmxVertices);
    Require(!source.indexCount || source.indices);
    Require(!source.materialCount || source.materials);
    out.vertexCount = source.vertexCount; out.indexCount = source.indexCount;
    out.materialCount = source.materialCount;
    out.rawVertices = Copy(source.rawVertices, source.vertexCount);
    out.pmxVertices = Copy(source.pmxVertices, source.vertexCount);
    out.materials = Copy(static_cast<const mdl::ModelMaterialRecord*>(source.materials), source.materialCount);

    // Both CPU arrays use four-byte records. The PMD loader fills only the
    // low half, while PMX uses all 32 bits even with a narrow GPU buffer.
    auto* indices = Allocate<std::uint32_t>(source.indexCount, source.indices);
    for (size_t i = 0; i < source.indexCount; ++i) {
        const auto index = source.pmxVertices ? static_cast<const std::uint32_t*>(source.indices)[i]
                                             : static_cast<const std::uint16_t*>(source.indices)[2 * i];
        Require(index < source.vertexCount, "legacy scene memory: mesh index outside vertex array");
        indices[i] = index;
    }
    out.indices = indices;

    // The reference swaps the native material/morph index-width positions.
    // Serialize by the public field meaning instead of memcpy'ing the header.
    static_assert(offsetof(mdl::ModelRecord, pmxRigidIndexSize) == offsetof(mdl::ModelRecord, pmxTextEncoding) + 7);
    const unsigned char header[] = {source.pmxTextEncoding, source.pmxAdditionalUvCount,
        source.pmxVertexIndexSize, source.pmxTextureIndexSize, source.pmxBoneIndexSize,
        source.pmxMaterialIndexSize, source.pmxMorphIndexSize, source.pmxRigidIndexSize};
    std::memcpy(&out.pmxTextEncoding, header, sizeof(header));
    for (size_t i = 0; i < 4; ++i) out.pmxTextBuffers[i] = Text(source.pmxTextBuffers[i]);

    Require(source.rigidCount <= kItemLimit && (!source.rigidCount || source.rigidTable),
            "legacy scene memory: invalid rigid body table");
    Require(source.jointCount <= kItemLimit && (!source.jointCount || source.jointTable),
            "legacy scene memory: invalid joint table");
    out.rigidCount = source.rigidCount;
    out.jointCount = source.jointCount;
    if (source.rigidCount) {
        auto* rigids = Allocate<mdl::RigidRecord>(source.rigidCount, source.rigidTable);
        // MMDRigidBodyData places 4-byte body_serial at +0x60 followed by
        // linear_damping..friction at +0x64..+0x70, whereas mdl::RigidRecord
        // has 8-byte void* keyData at +0x60 and linearDamping..friction at
        // +0x68..+0x74. Serialize explicitly into the exact 9.32 layout and
        // never expose live btRigidBody* or non-32-bit host pointers.
        static_assert(sizeof(mdl::RigidRecord) == 0xC0);
        static_assert(offsetof(mdl::RigidRecord, invTransform) == 0x80);
        for (size_t i = 0; i < source.rigidCount; ++i) {
            const auto& src = source.rigidTable[i];
            auto& dst = rigids[i];
            std::memcpy(dst.name, src.name, sizeof(dst.name));
            dst.jpText = Text(src.jpText);
            dst.enText = Text(src.enText);
            dst.boneIndex = src.boneIndex;
            dst.group = src.group;
            dst.noCollapse = src.noCollapse;
            dst.shape = src.shape;
            std::memcpy(dst.size, src.size, sizeof(dst.size));
            std::memcpy(dst.position, src.position, sizeof(dst.position));
            std::memcpy(dst.rotation, src.rotation, sizeof(dst.rotation));
            dst.mass = src.mass;
            dst.mode = src.mode;
            dst.kinematicFlag = src.kinematicFlag;
            dst.staticFlag = src.staticFlag;
            const auto rawKey = reinterpret_cast<std::intptr_t>(src.keyData);
            const std::int32_t bodySerial = (rawKey >= INT32_MIN && rawKey <= INT32_MAX)
                ? static_cast<std::int32_t>(rawKey) : -1;
            const float physParams[4] = {src.linearDamping, src.angularDamping, src.restitution, src.friction};
            auto* bytes = reinterpret_cast<unsigned char*>(&dst);
            std::memcpy(bytes + 0x60, &bodySerial, sizeof(bodySerial));
            std::memcpy(bytes + 0x64, physParams, sizeof(physParams));
            dst.body = nullptr;
            std::memcpy(dst.invTransform, src.invTransform, sizeof(dst.invTransform));
        }
        out.rigidTable = rigids;
    }
    if (source.jointCount) {
        auto* joints = Allocate<mdl::JointRecord>(source.jointCount, source.jointTable);
        static_assert(sizeof(mdl::JointRecord) == 0x98);
        for (size_t i = 0; i < source.jointCount; ++i) {
            const auto& src = source.jointTable[i];
            auto& dst = joints[i];
            std::memcpy(dst.name, src.name, sizeof(dst.name));
            dst.jpText = Text(src.jpText);
            dst.enText = Text(src.enText);
            dst.rigidA = src.rigidA;
            dst.rigidB = src.rigidB;
            std::memcpy(dst.position, src.position, sizeof(dst.position));
            std::memcpy(dst.rotation, src.rotation, sizeof(dst.rotation));
            std::memcpy(dst.limits, src.limits, sizeof(dst.limits));
            std::memcpy(dst.springs, src.springs, sizeof(dst.springs));
            dst.constraint = src.constraint;
            dst.radiusBound = src.radiusBound;
        }
        out.jointTable = joints;
    }
}

void LegacySceneMemory::Morphs(mdl::ModelRecord& out, const mdl::ModelRecord& source, const float* weights) {
    const auto array = [this](const auto* data, std::int64_t count) {
        Require(count >= 0 && count <= kItemLimit && (!count || data),
                "legacy scene memory: invalid morph array");
        return Copy(data, static_cast<size_t>(count));
    };
    Require(!out.morphCount || (source.morphs && weights), "legacy scene memory: missing morph metadata");
    out.morphs = Allocate<mdl::MorphRecord>(out.morphCount, &source.morphs);
    // Only the metadata is still projected from the native record. Never
    // borrow a current value as a fallback for a missing service row.
    for (size_t i = 0; i < out.morphCount; ++i) {
        auto& morph = out.morphs[i];
        Require(std::isfinite(weights[i]), "legacy model: missing or invalid morph weight");
        const auto& definition = source.morphs[i];
        MorphMetadata(morph,definition,[](auto& to, const auto& from) {
            std::memcpy(&to,&from,sizeof(to));
            return true;
        });
        morph.value = weights[i];
        morph.jpText = Text(definition.jpText); morph.enText = Text(definition.enText);
        // PMX 2.1 impulse uses the generic count for its own table. PMD and
        // PMX vertex morphs use it for vertex entries; never infer a vertex
        // allocation from the count alone.
        Require(morph.offsetCount >= 0 && morph.offsetCount <= kItemLimit,
                "legacy scene memory: invalid morph offset count");
        morph.vertexEntries = array(definition.vertexEntries, morph.type == 10 ? 0 : morph.offsetCount);
        morph.boneEntries = array(definition.boneEntries, morph.boneCount);
        morph.groupEntries = array(definition.groupEntries, morph.groupCount);
        for (size_t family = 0; family < 5; ++family)
            morph.uvEntries[family] = array(definition.uvEntries[family], morph.uvCounts[family]);
        morph.materialEntries = array(definition.materialEntries, morph.materialCount);
        // The old reserved type-9 table has no allocation path in MMS. Modern
        // flip morphs use groupEntries, and impulse2Entries owns typed records.
        Require(!definition.impulseEntries, "legacy scene memory: unknown legacy impulse allocation");
        Require(morph.type == 10 || !definition.impulse2Entries,
                "legacy scene memory: unexpected impulse allocation");
        morph.impulse2Entries = reinterpret_cast<unsigned char*>(array(
            reinterpret_cast<const pmx21::Impulse*>(definition.impulse2Entries),
            morph.type == 10 ? morph.offsetCount : 0));
    }
    out.morph0Count = source.morph0Count;
    out.morph0Table = array(source.morph0Table, source.morph0Count);
    out.boneMorphCount = source.boneMorphCount;
    out.boneMorphTable = array(source.boneMorphTable, source.boneMorphCount);
    for (size_t family = 0; family < 5; ++family) {
        out.uvMorphCounts.byFamily[family] = source.uvMorphCounts.byFamily[family];
        out.uvMorphTables.byFamily[family] = array(source.uvMorphTables.byFamily[family],
                                                  source.uvMorphCounts.byFamily[family]);
    }
    const auto& pools = source.materialMorphPools;
    const bool hasPools = pools.base || pools.additive || pools.multiplicative;
    const std::int32_t count = hasPools ? static_cast<std::int32_t>(source.materialCount) : 0;
    Require(!hasPools || source.materialCount <= kItemLimit, "legacy scene memory: invalid material morph count");
    out.materialMorphPools.base = array(pools.base, count);
    out.materialMorphPools.additive = array(pools.additive, count);
    out.materialMorphPools.multiplicative = array(pools.multiplicative, count);
    // The reference names this slot; MMS derives the count from its materials
    // instead of maintaining the old scalar. Export the actual pool extent.
    static_assert(offsetof(mdl::ModelRecord, gap6) + 4 == 0x2254);
    std::memcpy(reinterpret_cast<unsigned char*>(&out.gap6) + 4, &count, sizeof(count));
}

template<class T> T* LegacySceneMemory::Keys(const T* source, size_t capacity, size_t heads, size_t& count) {
    count = 0;
    if (!source || !heads) return nullptr;
    Require(heads <= capacity && heads <= kItemLimit);
    // Preserve slot indices and copy only reachable authored keys. Free slots
    // may contain stale links/pointers and are not part of the scene.
    std::unordered_set<size_t> seen;
    std::vector<size_t> used;
    for (size_t head = 0; head < heads; ++head) {
        size_t index = head, previous = 0;
        uint32_t frame = 0;
        for (;;) {
            Require(index < capacity && index < kItemLimit && seen.insert(index).second);
            const auto& key = source[index];
            Require(index == head || (key.previous == previous && key.frame > frame && index >= heads));
            used.push_back(index);
            count = (std::max)(count, index + 1);
            if (!key.next) break;
            previous = index;
            frame = key.frame;
            index = key.next;
        }
    }
    auto* result = Allocate<T>(count, source, capacity);
    for (auto index : used) result[index] = source[index];
    return result;
}

void LegacySceneMemory::Bones(mdl::ModelRecord& out, const mdl::ModelRecord& source,
                              const MmsLocalBonePoseV1* poses, int32_t physicsMode) {
    out.boneTable = Allocate<mdl::BoneRecord>(out.boneCount, &source.boneTable);
    for (size_t i = 0; i < out.boneCount; ++i) {
        const auto& pose = poses[i];
        Require(!pose.reserved && pose.edited == (out.bonePhysicsState ? out.bonePhysicsState[i] : 0),
                "legacy model: incomplete local pose or inconsistent edit flag");
        const bool backup = physicsMode == 3 && pose.hasRigidBody && !pose.edited;
        Require(pose.flags == (backup ? MMS_POSE_READOUT_PHYSICS : 0u),
                "legacy model: inconsistent physics readout source");
        const auto& native = source.boneTable[i];
        auto& bone = out.boneTable[i];
        BoneMetadata(bone, native, [](auto& to, const auto& from) {
            std::memcpy(&to, &from, sizeof(to));
            return true;
        });
        std::memcpy(bone.trans, pose.translation, sizeof(bone.trans));
        std::memcpy(bone.rotQuat, pose.rotation, sizeof(bone.rotQuat));
        std::memcpy(bone.ikBackup, pose.backupTranslation, sizeof(pose.backupTranslation));
        std::memcpy(bone.ikBackup+3, pose.backupRotation, sizeof(pose.backupRotation));
        bone.hasRigidBody = pose.hasRigidBody;
        bone.physicsDisabled = pose.physicsDisabled;
        bone.jpText = Text(native.jpText);
        bone.enText = Text(native.enText);
        Require(bone.ikLinkCount >= 0 && size_t(bone.ikLinkCount) <= out.boneCount);
        bone.ikLinks = Copy(native.ikLinks, bone.ikLinkCount);
    }
}

template<class Row>
uint64_t LegacySceneMemory::RegisteredKeys(mdl::ModelRecord& out, const mdl::ModelRecord& source,
    const MmsLocalPoseViewV1& pose, const LegacyMemoryCapacities& caps,
    std::vector<Row>& rows, TimelineLimits* limits) {
    constexpr bool bone = std::is_same_v<Row,MmsRegisteredBoneKeyV1>;
    static_assert(bone || std::is_same_v<Row,MmsRegisteredMorphKeyV1>);
    using Set = std::conditional_t<bone,MmsBoneKeySetV1,MmsMorphKeySetV1>;
    using Key = std::conditional_t<bone,mdl::BoneKey,mdl::MorphKey>;
    const uint32_t tracks = bone ? out.boneCount : out.morphCount;
    if (!tracks) return 0;
    const auto read = [&] {
        if constexpr (bone) return caps.readBoneKeys;
        else return caps.readMorphKeys;
    }();
    Require(read, bone ? "legacy model: missing bone key service" : "legacy model: missing morph key service");
    Set header{{sizeof(Set),1,0},pose.object,0,0,0,pose.modelSlot};
    const auto valid = [&](const Set& set) {
        if constexpr (bone) {
            if (set.boneCount != tracks) return false;
        } else if (set.morphCount != tracks) return false;
        return set.h.size == sizeof(set) && set.h.major == 1 && !set.h.minor &&
            set.object.id.lo == pose.object.id.lo && set.object.id.hi == pose.object.id.hi &&
            set.object.generation == pose.object.generation && set.modelSlot == pose.modelSlot &&
            set.projectEpoch == pose.projectEpoch && set.sceneRevision == pose.sceneRevision &&
            set.frame == pose.frame && set.poolGeneration && set.keyCount >= tracks &&
            set.keyCount <= set.slotCount && set.slotCount <= set.capacity &&
            set.capacity <= INT32_MAX && set.slotCount <= kItemLimit &&
            set.slotCount <= (byteLimit_ - bytes_) / sizeof(Key);
    };
    Require(read(caps.marksContext,&header,nullptr,0) == MMS_OK && valid(header),
            bone ? "legacy model: inconsistent bone key header" : "legacy model: inconsistent morph key header");
    if (rows.size() < header.keyCount) rows.resize(header.keyCount);
    for (uint32_t n = 0; n < header.keyCount; ++n) rows[n].reserved[0] = UINT8_MAX;
    Set copy{{sizeof(Set),1,0},pose.object,0,0,0,pose.modelSlot};
    Require(read(caps.marksContext,&copy,rows.data(),header.keyCount) == MMS_OK &&
            valid(copy) && copy.poolGeneration == header.poolGeneration && copy.capacity == header.capacity &&
            copy.keyCount == header.keyCount && copy.slotCount == header.slotCount,
            bone ? "legacy model: stale bone key sample" : "legacy model: stale morph key sample");
    if constexpr (bone) {
        auto& binding = boneSources_[pose.modelSlot];
        binding.keys = copy;
        binding.keyAllocation = allocations_.size();
    } else {
        auto& binding = morphSources_[pose.modelSlot];
        binding.keys = copy;
        binding.keyAllocation = allocations_.size();
    }
    // Cache identity is private and scoped to the model and key type.
    // Only the isolated array is reachable by a legacy callback.
    auto* keys = Allocate<Key>(copy.slotCount,&source,copy.capacity);
    uint32_t n = 0, used = 0;
    for (uint32_t track = 0; track < tracks; ++track) {
        uint32_t slot = track, previous = 0, frame = 0;
        do {
            Require(n < copy.keyCount && slot < copy.slotCount);
            const auto& row = rows[n++];
            auto& key = keys[slot];
            Require(row.slot == slot && !row.reserved[0] && !row.reserved[1] &&
                    (!row.next || (row.next >= tracks && row.next < copy.slotCount)));
            // Non-root frames are positive, so an initialized slot detects
            // a second chain attempting to claim the same destination.
            Require(slot == track || (slot >= tracks && !key.frame &&
                row.previous == previous && row.frame > frame));
            key.frame = row.frame;
            key.previous = row.previous;
            key.next = row.next;
            key.allocated = row.selected;
            if constexpr (bone) {
                Require(row.boneIndex == track);
                std::memcpy(key.position,row.translation,sizeof(key.position));
                std::memcpy(key.rotation,row.rotation,sizeof(key.rotation));
                std::memcpy(key.interpolation,row.interpolation,sizeof(key.interpolation));
                key.physicsDisabled = row.physicsDisabled;
                if (slot < sizeof(out.keyVisitMap)) out.keyVisitMap[slot] = 1;
            } else {
                Require(row.morphIndex == track && !row.reserved[2] && std::isfinite(row.weight));
                key.value = row.weight;
            }
            used = (std::max)(used,slot+1);
            previous = slot;
            frame = row.frame;
            slot = row.next;
        } while (slot);
    }
    Require(n == copy.keyCount && used == copy.slotCount);
    if constexpr (bone) out.boneKeys = keys;
    else out.morphKeys = keys;
    if (limits) limits->tracks[bone ? MMS_TIMELINE_BONE : MMS_TIMELINE_MORPH] = used;
    return copy.poolGeneration;
}

struct LegacySceneMemory::DisplayScratch {
    std::vector<MmsRegisteredDisplayKeyV1> rows;
    std::vector<uint8_t> ik;
    std::vector<MmsDisplayParentV1> parents;
};

MmsDisplayKeySetV1 LegacySceneMemory::RegisteredDisplayKeys(mdl::ModelRecord& out, const MmsLocalPoseViewV1& pose,
        const LegacyMemoryCapacities& caps, DisplayScratch& scratch, TimelineLimits* limits) {
    const auto read = caps.readDisplayKeys;
    const auto valid = [&](const MmsDisplayKeySetV1& sample) {
        return sample.h.size == sizeof(sample) && sample.h.major == 1 && !sample.h.minor && !sample.reserved &&
            sample.object.id.lo == pose.object.id.lo && sample.object.id.hi == pose.object.id.hi &&
            sample.object.generation == pose.object.generation && sample.modelSlot == pose.modelSlot &&
            sample.projectEpoch == pose.projectEpoch && sample.sceneRevision == pose.sceneRevision &&
            sample.frame == pose.frame && sample.ikCount == out.ikChainCount && sample.parentCount == out.boneOrderCount;
    };
    MmsDisplayKeySetV1 header{{sizeof(header),1,0},pose.object};
    header.modelSlot = pose.modelSlot;
    Require(read && read(caps.marksContext,&header,nullptr,0,nullptr,0,nullptr,0) == MMS_OK && valid(header),
            "legacy model: unavailable or inconsistent display key header");
    if (!header.keyCount) {
        Require(!header.poolGeneration && !header.slotCount && !header.capacity, "legacy model: inconsistent empty display pool");
        return header;
    }
    Require(header.poolGeneration && header.keyCount <= header.slotCount && header.slotCount <= header.capacity &&
            header.capacity <= INT32_MAX && header.slotCount <= kItemLimit, "legacy model: invalid display pool extent");
    // Check dense service spans before narrowing their lengths or allocating
    // scratch. A sparse pool can require a much larger private slot table.
    const auto ikSize = uint64_t(header.ikCount) * header.keyCount;
    const auto parentSize = uint64_t(header.parentCount) * header.keyCount;
    const auto scratchBytes = uint64_t(header.keyCount) * sizeof(MmsRegisteredDisplayKeyV1) +
        ikSize + parentSize * sizeof(MmsDisplayParentV1);
    Require(ikSize <= UINT32_MAX && parentSize <= UINT32_MAX &&
            scratchBytes + uint64_t(header.slotCount) * sizeof(mdl::DisplayKey) <= byteLimit_ - bytes_,
            "legacy model: display key read exceeds snapshot budget");
    scratch.rows.resize(header.keyCount);
    for (auto& row : scratch.rows) row.reserved = UINT8_MAX;
    scratch.ik.assign(size_t(ikSize), 0);
    scratch.parents.assign(size_t(parentSize), MmsDisplayParentV1{});
    MmsDisplayKeySetV1 copy{{sizeof(copy),1,0},pose.object};
    copy.modelSlot = pose.modelSlot;
    Require(read(caps.marksContext,&copy,scratch.rows.data(),header.keyCount,
                 ikSize ? scratch.ik.data() : nullptr,uint32_t(ikSize),
                 parentSize ? scratch.parents.data() : nullptr,uint32_t(parentSize)) == MMS_OK &&
            valid(copy) && copy.poolGeneration == header.poolGeneration && copy.capacity == header.capacity &&
            copy.keyCount == header.keyCount && copy.slotCount == header.slotCount,
            "legacy model: stale display key sample");

    // Opaque cache tokens belong to the adapter. The model identity and
    // display generation are checked independently when refreshing a view.
    static const uint8_t tokens[255]{};
    const auto* token = &tokens[pose.modelSlot];
    auto* keys = Allocate<mdl::DisplayKey>(copy.slotCount,token,copy.capacity);
    const auto allowed = (copy.ikCount ? MMS_DISPLAY_KEY_HAS_IK : 0u) |
                         (copy.parentCount ? MMS_DISPLAY_KEY_HAS_PARENTS : 0u);
    uint32_t used = 0, slot = 0, previous = 0, frame = 0;
    for (uint32_t n = 0; n < copy.keyCount; ++n) {
        const auto& row = scratch.rows[n];
        Require(row.slot == slot && slot < copy.slotCount && !row.reserved && !(row.flags & ~allowed) &&
                row.next < copy.slotCount && bool(row.next) == (n+1 < copy.keyCount) &&
                row.frame <= uint32_t(frame_limits::maximum) &&
                (!n ? !row.frame && row.previous < copy.capacity :
                    slot && !keys[slot].frame && row.previous == previous && row.frame > frame),
                "legacy model: incomplete or invalid display chain");
        auto& key = keys[slot];
        key.frame = row.frame;
        key.previous = row.previous;
        key.next = row.next;
        key.visible = row.visible;
        key.allocated = row.selected;
        if (copy.ikCount) {
            const auto* values = scratch.ik.data() + size_t(n) * copy.ikCount;
            if (row.flags & MMS_DISPLAY_KEY_HAS_IK) {
                key.ikStates = Allocate<uint8_t>(copy.ikCount,token);
                allocations_.back().displaySlot = slot;
                std::memcpy(key.ikStates,values,copy.ikCount);
            } else {
                Require(std::all_of(values,values + copy.ikCount,[](uint8_t value) { return !value; }),
                        "legacy model: data in absent IK column");
            }
        }
        if (copy.parentCount) {
            const auto* values = scratch.parents.data() + size_t(n) * copy.parentCount;
            if (row.flags & MMS_DISPLAY_KEY_HAS_PARENTS) {
                key.selectorStates = Allocate<mdl::BoneReference>(copy.parentCount,token);
                allocations_.back().displaySlot = slot;
                for (uint32_t i = 0; i < copy.parentCount; ++i)
                    key.selectorStates[i] = {values[i].modelIndex,values[i].boneIndex};
            } else {
                Require(std::all_of(values,values + copy.parentCount,[](const MmsDisplayParentV1& value) {
                    return !value.modelIndex && !value.boneIndex;
                }), "legacy model: data in absent display parent column");
            }
        }
        used = (std::max)(used,slot+1);
        previous = slot;
        frame = row.frame;
        slot = row.next;
    }
    Require(used == copy.slotCount, "legacy model: inconsistent display slot count");
    out.displayKeys = keys;
    if (limits) limits->tracks[MMS_TIMELINE_DISPLAY] = used;
    return copy;
}

void LegacySceneMemory::ProjectTrackStates(mdl::ModelRecord& out, const MmsLocalPoseViewV1& pose,
        const LegacyMemoryCapacities& caps, std::vector<MmsPoseTrackStateV1>& rows, uint64_t displayPoolGeneration) {
    // Both counts have already been bounded by the model marks read. Poison
    // reused rows so that a short successful copy cannot borrow another model.
    const uint32_t count = out.boneCount + out.morphCount;
    if (rows.size() < count) rows.resize(count);
    for (uint32_t i = 0; i < count; ++i) rows[i].reserved[0] = UINT8_MAX;
    MmsPoseTrackViewV1 sample{{sizeof(sample),1,0}, pose.object};
    sample.modelSlot = pose.modelSlot;
    const uint32_t allowed =
        (out.boneCount ? MMS_POSE_HAS_BONE_CURSORS | MMS_POSE_HAS_BONE_ACTIVE : 0u) |
        (out.morphCount ? MMS_POSE_HAS_MORPH_CURSORS | MMS_POSE_HAS_MORPH_ACTIVE : 0u);
    Require(caps.readTrackStates &&
            caps.readTrackStates(caps.marksContext,&sample,count ? rows.data() : nullptr,count) == MMS_OK &&
            sample.h.size == sizeof(sample) && sample.h.major == 1 && !sample.h.minor && !sample.reserved && !sample.reserved2 &&
            sample.object.id.lo == pose.object.id.lo && sample.object.id.hi == pose.object.id.hi &&
            sample.object.generation == pose.object.generation && sample.modelSlot == pose.modelSlot &&
            sample.projectEpoch == pose.projectEpoch && sample.sceneRevision == pose.sceneRevision &&
            !sample.display.reserved[0] && !sample.display.reserved[1] && !sample.display.reserved[2] &&
            sample.frame == pose.frame && sample.boneCount == out.boneCount && sample.morphCount == out.morphCount &&
            sample.bonePoolGeneration == boneSources_[pose.modelSlot].keys.poolGeneration &&
            sample.displayPoolGeneration == displayPoolGeneration &&
            sample.morphPoolGeneration == morphSources_[pose.modelSlot].keys.poolGeneration && !(sample.flags & ~allowed),
            "legacy model: unavailable or inconsistent playback tracks");
    out.displayKeyCursor = sample.display.cursor;
    out.displayTrackActive = sample.display.active;
    out.searchCursor = sample.keyframeSlotCursor;

    // Private tokens only identify a slot. ModelOwner also checks the object,
    // project and respective pool before reusing an address across refreshes.
    static const uint8_t slots[255]{};
    const auto* token = &slots[pose.modelSlot];
    if (sample.flags & MMS_POSE_HAS_BONE_CURSORS)
        out.boneKeyCursors = reinterpret_cast<uint32_t*>(Allocate<ProjectedBoneCursor>(out.boneCount, token));
    if (sample.flags & MMS_POSE_HAS_BONE_ACTIVE)
        out.boneTrackActive = reinterpret_cast<uint8_t*>(Allocate<ProjectedBoneActive>(out.boneCount, token));
    if (sample.flags & MMS_POSE_HAS_MORPH_CURSORS)
        out.morphKeyCursors = reinterpret_cast<uint32_t*>(Allocate<ProjectedMorphCursor>(out.morphCount, token));
    if (sample.flags & MMS_POSE_HAS_MORPH_ACTIVE)
        out.morphTrackActive = reinterpret_cast<uint8_t*>(Allocate<ProjectedMorphActive>(out.morphCount, token));
    const auto copy = [&](uint32_t first, uint32_t length, uint32_t* cursors, uint8_t* active) {
        for (uint32_t i = 0; i < length; ++i) {
            const auto& row = rows[first+i];
            Require(!row.reserved[0] && !row.reserved[1] && !row.reserved[2] &&
                    (cursors || !row.cursor) && (active || !row.active),
                    "legacy model: incomplete or inconsistent playback row");
            // An inactive track can keep an old slot. Never follow a cursor.
            if (cursors) cursors[i] = row.cursor;
            if (active) active[i] = row.active;
        }
    };
    copy(0, out.boneCount, out.boneKeyCursors, out.boneTrackActive);
    copy(out.boneCount, out.morphCount, out.morphKeyCursors, out.morphTrackActive);
}

mdl::ModelRecord* LegacySceneMemory::Model(const mdl::ModelRecord& source, const MmsModelMarksV1& sample,
                                           TimelineLimits* limits, bool projectRows) {
    Require(source.ikChainCount <= sample.boneCount && source.boneOrderCount <= sample.boneCount + 1);
    auto* out = Allocate<mdl::ModelRecord>(1, &source);
    out->boneCount = sample.boneCount;
    out->morphCount = sample.morphCount;
    // Names are 50-byte legacy fields; the native declaration splits their
    // tail into padding, which still contains the rest of a long model name.
    std::memcpy(out->name, source.name, 50);
    std::memcpy(out->nameEn, source.nameEn, 50);
#define FIELD(name) std::memcpy(&out->name, &source.name, sizeof(out->name))
    FIELD(path); FIELD(comment); FIELD(commentEn);
    // Preserve the native directory and all ten fixed-width PMD names.
    // A name may fill its entire 100-byte slot without a terminating NUL.
    FIELD(modelDirectory); FIELD(pmdToonFileNames);
    FIELD(ikChainCount);
    if (!projectRows) {
        FIELD(boneListSelLine); FIELD(boneListRowType); FIELD(boneListRowRecord); FIELD(boneListRows); FIELD(boneListPos);
    }
    FIELD(maxFrame); FIELD(loadComplete); FIELD(displayState);
    FIELD(comboSelIndex); FIELD(comboSelIndex2);
    FIELD(undoState); FIELD(undoDirty); FIELD(redoDirty); FIELD(postLoadFlag2);
    FIELD(edgeScale); FIELD(physicsFlags); FIELD(toonFlag); FIELD(toonShared);
    FIELD(standardBonePositions); FIELD(lightDir); FIELD(legIkXOffset);
    FIELD(matMisc); FIELD(openniVersion); FIELD(physicsMode);
    FIELD(boneOrderCount); FIELD(centerBone); FIELD(frameRegistrationSelection);
    FIELD(displayKeyCursor); FIELD(displayTrackActive); FIELD(searchCursor); FIELD(displayRootBone);
    FIELD(localTransforms); FIELD(poseHistory); FIELD(maxBoneLayer);
#undef FIELD
    if (geometry_) Geometry(*out, source);
    Require(!out->boneCount || source.boneTable);
    if (projectRows) {
        // Derive only the active editor's links. Stable, field-specific
        // allocation identities keep detached views independent across switches.
        std::fill_n(out->boneListRowRecord, std::size(out->boneListRowRecord), -999);
        if (limits) {
            out->boneKeyIndices = reinterpret_cast<uint32_t*>(Allocate<ProjectedKeyIndex>(out->boneCount, &source.boneKeyIndices));
            out->morphKeyIndices = reinterpret_cast<uint32_t*>(Allocate<ProjectedKeyIndex>(out->morphCount, &source.morphKeyIndices));
        }
    } else {
        out->boneKeyIndices = Copy(source.boneKeyIndices, out->boneCount);
        out->morphKeyIndices = Copy(source.morphKeyIndices, out->morphCount);
    }
    out->ikChains = Copy(source.ikChains, source.ikChainCount);
    if (out->ikChains) for (size_t i = 0; i < source.ikChainCount; ++i) {
        auto& chain = out->ikChains[i];
        Require(chain.linkCount <= source.boneCount && (!chain.linkCount || chain.links));
        chain.links = Copy(chain.links, chain.linkCount);
    }
    out->boneOrderTable = Copy(static_cast<const mdl::BoneOrderEntry*>(source.boneOrderTable), source.boneOrderCount);
    return out;
}

mdl::AccessoryRecord* LegacySceneMemory::Accessory(const mdl::AccessoryRecord& source) {
    Require(source.materialCount <= kItemLimit && (!source.materialCount || source.materials),
            "legacy scene memory: invalid accessory materials");
    auto* out = Allocate<mdl::AccessoryRecord>(1, &source);
    const auto allocation = allocations_.size() - 1;
    // Copy CPU fields explicitly: a live ID3DXMesh is neither an owned memory
    // record nor usable by an external snapshot reader. Its bridge is separate.
#define FIELD(name) std::memcpy(&out->name, &source.name, sizeof(out->name))
    FIELD(directory); FIELD(position); FIELD(rotation); FIELD(scale);
    FIELD(parentModel); FIELD(parentBone); FIELD(name); FIELD(sourcePath);
    FIELD(additiveBlend); FIELD(opacity); FIELD(materialCount);
    FIELD(currentMaterial);
#undef FIELD
    out->visible = source.visible != 0;
    out->shadowEnabled = source.shadowEnabled != 0;
    out->materials = Copy(static_cast<const D3DMATERIAL9*>(source.materials), source.materialCount);
    out->textureTypes = Copy(source.textureTypes, source.materialCount);
    // Preserve the actual host allocation (two UTF-16[512] lanes per material).
    // The reference declares void* and describes shorter lanes in a comment;
    // do not truncate long names or assert that disputed stride is verified.
    out->texturePaths = Copy(source.texturePaths, source.materialCount);
    if (accessoryMeshes_ && source.mesh) {
        std::shared_ptr<MeshResource> resource;
        for (const auto& existing : meshes_)
            if (existing->sourceIdentity == reinterpret_cast<uintptr_t>(source.mesh)) resource = existing;
        if (!resource) {
            resource = std::make_shared<MeshResource>();
            resource->sourceIdentity = reinterpret_cast<uintptr_t>(source.mesh);
            auto& mesh = *static_cast<ID3DXMesh*>(source.mesh);
            resource->source = RetainLegacyAccessoryMesh(mesh);
            const auto available = (byteLimit_ - bytes_) / 3;
            resource->image = std::make_shared<LegacyMeshImage>(LegacyMeshImage::Capture(mesh, available));
            resource->baseline = CloneLegacyAccessoryMesh(mesh, available);
            resource->current = CloneLegacyAccessoryMesh(mesh, available);
            // Payload budget includes CPU evidence and two private copies;
            // driver allocation overhead is not represented by image byte size.
            bytes_ += 3 * resource->image->Bytes();
            meshes_.push_back(resource);
        }
        resource->allocations.push_back(allocation);
        out->mesh = resource->current.get();
    }
    return out;
}

#include "legacy_timeline_projection.inc"

void LegacySceneMemory::ProjectDragLists(const MMDAppState& source, const MmsTimelineKeyV1* rows) {
    SelectionBand bands[8]{};
    const auto visit = [&](auto emit) {
        if (rows) {
            // The service includes off-screen selections and the original
            // frame even when the private pool already shows a preview.
            for (uint32_t i = 0; i < timeline_.keyCount; ++i) {
                const auto& row = rows[i];
                if ((row.flags & MMS_TIMELINE_SELECTED) && !(row.flags & MMS_TIMELINE_REPEAT))
                    emit(row.kind, int(row.slot), row.kind == MMS_TIMELINE_ACCESSORY ? int(row.ownerSlot) : -1, row.frame);
            }
            return;
        }
        // Source-layout fixtures without a service have only the copied chains.
        const auto track = [&](unsigned band, const auto* keys, size_t heads, auto mark, int object = -1) {
            if (!keys) return;
            for (size_t head = 0; head < heads; ++head) {
                size_t index = head;
                do {
                    const auto& key = keys[index];
                    if (key.*mark) emit(band, static_cast<int>(index), object, key.frame);
                    index = key.next;
                } while (index);
            }
        };
        if (source.optflag[0]) {
            track(0, static_cast<const mdl::CameraKey*>(root_->cameraKeyTrack), 1, &mdl::CameraKey::selected);
            track(1, static_cast<const mdl::LightKey*>(root_->lightKeyTrack), 1, &mdl::LightKey::selected);
            track(2, static_cast<const mdl::SelfShadowKey*>(root_->selfShadowKeyTrack), 1, &mdl::SelfShadowKey::selected);
            track(3, static_cast<const mdl::GravityKey*>(root_->gravityKeyTrack), 1, &mdl::GravityKey::selected);
            for (int i = 0; i < 255; ++i)
                track(4, static_cast<const mdl::AccessoryKey*>(root_->accKeyTracks[i]), 1, &mdl::AccessoryKey::selected, i);
        } else if (source.slotIdx < 255) {
            const auto* model = static_cast<const mdl::ModelRecord*>(root_->modelSlots[source.slotIdx]);
            if (!model) return;
            track(5, model->boneKeys, model->boneCount, &mdl::BoneKey::allocated);
            track(6, model->morphKeys, model->morphCount, &mdl::MorphKey::allocated);
            track(7, model->displayKeys, 1, &mdl::DisplayKey::allocated);
        }
    };
    // Reserve exactly the published extents. The source slot is a stable
    // identity only; its bytes never supply a count or an address.
    visit([&](unsigned band, int, int, uint32_t frame) {
        Require(frame <= INT32_MAX && bands[band].count < INT32_MAX, "legacy selection outside signed range");
        ++bands[band].count;
    });
    size_t filled[8]{};
    for (unsigned i = 0; i < 8; ++i)
        bands[i].list = Allocate<SelectionRecord>(bands[i].count, &source.timelineSelectionSlots[2 * i]);
    visit([&](unsigned band, int index, int object, uint32_t frame) {
        auto& row = bands[band].list[filled[band]++];
        if (object < 0) row.key = index;
        else { row.objectKey = index; row.object = object; }
        row.frame = static_cast<int32_t>(frame);
    });
    for (auto& band : bands) {
        if (band.count < 2) continue;
        if (&band == &bands[MMS_TIMELINE_ACCESSORY]) {
            // The original builds the list by owner slot and sorts on the
            // frame alone. Its CRT also permutes equal-frame records.
            std::qsort(band.list, band.count, sizeof(SelectionRecord), [](const void* lhs, const void* rhs) {
                const auto a = static_cast<const SelectionRecord*>(lhs)->frame;
                const auto b = static_cast<const SelectionRecord*>(rhs)->frame;
                return int(a > b) - int(a < b);
            });
            continue;
        }
        const auto less = [](const SelectionRecord& a, const SelectionRecord& b) {
            return std::tie(a.frame, a.key, a.objectKey, a.object) < std::tie(b.frame, b.key, b.objectKey, b.object);
        };
        if (!std::is_sorted(band.list, band.list + band.count, less))
            std::sort(band.list, band.list + band.count, less);
    }
    std::memcpy(reinterpret_cast<unsigned char*>(root_) + selectionOffset, bands, sizeof(bands));
}

void LegacySceneMemory::CollectPointers() {
    std::unordered_set<uint64_t> starts;
    for (const auto& range : ranges_) starts.insert(range.address);
    std::unordered_map<const void*, const void*> resources;
    for (const auto& mesh : meshes_) for (const auto allocation : mesh->allocations)
        resources.emplace(blocks_.at(allocation).get() + offsetof(mdl::AccessoryRecord, mesh), mesh->current.get());
    for (size_t i = 0; i < allocations_.size(); ++i) {
        struct Context { Allocation* allocation; MmsLegacyMemoryRangeV1 range; const std::unordered_set<uint64_t>* starts;
            const std::unordered_map<const void*, const void*>* resources; };
        allocations_[i].pointers.clear();
        Context context{&allocations_[i], ranges_[i], &starts, &resources};
        allocations_[i].enumerate(blocks_[i].get(), allocations_[i].count, &context, [](void* opaque, void* field) {
            auto& context = *static_cast<Context*>(opaque);
            const auto address = reinterpret_cast<uint64_t>(field);
            Require(context.range.byteSize >= sizeof(void*) && address >= context.range.address &&
                    address - context.range.address <= context.range.byteSize - sizeof(void*),
                    "legacy scene memory: pointer field outside allocation");
            uint64_t target = 0; std::memcpy(&target, field, sizeof(target));
            const auto resource = context.resources->find(field);
            if (resource != context.resources->end()) {
                Require(target == reinterpret_cast<uint64_t>(resource->second), "legacy scene memory: changed resource identity");
                return; // COM resource is separately owned, never a relocatable CPU range.
            }
            if (!target) return;
            Require(context.starts->count(target) != 0, "legacy scene memory: unowned pointer in published graph");
            context.allocation->pointers.push_back(static_cast<size_t>(address - context.range.address));
        });
    }
}

LegacySceneMemory::LegacySceneMemory(const MMDAppState& source, const LegacyMemoryCapacities& caps,
                                   uint64_t generation, uint64_t revision, bool geometry,
                                   const D3DLIGHT9* sceneLight, bool accessoryMeshes,
                                   EditorFlagsProjector editorFlags, LegacyMmdLayout layout, MmsTimelineApiV1 timeline)
    : layout_(layout), byteLimit_(geometry ? 4 * kByteLimit : kByteLimit), geometry_(geometry), accessoryMeshes_(accessoryMeshes) {
    static_assert(sizeof(void*) == 8, "MMD 9.32 memory contract is x64");
    lightSource_ = sceneLight; lightIdentity_ = caps.lightIdentity;
    std::memcpy(lightColor_.data(), source.lightColor, sizeof(source.lightColor));
    root_ = Allocate<MMDAppState>(1, &source);
    root_->slotIdx = source.slotIdx;
    if (!timeline.readView) root_->editMode = source.editMode;
    root_->currentFrame = source.currentFrame;
    if (!timeline.readView) root_->timelineStartFrame = source.timelineStartFrame;
    // Project audited UTF-16 path fields and fixed-size arrays at exact
    // layout-translated offsets (9.26 shifts >= 0xA16E8 by -8; 9.32 is identity).
    {
        const auto copyWide = [&](size_t destOffset, const wchar_t* src, size_t cap) {
            const size_t length = wcsnlen_s(src, cap - 1);
            std::memcpy(reinterpret_cast<unsigned char*>(root_) + layout.Offset(destOffset),
                        src, length * sizeof(wchar_t));
        };
        static_assert(sizeof(source.exeDir) == 256 * sizeof(wchar_t));
        static_assert(sizeof(source.envFileName) == 256 * sizeof(wchar_t));
        static_assert(sizeof(source.dirModel) == 1000 * sizeof(wchar_t));
        copyWide(0x000D8, source.wavPath, 256);
        copyWide(0x9F0B8, source.aviBackgroundPath, 256);
        copyWide(offsetof(MMDAppState, pictureBackgroundPath), source.pictureBackgroundPath, 256);
        copyWide(0xA16EE, source.exeDir, 256);
        copyWide(0xA1924, source.envFileName, 256);
        copyWide(0xA1E1C, source.dirModel, 1000);
        copyWide(0xA25EC, source.dirUser, 1000);
        copyWide(0xA2DBC, source.dirAccs, 1000);
        copyWide(0xA358C, source.dirMotion, 1000);
        copyWide(0xA3D5C, source.dirPose, 1000);
        copyWide(0xA452C, source.dirWave, 1000);
        copyWide(0xA4CFC, source.dirBg, 1000);
        // Copy audited fixed-size non-pointer arrays/structs at layout-translated offsets.
        auto* rootBytes = reinterpret_cast<unsigned char*>(root_);
        std::memcpy(rootBytes + layout.Offset(offsetof(MMDAppState, toonEdgeTable)), source.toonEdgeTable, sizeof(source.toonEdgeTable));
        std::memcpy(rootBytes + layout.Offset(0xA140C), source.cameraAttachmentBasis, sizeof(source.cameraAttachmentBasis));
        std::memcpy(rootBytes + layout.Offset(offsetof(MMDAppState, logFont)), source.logFont, sizeof(source.logFont));
        static_assert(offsetof(MMDAppState, menuKeyState) + sizeof(source.menuKeyState) - offsetof(MMDAppState, upKeyState) == 45 * sizeof(std::int32_t));
        std::memcpy(rootBytes + layout.Offset(0x00018), &source.upKeyState, 45 * sizeof(std::int32_t));
        std::memcpy(rootBytes + layout.Offset(0xA1500), source.buf656632, sizeof(source.buf656632));
        const uint32_t uiColor0 = static_cast<uint32_t>(source.uiTextRed) |
            (static_cast<uint32_t>(source.uiTextGreen) << 8) |
            (static_cast<uint32_t>(source.uiTextBlue) << 16);
        std::memcpy(rootBytes + layout.Offset(0xA15DC), &uiColor0, sizeof(uiColor0));
        std::memcpy(rootBytes + layout.Offset(0xA15E0), source.themeColors, sizeof(source.themeColors));
        const uint64_t timeMs = static_cast<uint64_t>(source.timeNowLow) |
            (static_cast<uint64_t>(source.timeNowHigh) << 32);
        std::memcpy(rootBytes + layout.Offset(0xA1BB8), &timeMs, sizeof(timeMs));
        std::memcpy(rootBytes + layout.Offset(0x9E4F4), &source.copiedBoneCount, sizeof(source.copiedBoneCount));
        std::memcpy(rootBytes + layout.Offset(0x9E4F8), &source.clipboardCounts, sizeof(source.clipboardCounts));
        const int64_t recordTimeBaseMs = static_cast<int64_t>(
            static_cast<uint64_t>(source.playbackClockAnchorLow) |
            (static_cast<uint64_t>(source.playbackClockAnchorHigh) << 32));
        std::memcpy(rootBytes + layout.Offset(0x9FCB0), &recordTimeBaseMs, sizeof(recordTimeBaseMs));
        for (size_t i = 0; i < 7; ++i) {
            const bool enabled = source.playbackEnabledSnapshot[i] != 0;
            std::memcpy(rootBytes + layout.Offset(0x9FA6B + i), &enabled, sizeof(enabled));
        }
        std::memcpy(rootBytes + layout.Offset(0x9FD78), source.recentFile0, sizeof(source.recentFile0));
        std::memcpy(rootBytes + layout.Offset(0x9FE78), source.recentFile1, sizeof(source.recentFile1));
        std::memcpy(rootBytes + layout.Offset(0x9FF78), source.recentFile2, sizeof(source.recentFile2));
        static_assert(sizeof(source.customColorTable) + sizeof(source.pad209) == 16 * sizeof(std::uint32_t));
        std::memcpy(rootBytes + layout.Offset(0xA1114), source.customColorTable, sizeof(source.customColorTable));
        std::memcpy(rootBytes + layout.Offset(0xA1114) + sizeof(source.customColorTable), &source.pad209, sizeof(source.pad209));
        std::memcpy(rootBytes + layout.Offset(0xA122B), source.sjisOut, sizeof(source.sjisOut));
        std::memcpy(rootBytes + layout.Offset(0xA54D9), source.statusText, sizeof(source.statusText));
        SCROLLINFO listScroll{};
        listScroll.cbSize = static_cast<UINT>(source.scrollCbSize);
        listScroll.fMask = static_cast<UINT>(source.scrollFMask);
        listScroll.nMin = source.scrollNMin;
        listScroll.nMax = source.scrollNMax;
        listScroll.nPage = static_cast<UINT>(source.scrollNPage);
        listScroll.nPos = source.scrollNPos;
        std::memcpy(rootBytes + layout.Offset(0x01414), &listScroll, sizeof(listScroll));
        SCROLLINFO frameScroll{};
        frameScroll.cbSize = sizeof(SCROLLINFO);
        frameScroll.nPage = static_cast<UINT>(source.timelineScrollNPage);
        frameScroll.nPos = source.timelineScrollNPos;
        std::memcpy(rootBytes + layout.Offset(0x01430), &frameScroll, sizeof(frameScroll));
        D3DMATERIAL9 uiMaterial{};
        uiMaterial.Diffuse.a = source.projectedShadowDiffuseAlpha;
        uiMaterial.Ambient.r = source.projectedShadowAmbientIntensity;
        uiMaterial.Ambient.g = source.projectedShadowAmbientG;
        uiMaterial.Ambient.b = source.projectedShadowAmbientB;
        uiMaterial.Ambient.a = source.projectedShadowAmbientA;
        uiMaterial.Specular.a = source.projectedShadowSpecularAlpha;
        std::memcpy(rootBytes + layout.Offset(0xA1D78), &uiMaterial, sizeof(uiMaterial));
        std::memcpy(rootBytes + layout.Offset(0xA16C8), &source.hwnd, sizeof(source.hwnd));
        std::memcpy(rootBytes + layout.Offset(0xA1DC0), &source.recordingWindow, sizeof(source.recordingWindow));
        std::memcpy(rootBytes + layout.Offset(0xA1DE0), &source.floatingWindow, sizeof(source.floatingWindow));
        const auto& m = caps.mirrors;
        // The x64 app stores HINSTANCE outside MMDAppState. Legacy windows
        // need the real module handle at +0, immediately before mouse X.
        static_assert(sizeof(m.mainModule) == 0x008);
        std::memcpy(rootBytes, &m.mainModule, sizeof(m.mainModule));
        if (m.aviOutputPath) copyWide(0x9FA98, m.aviOutputPath, 256);
        if (m.captureSavePath) copyWide(0xA0098, m.captureSavePath, 256);
        if (m.pathWorkspace) {
            copyWide(0xA02A0, m.pathWorkspace->projectDirectory, 256);
            copyWide(0xA04A0, m.pathWorkspace->executableDirectory, 256);
            copyWide(0xA06A0, reinterpret_cast<const wchar_t*>(m.pathWorkspace->scratch), 1000);
            copyWide(0xA0E70, m.pathWorkspace->resolvedPath, 256);
        }
        if (m.lightViewProjection)
            std::memcpy(rootBytes + layout.Offset(0xA1158), m.lightViewProjection, sizeof(D3DMATRIX));
        if (m.worldViewProjection)
            std::memcpy(rootBytes + layout.Offset(0xA1198), m.worldViewProjection, sizeof(D3DMATRIX));
        if (m.savedPlacement)
            std::memcpy(rootBytes + layout.Offset(0xA11F0), m.savedPlacement, sizeof(WINDOWPLACEMENT));
        std::memcpy(rootBytes + layout.Offset(0xA15C8), m.timelineRange, sizeof(m.timelineRange));
        const bool opDirty = m.accessoryApplyGate != 0;
        std::memcpy(rootBytes + layout.Offset(0xA166C), &opDirty, sizeof(opDirty));
        if (m.viewRotationTransform)
            std::memcpy(rootBytes + layout.Offset(0xA1680), m.viewRotationTransform, sizeof(D3DMATRIX));
        std::memcpy(rootBytes + layout.Offset(0xA1914), &m.frameRangeStartFrame, sizeof(m.frameRangeStartFrame));
        std::memcpy(rootBytes + layout.Offset(0xA1918), &m.morphFrameShift, sizeof(m.morphFrameShift));
        std::memcpy(rootBytes + layout.Offset(0xA191C), &m.blinkStartFrame, sizeof(m.blinkStartFrame));
        std::memcpy(rootBytes + layout.Offset(0xA1920), &m.blinkEndFrame, sizeof(m.blinkEndFrame));
        std::memcpy(rootBytes + layout.Offset(0xA1B60), m.rotationDialogTemp, sizeof(m.rotationDialogTemp));
        std::memcpy(rootBytes + layout.Offset(0xA1BA8), m.modelEdgeComboCursor, sizeof(m.modelEdgeComboCursor));
        std::memcpy(rootBytes + layout.Offset(0xA1D6C), &m.aviCodecSelection, sizeof(m.aviCodecSelection));
    }
    // The reference and host have equal total size, but padding differs inside
    // the camera block. Serialize audited scalar destinations individually;
    // copying the host block would silently shift fields and expose pointers.
#define MMS_LEGACY_ROOT_FIELD(reference, native, destinationOffset, type) \
    { \
        static_assert(destinationOffset + sizeof(type) <= sizeof(MMDAppState)); \
        if ((!timeline.readView || destinationOffset != 0xA10F9) && \
            (!editorFlags || std::none_of(std::begin(facade_native::editorFlags), std::end(facade_native::editorFlags), \
                [](const auto& field) { return field.offset == destinationOffset; }))) { \
            const type value = static_cast<type>(source.native); \
            std::memcpy(reinterpret_cast<unsigned char*>(root_) + layout.Offset(destinationOffset), &value, sizeof(value)); \
        } \
    }
#include "legacy_root_fields.inc"
#undef MMS_LEGACY_ROOT_FIELD
    // Production captures require both editor services even without a
    // visible plot. Only isolated test images can omit the editor entirely.
    if (editorFlags || caps.readPointerState) {
        MmsUiPointerStateV1 sample{{sizeof(MmsUiPointerStateV1), 1, 0}};
        Require(caps.readPointerState && caps.readPointerState(caps.marksContext, &sample) == MMS_OK &&
                sample.h.size == sizeof(sample) && sample.h.major == 1 && !sample.h.minor,
                "legacy scene memory: invalid pointer snapshot");
        const int32_t pairs[] = {sample.xPx, sample.yPx, sample.previousXPx, sample.previousYPx};
        std::memcpy(reinterpret_cast<uint8_t*>(root_) + layout.Offset(0x008), pairs, sizeof(pairs));
    }
    if (editorFlags || caps.readRateState) {
        MmsUiCurveRateStateV1 state{{sizeof(MmsUiCurveRateStateV1), 1, 0}};
        Require(caps.readRateState && caps.readRateState(caps.marksContext, &state) == MMS_OK &&
                state.h.size == sizeof(state) && state.h.major == 1 && !state.h.minor && !state.reserved &&
                !(state.flags & ~(MMS_UI_RATE_UNIFORM | MMS_UI_RATE_HAS_COPY)) &&
                state.dragHandle <= MMS_UI_CURVE_SECOND, "legacy scene memory: invalid rate snapshot");
        auto* bytes = reinterpret_cast<uint8_t*>(root_);
        bytes[layout.Offset(0x9E4D4)] = (state.flags & MMS_UI_RATE_UNIFORM) != 0;
        const auto& p = state.controls;
        const uint8_t canvas[] = {p.x1, uint8_t(127 - p.y1), p.x2, uint8_t(127 - p.y2)};
        std::memcpy(bytes + layout.Offset(0x9E4D5), canvas, sizeof(canvas));
        bytes[layout.Offset(0x9E4D9)] = uint8_t(state.dragHandle);
        auto* rows = bytes + layout.Offset(0x9E4DA);
        for (unsigned lane = 0; lane < 6; ++lane) {
            const auto& copy = state.clipboard[lane];
            rows[lane] = copy.x1;
            rows[6 + lane] = copy.y1;
            rows[12 + lane] = copy.x2;
            rows[18 + lane] = copy.y2;
        }
    }
    if (editorFlags) Require(editorFlags(root_, sizeof(MMDAppState)) == MMS_OK,
        "legacy scene memory: native editor flags unavailable");
    // The x64 host keeps the actual D3D light outside MMDAppState. Never use
    // its obsolete in-blob padding as a light, or synthesize missing fields.
    static_assert(sizeof(D3DLIGHT9) == 104);
    if (sceneLight) std::memcpy(reinterpret_cast<unsigned char*>(root_) + 0x9F04C,
                               sceneLight, sizeof(*sceneLight));
    TimelineLimits limits;
    uint64_t marksEpoch = 0;
    int32_t physicsMode = 0;
    std::vector<MmsLocalBonePoseV1> localPoses;
    std::vector<MmsRegisteredBoneKeyV1> registeredKeys;
    std::vector<MmsRegisteredMorphKeyV1> registeredMorphs;
    DisplayScratch displays;
    std::vector<MmsPoseTrackStateV1> trackStates;
    std::vector<float> weights;
    for (size_t i = 0; i < 255; ++i) {
        if (source.modelSlots[i]) {
            const auto& model = *static_cast<const mdl::ModelRecord*>(source.modelSlots[i]);
            const auto object = caps.models[i].object;
            Require(caps.readModelMarks && caps.readBoneEdits && (caps.readLocalBones || caps.readLocalBonesWithIds) &&
                    object.generation && (object.id.lo || object.id.hi),
                    "legacy model: missing member or pose service or owner");
            // Size the bitmap once. Validate the owner and both service counts
            // before traversing any per-member tables or allocating their views.
            const auto firstAllocation = allocations_.size();
            const uint32_t capacity = model.boneCount;
            Require(capacity <= 65535);
            auto* marks = reinterpret_cast<uint8_t*>(Allocate<ProjectedBoneMark>(capacity, &model.boneSelection));
            MmsModelMarksV1 sample{{sizeof(sample),1,0},object,0,0,uint32_t(i)};
            Require(caps.readModelMarks(caps.marksContext,&sample,marks,capacity) == MMS_OK &&
                    sample.h.size == sizeof(sample) && sample.h.major == 1 && !sample.h.minor &&
                    sample.object.id.lo == object.id.lo && sample.object.id.hi == object.id.hi &&
                    sample.object.generation == object.generation && sample.modelSlot == i &&
                    sample.projectEpoch && (!marksEpoch || sample.projectEpoch == marksEpoch) &&
                    sample.sceneRevision == revision && sample.boneCount == capacity && capacity == model.boneCount &&
                    sample.morphCount <= 65535 && sample.morphCount == model.morphCount && sample.focusedBone >= -1 &&
                    (sample.focusedBone == -1 || uint32_t(sample.focusedBone) < sample.boneCount) &&
                    (sample.activeBone < 0 || sample.activeBone == sample.focusedBone) &&
                    sample.activeBone >= -1 && (sample.activeBone == -1 || uint32_t(sample.activeBone) < sample.boneCount) &&
                    sample.displayMark <= UINT8_MAX, "legacy model: unavailable or inconsistent editor marks");
            const auto modelAllocation = allocations_.size();
            auto* copy = Model(model, sample, i == root_->slotIdx ? &limits : nullptr,
                               timeline.readView != nullptr);
            const bool firstModel = !marksEpoch;
            marksEpoch = sample.projectEpoch;
            if (i == root_->slotIdx) limits.activeModel = object;
            copy->boneSelection = marks;
            copy->selectedBone = sample.focusedBone;
            copy->displayKeyframesPresent = uint8_t(sample.displayMark);
            std::copy_n(sample.morphPanel, 4, copy->selectedMorphs);
            // A single read fills the final private allocation. If the
            // optional array is absent, publish neither a pointer nor a range.
            MmsBoneEditsV1 edits{{sizeof(edits),1,0},object,0,0,uint32_t(i)};
            auto flags = copy->boneCount ? std::make_unique<unsigned char[]>(copy->boneCount) : nullptr;
            Require(caps.readBoneEdits(caps.marksContext,&edits,flags.get(),copy->boneCount) == MMS_OK &&
                    edits.h.size == sizeof(edits) && edits.h.major == 1 && !edits.h.minor &&
                    edits.object.id.lo == object.id.lo && edits.object.id.hi == object.id.hi &&
                    edits.object.generation == object.generation && edits.modelSlot == i &&
                    edits.projectEpoch == marksEpoch && edits.sceneRevision == revision &&
                    edits.frame == root_->currentFrame && edits.boneCount == copy->boneCount &&
                    edits.available <= 1 && (!edits.available || copy->boneCount),
                    "legacy model: unavailable or inconsistent bone edit flags");
            auto& binding = boneSources_[i];
            binding = {&model, model.boneTable, model.bonePhysicsState, model.physicsMode};
            binding.modelAllocation = modelAllocation;
            if (edits.available) {
                binding.editAllocation = allocations_.size();
                copy->bonePhysicsState = reinterpret_cast<uint8_t*>(Adopt<ProjectedBoneEdit>(
                    copy->boneCount,&model.bonePhysicsState,0,std::move(flags)));
            }
            // Reuse one scratch array per capture. A provider returning success
            // without writing a row must never publish a previous model's pose.
            if (localPoses.size() < copy->boneCount) localPoses.resize(copy->boneCount);
            auto* rows = copy->boneCount ? localPoses.data() : nullptr;
            for (size_t n = 0; n < copy->boneCount; ++n) rows[n].reserved = UINT8_MAX;
            MmsLocalPoseViewV1 view{{sizeof(view),1,0},object,0,0,uint32_t(i)};
            auto& displaySource = displaySources_.emplace_back();
            if (caps.readLocalBonesWithIds && copy->boneCount) {
                Require(copy->boneCount <= (byteLimit_ - bytes_) / sizeof(MmsId),
                        "legacy model: display parent identity budget exceeded");
                displaySource.bones.resize(copy->boneCount);
                const auto charge = size_t(copy->boneCount) * sizeof(MmsId);
                bytes_ += charge;
                displayIdBytes_ += charge;
            }
            const auto poseResult = caps.readLocalBonesWithIds
                ? caps.readLocalBonesWithIds(caps.marksContext,&view,rows,copy->boneCount,
                      displaySource.bones.empty() ? nullptr : displaySource.bones.data())
                : caps.readLocalBones(caps.marksContext,&view,rows,copy->boneCount);
            Require(poseResult == MMS_OK &&
                    view.h.size == sizeof(view) && view.h.major == 1 && !view.h.minor &&
                    view.object.id.lo == object.id.lo && view.object.id.hi == object.id.hi &&
                    view.object.generation == object.generation && view.modelSlot == i &&
                    view.projectEpoch == marksEpoch && view.sceneRevision == revision &&
                    view.frame == edits.frame && view.boneCount == copy->boneCount && !view.reserved &&
                    (firstModel || view.physicsMode == physicsMode) &&
                    view.flags == (edits.available ? MMS_POSE_HAS_EDITS : 0u),
                    "legacy model: unavailable or inconsistent local pose");
            if (firstModel) physicsMode = view.physicsMode;
            binding.playbackMode = view.physicsMode;
            auto* activeLimits = i == root_->slotIdx ? &limits : nullptr;
            const auto boneGeneration = RegisteredKeys(*copy,model,view,caps,registeredKeys,activeLimits);
            const auto morphGeneration = RegisteredKeys(*copy,model,view,caps,registeredMorphs,activeLimits);
            displaySource.first = allocations_.size();
            const auto display = RegisteredDisplayKeys(*copy,view,caps,displays,activeLimits);
            displaySource.keys = display;
            displaySource.end = allocations_.size();
            ProjectTrackStates(*copy,view,caps,trackStates,display.poolGeneration);
            if (copy->boneCount) binding.poseAllocation = allocations_.size();
            Bones(*copy, model, rows, physicsMode);
            if (geometry_) {
                if (copy->morphCount) {
                    weights.assign(copy->morphCount, std::numeric_limits<float>::quiet_NaN());
                    MmsLocalMorphViewV1 morph{{sizeof(morph),1,0}, object, 0,0,0,uint32_t(i)};
                    Require(caps.readLocalMorphs &&
                            caps.readLocalMorphs(caps.marksContext,&morph,weights.data(),copy->morphCount) == MMS_OK &&
                            morph.h.size == sizeof(morph) && morph.h.major == 1 && !morph.h.minor && !morph.reserved &&
                            morph.object.id.lo == object.id.lo && morph.object.id.hi == object.id.hi &&
                            morph.object.generation == object.generation && morph.modelSlot == i &&
                            morph.projectEpoch == marksEpoch && morph.sceneRevision == revision &&
                            morph.frame == edits.frame && morph.morphCount == copy->morphCount &&
                            morph.poolGeneration == morphGeneration,
                            "legacy model: unavailable or inconsistent local morphs");
                    auto& binding = morphSources_[i];
                    binding.model = &model;
                    binding.morphs = model.morphs;
                    binding.allocation = allocations_.size();
                    binding.view = morph;
                }
                Morphs(*copy, model, weights.data());
            }
            modelOwners_.push_back({firstAllocation, allocations_.size(), i, object, marksEpoch,
                                    boneGeneration, morphGeneration, display.poolGeneration, display.capacity});
            root_->modelSlots[i] = copy;
        }
    }
    // Camera-only projects still have a playback physics mode. With models
    // the first pose header has already supplied it in the same call.
    if (!marksEpoch && caps.readLocalBones && ProjectsPhysicsMode()) {
        MmsLocalPoseViewV1 view{{sizeof(view),1,0}};
        view.modelSlot = UINT32_MAX;
        Require(caps.readLocalBones(caps.marksContext,&view,nullptr,0) == MMS_OK &&
                view.h.size == sizeof(view) && view.h.major == 1 && !view.h.minor &&
                !view.object.id.lo && !view.object.id.hi && !view.object.generation &&
                view.modelSlot == UINT32_MAX && view.projectEpoch && view.sceneRevision == revision &&
                view.frame == root_->currentFrame && !view.boneCount && !view.flags && !view.reserved,
                "legacy scene: unavailable or inconsistent pose context");
        physicsMode = view.physicsMode;
    }
    if (ProjectsPhysicsMode()) {
        std::memcpy(reinterpret_cast<unsigned char*>(root_) + layout_.Offset(0xA1D4C),
                    &physicsMode, sizeof(physicsMode));
    }
    // Preserve pointer identity for aliases, including a built-in object that
    // also appears in a slot. The map is temporary; all pointees belong here.
    std::unordered_map<const mdl::AccessoryRecord*, mdl::AccessoryRecord*> accessories;
    const auto accessory = [&](const void* pointer) -> mdl::AccessoryRecord* {
        if (!pointer) return nullptr;
        const auto* sourceObject = static_cast<const mdl::AccessoryRecord*>(pointer);
        const auto found = accessories.find(sourceObject);
        if (found != accessories.end()) return found->second;
        auto* copy = Accessory(*sourceObject);
        if (!timeline.readView || pointer == source.axisMeshObject) {
            // Source-layout fixtures and the built-in axis have no UI track.
            copy->order = sourceObject->order;
            copy->rowSelected = sourceObject->rowSelected;
        }
        accessories.emplace(sourceObject, copy);
        return copy;
    };
    for (size_t i = 0; i < 255; ++i) root_->objectSlots[i] = accessory(source.objectSlots[i]);
    root_->axisMeshObject = accessory(source.axisMeshObject);
    if (!timeline.readView) {
        // Standalone source-layout fixtures have no host service.
        root_->displayObjectListScrollPosition = source.displayObjectListScrollPosition;
        root_->displayObjectListMatchCount = source.displayObjectListMatchCount;
        std::memcpy(root_->jointLineMap, source.jointLineMap, sizeof(root_->jointLineMap));
        root_->selectedObjectSlot = source.selectedObjectSlot;
    }
    root_->lastRegisteredFrame = source.lastRegisteredFrame;
    root_->cameraKeyTrack = Keys(static_cast<const mdl::CameraKey*>(source.cameraKeyTrack), caps.camera, 1, limits.tracks[MMS_TIMELINE_CAMERA]);
    root_->lightKeyTrack = Keys(static_cast<const mdl::LightKey*>(source.lightKeyTrack), caps.light, 1, limits.tracks[MMS_TIMELINE_LIGHT]);
    root_->selfShadowKeyTrack = Keys(static_cast<const mdl::SelfShadowKey*>(source.selfShadowKeyTrack), caps.shadow, 1, limits.tracks[MMS_TIMELINE_SHADOW]);
    // mmd_plugin.h exposes shadow_mode as an int; MMS stores a byte followed
    // by padding. Do not publish stale padding as the upper bytes of its value.
    auto* shadows = static_cast<mdl::SelfShadowKey*>(root_->selfShadowKeyTrack);
    for (size_t i = 0; i < limits.tracks[MMS_TIMELINE_SHADOW]; ++i)
        std::memset(shadows[i].reserved0, 0, sizeof(shadows[i].reserved0));
    root_->gravityKeyTrack = Keys(static_cast<const mdl::GravityKey*>(source.gravityKeyTrack), caps.gravity, 1, limits.tracks[MMS_TIMELINE_GRAVITY]);
    for (size_t i = 0; i < 255; ++i) {
        root_->accKeyTracks[i] = Keys(static_cast<const mdl::AccessoryKey*>(source.accKeyTracks[i]), caps.accessories[i], 1, limits.accessories[i]);
    }
    {
        auto* clipPtrs = reinterpret_cast<void**>(reinterpret_cast<unsigned char*>(root_) + layout.Offset(0x388));
        auto copyClip = [&](size_t slot, auto* src, int64_t count) -> decltype(auto) {
            using Elem = std::remove_const_t<std::remove_pointer_t<decltype(src)>>;
            if (!src || count <= 0 || static_cast<size_t>(count) > kItemLimit) {
                clipPtrs[slot] = nullptr;
                return static_cast<Elem*>(nullptr);
            }
            auto* dst = Copy(src, static_cast<size_t>(count));
            clipPtrs[slot] = dst;
            return dst;
        };
        const auto* bonePoseSrc = static_cast<const BonePoseClipboardRecord*>(
            caps.clipboard.bonePose ? caps.clipboard.bonePose : source.boneCopyRecords);
        copyClip(0, bonePoseSrc, source.copiedBoneCount);
        copyClip(1, caps.clipboard.bones, source.clipboardCounts.bones);
        copyClip(2, caps.clipboard.morphs, source.clipboardCounts.morphs);
        const auto* displaySrc = caps.clipboard.displays
            ? caps.clipboard.displays
            : static_cast<const mdl::DisplayClipboardRecord*>(source.displayClipboard);
        if (auto* dispDst = copyClip(3, displaySrc, source.clipboardCounts.displays)) {
            for (uint32_t i = 0; i < source.clipboardCounts.displays; ++i) {
                auto& row = dispDst[i];
                row.ikStates = (row.ikStates && row.ikCount > 0 && static_cast<size_t>(row.ikCount) <= kItemLimit)
                    ? Copy(row.ikStates, static_cast<size_t>(row.ikCount)) : nullptr;
                if (!row.ikStates) row.ikCount = 0;
                row.selectorStates = (row.selectorStates && row.selectorCount > 0 && static_cast<size_t>(row.selectorCount) <= kItemLimit)
                    ? Copy(row.selectorStates, static_cast<size_t>(row.selectorCount)) : nullptr;
                if (!row.selectorStates) row.selectorCount = 0;
            }
        }
        copyClip(4, caps.clipboard.cameras, source.clipboardCounts.cameras);
        copyClip(5, caps.clipboard.lights, source.clipboardCounts.lights);
        copyClip(6, caps.clipboard.shadows, source.clipboardCounts.shadows);
        copyClip(7, caps.clipboard.gravity, source.clipboardCounts.gravity);
        copyClip(8, caps.clipboard.accessories, source.clipboardCounts.accessories);
    }
    if (timeline.readView) ProjectTimeline(timeline, limits, source);
    else {
        root_->timelineSelectionChanged = source.selectionBoxDragging &&
                                          source.timelineSelectionChanged == timeline_press::existingSelection;
        if (root_->timelineSelectionChanged) ProjectDragLists(source);
    }
    auto** anchor = Allocate<MMDAppState*>(1, &source);
    *anchor = root_;
    CollectPointers();
    descriptor_ = {MMS_LEGACY_MEMORY_MAGIC, sizeof(descriptor_), MMS_LEGACY_MEMORY_VERSION,
        generation, revision, reinterpret_cast<uint64_t>(anchor),
        reinterpret_cast<uint64_t>(ranges_.data()), static_cast<uint32_t>(ranges_.size()), sizeof(void*)};
}

bool LegacySceneMemory::ModelOwner::Matches(const ModelOwner& other, const Allocation& allocation) const noexcept {
    const auto* type = allocation.type;
    return slot == other.slot && projectEpoch == other.projectEpoch &&
           object.id.lo == other.object.id.lo && object.id.hi == other.object.id.hi &&
           object.generation == other.object.generation &&
           ((type != AllocationType<mdl::DisplayKey>() && allocation.displaySlot == UINT32_MAX) ||
            (displayPool == other.displayPool && displayCapacity >= other.displayCapacity)) &&
           (bonePool == other.bonePool || (type != AllocationType<mdl::BoneKey>() && !BoneTrackArray(type))) &&
           (morphPool == other.morphPool || (type != AllocationType<mdl::MorphKey>() && !MorphTrackArray(type)));
}

size_t LegacySceneMemory::WorkerViewBytes() const {
    Require(!blocks_.empty(), "legacy worker view: frozen snapshot required");
    Require(meshes_.empty(), "legacy worker view: CPU-only snapshot required");
    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    size_t reserved = 0, committed = Bytes();
    for (const auto& allocation : allocations_)
        ChargeViewBlock(Reservation(allocation.type, allocation.capacityBytes), allocation.capacityBytes,
                        info.dwPageSize, reserved, committed);
    return committed;
}

void LegacySceneMemory::RelocatePointers(const std::map<uint64_t, uint64_t>& addresses) {
    // Rewrite only catalogued pointer fields, never numeric values that
    // happen to equal addresses. Aliases map to the same destination block.
    for (size_t i = 0; i < allocations_.size(); ++i) for (const auto offset : allocations_[i].pointers) {
        auto* field = blocks_[i].get() + offset;
        uint64_t pointer = 0;
        std::memcpy(&pointer, field, sizeof(pointer));
        const auto found = addresses.find(pointer);
        Require(found != addresses.end(), "legacy view: relocation target missing");
        std::memcpy(field, &found->second, sizeof(found->second));
    }
}

std::unique_ptr<LegacySceneMemory> LegacySceneMemory::CloneDetached() const {
    WorkerViewBytes();
    auto copy = std::unique_ptr<LegacySceneMemory>(new LegacySceneMemory());
    copy->layout_ = layout_;
    copy->timeline_ = timeline_;
    copy->geometry_ = geometry_;
    copy->byteLimit_ = byteLimit_;
    copy->bytes_ = bytes_ - displayIdBytes_;
    // Allocation source addresses are opaque identity keys for stable view
    // updates. Bone, morph, display and light writeback evidence stays empty.
    copy->allocations_ = allocations_;
    copy->modelOwners_ = modelOwners_;
    copy->ranges_.reserve(ranges_.size());
    copy->blocks_.reserve(blocks_.size());
    std::map<uint64_t, uint64_t> addresses;
    for (size_t i = 0; i < blocks_.size(); ++i) {
        const auto bytes = static_cast<size_t>(ranges_[i].byteSize);
        auto block = CopyBlock(blocks_[i].get(), bytes);
        const auto address = reinterpret_cast<uint64_t>(block.get());
        addresses.emplace(ranges_[i].address, address);
        copy->ranges_.push_back({address, bytes});
        copy->blocks_.push_back(std::move(block));
    }
    copy->RelocatePointers(addresses);
    copy->root_ = reinterpret_cast<MMDAppState*>(copy->blocks_.front().get());
    copy->descriptor_ = descriptor_;
    copy->descriptor_.rootPointerAddress = addresses.at(descriptor_.rootPointerAddress);
    copy->descriptor_.ranges = reinterpret_cast<uint64_t>(copy->ranges_.data());
    return copy;
}

struct LegacySceneMemoryView::Impl {
    using Key = std::tuple<uintptr_t, uintptr_t, size_t>;
    struct Block {
        unsigned char* data = nullptr;
        size_t capacity = 0, committed = 0;
        bool watched = false;
        Block(size_t bytes, bool track) : capacity(bytes) {
            if (track && bytes >= 256 * 1024) {
                data = static_cast<unsigned char*>(VirtualAlloc(nullptr, bytes, MEM_RESERVE | MEM_WRITE_WATCH, PAGE_NOACCESS));
                watched = data != nullptr;
            }
            if (!data) data = static_cast<unsigned char*>(VirtualAlloc(nullptr, bytes, MEM_RESERVE, PAGE_NOACCESS));
            Require(data != nullptr, "legacy view: cannot reserve allocation");
        }
        void Published() noexcept {
            if (watched && ResetWriteWatch(data, committed) != 0) watched = false;
        }
        bool Untouched() const noexcept {
            if (!watched) return false;
            // Never clear the evidence on a read. Any write, including a
            // write to a free slot, or a failed query requires byte comparison.
            void* page = nullptr;
            ULONG_PTR count = 1;
            DWORD granularity = 0;
            return GetWriteWatch(0, data, committed, &page, &count, &granularity) == 0 && count == 0;
        }
        ~Block() { if (data) VirtualFree(data, 0, MEM_RELEASE); }
        void Prepare(size_t bytes) {
            Require(bytes <= capacity, "legacy view: source grew beyond its stable allocation");
            if (bytes <= committed) return;
            Require(VirtualAlloc(data, bytes, MEM_COMMIT, PAGE_READWRITE) != nullptr,
                    "legacy view: cannot commit allocation");
        }
        void CancelGrowth(size_t bytes, size_t pageSize) noexcept {
            // New blocks are released by their owners. A reused block may
            // share its last page with the previous, still valid publication.
            const size_t kept = (committed + pageSize - 1) / pageSize * pageSize;
            if (committed && bytes > kept)
                VirtualFree(data + kept, bytes - kept, MEM_DECOMMIT);
        }
    };
    struct Owner {
        std::shared_ptr<Block> block;
        const LegacySceneMemory::ModelOwner* model; // Owned by the matching baseline.
    };
    DWORD thread = GetCurrentThreadId();
    bool watchInput = false;
    const std::shared_ptr<const unsigned char> identity = std::make_shared<const unsigned char>(0);
    uint64_t epoch = 0;
    std::unique_ptr<LegacySceneMemory> baseline;
    std::map<Key, Owner> owners;
    // Reuse the published ownership index. A source can occur more than
    // once, but only its matching private allocations can be accepted.
    bool Owns(const void* source, const void* projected) const noexcept {
        if (!source || !projected) return source == projected;
        const auto id = reinterpret_cast<uintptr_t>(source);
        for (auto it = owners.lower_bound({id,0,0}); it != owners.end() && std::get<0>(it->first) == id; ++it)
            if (it->second.block->data == projected) return true;
        return false;
    }
    std::vector<std::shared_ptr<Block>> blocks;
    std::vector<MmsLegacyMemoryRangeV1> ranges;
    MmsLegacyMemorySnapshotV1 descriptor{};
    void Thread() const { Require(thread == GetCurrentThreadId(), "legacy view: owner thread required"); }
};
LegacySceneMemoryView::LegacySceneMemoryView(bool watchInput) : impl_(std::make_unique<Impl>()) {
    impl_->watchInput = watchInput;
}
LegacySceneMemoryView::~LegacySceneMemoryView() = default;
void* LegacySceneMemoryView::Root() const {
    impl_->Thread();
    return impl_->blocks.empty() ? nullptr : impl_->blocks.front()->data;
}
const MmsLegacyMemorySnapshotV1& LegacySceneMemoryView::Descriptor() const { impl_->Thread(); return impl_->descriptor; }
LegacyMmdLayout LegacySceneMemoryView::Layout() const noexcept {
    return impl_->baseline ? impl_->baseline->layout_ : LegacyMmdLayout{};
}
bool LegacySceneMemoryView::HasChanges(bool input) const {
    impl_->Thread();
    if (!impl_->baseline) return false;
    for (size_t i = 0; i < impl_->blocks.size(); ++i) {
        if (input && impl_->blocks[i]->Untouched()) continue;
        const auto used = impl_->baseline->ranges_[i].byteSize;
        if (std::memcmp(impl_->blocks[i]->data, impl_->baseline->blocks_[i].get(), used)) return true;
        auto* begin = impl_->blocks[i]->data + used;
        if (std::any_of(begin, impl_->blocks[i]->data + impl_->ranges[i].byteSize,
                        [](unsigned char value) { return value != 0; })) return true;
    }
    for (const auto& resource : impl_->baseline->meshes_)
        if (!resource->image->SameContent(LegacyMeshImage::Capture(*resource->current))) return true;
    return false;
}
bool LegacySceneMemoryView::LightSourceCurrent(const MMDAppState& state, const D3DLIGHT9& light, uint64_t keyIdentity) const {
    impl_->Thread();
    const auto* saved = impl_->baseline.get();
    if (!saved || saved->allocations_.front().source != &state || saved->lightSource_ != &light ||
        !keyIdentity || saved->lightIdentity_ != keyIdentity) return false;
    const auto* root = saved->blocks_.front().get();
    return !std::memcmp(root + 0x9F040, state.lightDirection, sizeof(state.lightDirection)) &&
        !std::memcmp(root + 0x9F04C, &light, sizeof(light)) &&
        !std::memcmp(saved->lightColor_.data(), state.lightColor, sizeof(state.lightColor));
}
bool LegacySceneMemoryView::BoneBlockOwner(const LegacySceneMemoryEdits::Block& block,
                                          unsigned& slot, MmsObjectRef& object) const {
    impl_->Thread();
    const auto* saved = impl_->baseline.get();
    if (!saved || block.allocationIndex >= saved->allocations_.size() || !block.storageType) return false;
    const auto& allocation = saved->allocations_[block.allocationIndex];
    if (*allocation.storageType != *block.storageType || allocation.count != block.snapshotCount ||
        allocation.elementBytes != block.elementBytes) return false;
    // Detached worker images have no owner bindings. Never follow pointers
    // in the plugin's writable model to determine a destination.
    for (unsigned i = 0; i < saved->boneSources_.size(); ++i) {
        const auto& owner = saved->boneSources_[i];
        if (owner.editAllocation == block.allocationIndex) {
            if (allocation.type != AllocationType<ProjectedBoneEdit>() || !owner.dirty ||
                owner.keys.boneCount != allocation.count) return false;
        } else if (owner.poseAllocation == block.allocationIndex) {
            if (allocation.type != AllocationType<mdl::BoneRecord>() || owner.keys.boneCount != allocation.count) return false;
        } else if (owner.keyAllocation == block.allocationIndex) {
            if (allocation.type != AllocationType<mdl::BoneKey>() || !owner.keys.poolGeneration) return false;
        } else continue;
        if (!owner.model || !owner.keys.object.generation) return false;
        slot = i;
        object = owner.keys.object;
        return true;
    }
    return false;
}
bool LegacySceneMemoryView::BonePoseBlockOwner(const LegacySceneMemoryEdits::Block& block,
                                              MmsBoneKeySetV1& out) const {
    unsigned slot = 0;
    MmsObjectRef object{};
    if (!BoneBlockOwner(block, slot, object) || *block.storageType != typeid(mdl::BoneRecord)) return false;
    const auto& owner = impl_->baseline->boneSources_[slot];
    if (owner.poseAllocation != block.allocationIndex || !owner.keys.poolGeneration) return false;
    out = owner.keys;
    return true;
}
bool LegacySceneMemoryView::BoneEditBlockOwner(const LegacySceneMemoryEdits::Block& block,
                                               MmsBoneKeySetV1& out, int32_t& mode) const {
    unsigned slot = 0;
    MmsObjectRef object{};
    if (!block.storageType || *block.storageType != typeid(ProjectedBoneEdit) ||
        !BoneBlockOwner(block,slot,object)) return false;
    const auto& owner = impl_->baseline->boneSources_[slot];
    if (owner.editAllocation != block.allocationIndex || !owner.keys.poolGeneration ||
        block.sourceCapacityBytes != owner.keys.boneCount) return false;
    out = owner.keys;
    mode = owner.playbackMode;
    return true;
}
bool LegacySceneMemoryView::CapturedBonePose(unsigned slot, unsigned bone, MmsLocalBonePoseV1& out) const {
    impl_->Thread();
    const auto* saved = impl_->baseline.get();
    if (!saved || slot >= saved->boneSources_.size()) return false;
    const auto& owner = saved->boneSources_[slot];
    if (bone >= owner.keys.boneCount || owner.poseAllocation >= saved->allocations_.size() ||
        owner.editAllocation >= saved->allocations_.size()) return false;
    const auto& poses = saved->allocations_[owner.poseAllocation];
    const auto& flags = saved->allocations_[owner.editAllocation];
    if (poses.type != AllocationType<mdl::BoneRecord>() || flags.type != AllocationType<ProjectedBoneEdit>() ||
        poses.count != owner.keys.boneCount || flags.count != poses.count) return false;
    const auto* bones = reinterpret_cast<const mdl::BoneRecord*>(saved->blocks_[owner.poseAllocation].get());
    CopyBoneSample(bones[bone],saved->blocks_[owner.editAllocation][bone],owner.playbackMode,out);
    return true;
}
bool LegacySceneMemoryView::BoneKeyBlockOwner(const LegacySceneMemoryEdits::Block& block,
                                             MmsBoneKeySetV1& out) const {
    impl_->Thread();
    const auto* saved = impl_->baseline.get();
    if (!saved || !block.storageType || block.allocationIndex >= saved->allocations_.size()) return false;
    const auto& allocation = saved->allocations_[block.allocationIndex];
    if (*allocation.storageType != *block.storageType || allocation.count != block.snapshotCount ||
        allocation.elementBytes != block.elementBytes || allocation.capacityBytes != block.sourceCapacityBytes)
        return false;
    for (const auto& owner : saved->boneSources_) {
        if (owner.keyAllocation == block.allocationIndex) {
            if (allocation.type != AllocationType<mdl::BoneKey>() || allocation.count != owner.keys.slotCount ||
                allocation.capacityBytes != size_t(owner.keys.capacity) * sizeof(mdl::BoneKey)) return false;
        } else if (owner.modelAllocation == block.allocationIndex) {
            if (allocation.type != AllocationType<mdl::ModelRecord>() || allocation.count != 1) return false;
        } else continue;
        if (!owner.keys.poolGeneration || !owner.keys.object.generation) return false;
        out = owner.keys;
        return true;
    }
    return false;
}
bool LegacySceneMemoryView::MorphKeyBlockOwner(const LegacySceneMemoryEdits::Block& block,
                                               MmsMorphKeySetV1& out) const {
    impl_->Thread();
    const auto* saved = impl_->baseline.get();
    if (!saved || block.allocationIndex >= saved->allocations_.size() ||
        !block.storageType || *block.storageType != typeid(mdl::MorphKey)) return false;
    const auto& allocation = saved->allocations_[block.allocationIndex];
    if (allocation.type != AllocationType<mdl::MorphKey>() || allocation.count != block.snapshotCount ||
        allocation.elementBytes != block.elementBytes || allocation.capacityBytes != block.sourceCapacityBytes)
        return false;
    for (const auto& owner : saved->morphSources_) {
        if (owner.keyAllocation != block.allocationIndex) continue;
        const auto& h = owner.keys;
        if (!h.poolGeneration || !h.object.generation || h.slotCount != allocation.count ||
            allocation.capacityBytes != size_t(h.capacity)*sizeof(mdl::MorphKey)) return false;
        out = h;
        return true;
    }
    return false;
}
const LegacySceneMemory::DisplaySource* LegacySceneMemory::DisplayOwner(unsigned slot) const noexcept {
    const auto it = std::lower_bound(displaySources_.begin(),displaySources_.end(),slot,
        [](const DisplaySource& source,unsigned target){return source.keys.modelSlot < target;});
    return it != displaySources_.end() && it->keys.modelSlot == slot ? &*it : nullptr;
}

bool LegacySceneMemoryView::OwnsEdits(const LegacySceneMemoryEdits& edits) const {
    impl_->Thread();
    return impl_->baseline && edits.owner_ == impl_->identity && edits.epoch_ == impl_->epoch;
}

bool LegacySceneMemoryView::DisplayKeyBlockOwner(const LegacySceneMemoryEdits::Block& block,
                                                MmsDisplayKeySetV1& out, uint32_t& key) const {
    impl_->Thread();
    const auto* saved = impl_->baseline.get();
    const auto i = block.allocationIndex;
    if (!saved || !block.storageType || i >= saved->allocations_.size()) return false;
    const auto& a = saved->allocations_[i];
    if ((a.displaySlot == UINT32_MAX && a.type != AllocationType<mdl::DisplayKey>()) ||
        a.storageType != block.storageType || a.count != block.snapshotCount ||
        a.capacityBytes != block.sourceCapacityBytes || a.elementBytes != block.elementBytes ||
        reinterpret_cast<uintptr_t>(a.source) != block.sourceIdentity) return false;
    const auto& sources = saved->displaySources_;
    const auto it = std::lower_bound(sources.begin(),sources.end(),i,
        [](const auto& source,size_t index){return source.end <= index;});
    if (it == sources.end() || i < it->first) return false;
    const auto& h = it->keys;
    const auto& pool = saved->allocations_[it->first];
    if (!h.poolGeneration || !h.keyCount || !h.object.generation || !h.projectEpoch ||
        pool.type != AllocationType<mdl::DisplayKey>() || pool.count != h.slotCount ||
        pool.capacityBytes != size_t(h.capacity)*sizeof(mdl::DisplayKey) || pool.source != a.source)
        return false;
    if (i != it->first) {
        if (a.displaySlot >= h.slotCount || a.capacityBytes != a.count * a.elementBytes) return false;
        // Baseline pointer fields are relocated to the callback allocations.
        // Compare their identities only. Never dereference a callback pointer.
        const auto& row = reinterpret_cast<const mdl::DisplayKey*>(saved->blocks_[it->first].get())[a.displaySlot];
        const void* column = impl_->blocks[i]->data;
        if (a.type == AllocationType<uint8_t>()) {
            if (a.count != h.ikCount || column != row.ikStates) return false;
        } else if (a.type == AllocationType<mdl::BoneReference>()) {
            if (a.count != h.parentCount || column != row.selectorStates) return false;
        } else return false;
    } else if (a.displaySlot != UINT32_MAX) return false;
    out = h;
    key = a.displaySlot;
    return true;
}

bool LegacySceneMemoryView::CapturedDisplayKey(unsigned slot, uint32_t key, MmsRegisteredDisplayKeyV1& out) const {
    impl_->Thread();
    const auto* saved = impl_->baseline.get();
    const auto* owner = saved ? saved->DisplayOwner(slot) : nullptr;
    if (!owner || key >= owner->keys.slotCount || owner->first == owner->end) return false;
    const auto& row = reinterpret_cast<const mdl::DisplayKey*>(saved->blocks_[owner->first].get())[key];
    // RegisteredDisplayKeys initializes only the reachable chain. Every
    // non-root key has a positive frame and every hole stays zero.
    if (key && !row.frame) return false;
    const auto flags = (row.ikStates ? MMS_DISPLAY_KEY_HAS_IK : 0u) |
                       (row.selectorStates ? MMS_DISPLAY_KEY_HAS_PARENTS : 0u);
    out = {key,row.frame,row.previous,row.next,row.visible,row.allocated,uint8_t(flags),0};
    return true;
}

bool LegacySceneMemoryView::CapturedDisplayParent(const MmsDisplayKeySetV1& sample, const MmsDisplayParentV1& pair,
                                                 MmsObjectRef& object, MmsId& bone) const {
    impl_->Thread();
    if (pair.modelIndex == -1 || pair.modelIndex == -2) {
        object = {}; bone = {}; return true;
    }
    if (pair.modelIndex < 0 || pair.modelIndex >= int(kModelSlotCount) || pair.boneIndex < 0) return false;
    const auto* saved = impl_->baseline.get();
    const auto* owner = saved ? saved->DisplayOwner(unsigned(pair.modelIndex)) : nullptr;
    if (!owner || size_t(pair.boneIndex) >= owner->bones.size() || owner->keys.projectEpoch != sample.projectEpoch ||
        owner->keys.sceneRevision != sample.sceneRevision || owner->keys.frame != sample.frame) return false;
    const auto id = owner->bones[pair.boneIndex];
    if (!id.lo && !id.hi) return false;
    object = owner->keys.object;
    bone = id;
    return true;
}
bool LegacySceneMemoryView::MorphBlockOwner(const LegacySceneMemoryEdits::Block& block,
                                           MmsLocalMorphViewV1& out) const {
    impl_->Thread();
    const auto* saved = impl_->baseline.get();
    if (!saved || block.allocationIndex >= saved->allocations_.size() ||
        !block.storageType || *block.storageType != typeid(mdl::MorphRecord)) return false;
    const auto& allocation = saved->allocations_[block.allocationIndex];
    if (allocation.type != AllocationType<mdl::MorphRecord>() || allocation.count != block.snapshotCount ||
        allocation.elementBytes != block.elementBytes || allocation.capacityBytes != block.sourceCapacityBytes) return false;
    for (const auto& owner : saved->morphSources_) {
        if (owner.allocation != block.allocationIndex) continue;
        if (!owner.model || !owner.view.object.generation || !owner.view.poolGeneration ||
            owner.view.morphCount != allocation.count) return false;
        out = owner.view;
        return true;
    }
    return false;
}
bool LegacySceneMemoryView::CapturedBoneKey(unsigned slot, unsigned bone, int frame,
                                            size_t& index, mdl::BoneKey& key) const {
    impl_->Thread();
    const auto* saved = impl_->baseline.get();
    if (!saved || slot >= saved->boneSources_.size()) return false;
    const auto& owner = saved->boneSources_[slot];
    if (bone >= owner.keys.boneCount || owner.keyAllocation >= saved->allocations_.size()) return false;
    const auto& source = saved->allocations_[owner.keyAllocation];
    if (source.type != AllocationType<mdl::BoneKey>() || source.count < owner.keys.boneCount) return false;
    const auto* keys = reinterpret_cast<const mdl::BoneKey*>(saved->blocks_[owner.keyAllocation].get());
    index = SIZE_MAX;
    if (frame < 0) return true;
    // Follow only the immutable, validated copy. An absent key is distinct
    // from an expired capture, and cannot be replaced by a later insertion.
    for (size_t n = bone;;) {
        const auto& row = keys[n];
        if (row.frame == uint32_t(frame)) {
            index = n;
            key = row;
            return true;
        }
        if (!row.next || row.frame > uint32_t(frame)) return true;
        if (row.next >= source.count || row.next < owner.keys.boneCount || keys[row.next].frame <= row.frame) return false;
        n = row.next;
    }
}
bool LegacySceneMemoryView::BoneSourceCurrent(unsigned slot, const mdl::ModelRecord& model, uint64_t keyIdentity) const {
    impl_->Thread();
    if (!impl_->baseline || slot >= impl_->baseline->boneSources_.size()) return false;
    const auto& saved = impl_->baseline->boneSources_[slot];
    if (saved.model != &model || saved.bones != model.boneTable || saved.dirty != model.bonePhysicsState ||
        saved.keys.boneCount != model.boneCount || saved.physicsMode != model.physicsMode || !saved.keys.poolGeneration ||
        saved.keys.poolGeneration != keyIdentity) return false;
    if (saved.poseAllocation >= impl_->baseline->allocations_.size()) return false;
    const auto& poses = impl_->baseline->allocations_[saved.poseAllocation];
    if (poses.type != AllocationType<mdl::BoneRecord>() || poses.count != model.boneCount) return false;
    const auto* snapshot = reinterpret_cast<const mdl::BoneRecord*>(impl_->baseline->blocks_[saved.poseAllocation].get());
    const auto same = [](const auto& a, const auto& b) { return !std::memcmp(&a, &b, sizeof(a)); };
    for (unsigned i = 0; i < model.boneCount; ++i) {
        const auto& live = model.boneTable[i];
        const auto& old = snapshot[i];
        if (!same(old.trans,live.trans) || !same(old.rotQuat,live.rotQuat) || !same(old.ikBackup,live.ikBackup) ||
            old.physicsDisabled != live.physicsDisabled || old.hasRigidBody != live.hasRigidBody ||
            !BoneMetadata(old,live,same) || !impl_->Owns(live.jpText,old.jpText) ||
            !impl_->Owns(live.enText,old.enText) || !impl_->Owns(live.ikLinks,old.ikLinks)) return false;
    }
    if (saved.editAllocation != SIZE_MAX) {
        if (!model.bonePhysicsState || saved.editAllocation >= impl_->baseline->allocations_.size()) return false;
        const auto& allocation = impl_->baseline->allocations_[saved.editAllocation];
        if (allocation.type != AllocationType<ProjectedBoneEdit>() || allocation.count != model.boneCount ||
            std::memcmp(impl_->baseline->blocks_[saved.editAllocation].get(),model.bonePhysicsState,model.boneCount)) return false;
    } else if (model.boneCount && model.bonePhysicsState) {
        return false;
    }
    return true;
}
bool LegacySceneMemoryView::MorphSourceCurrent(unsigned slot, const mdl::ModelRecord& model, uint64_t keyIdentity) const {
    impl_->Thread();
    if (!impl_->baseline || slot >= impl_->baseline->morphSources_.size()) return false;
    const auto& saved = impl_->baseline->morphSources_[slot];
    if (saved.model != &model || saved.morphs != model.morphs || saved.view.morphCount != model.morphCount ||
        !saved.view.poolGeneration || saved.view.poolGeneration != keyIdentity || !model.morphs ||
        saved.allocation >= impl_->baseline->allocations_.size()) return false;
    const auto& allocation = impl_->baseline->allocations_[saved.allocation];
    if (allocation.type != AllocationType<mdl::MorphRecord>() || allocation.count != model.morphCount ||
        allocation.elementBytes != sizeof(mdl::MorphRecord)) return false;
    const auto* baseline = reinterpret_cast<const mdl::MorphRecord*>(impl_->baseline->blocks_[saved.allocation].get());
    const auto same = [](const auto& a, const auto& b) { return !std::memcmp(&a,&b,sizeof(a)); };
    for (unsigned index = 0; index < model.morphCount; ++index) {
        const auto& live = model.morphs[index];
        const auto& old = baseline[index];
        if (!same(live.value,old.value) || !MorphMetadata(old,live,same) ||
            !impl_->Owns(live.jpText,old.jpText) || !impl_->Owns(live.enText,old.enText) ||
            !impl_->Owns(live.vertexEntries,old.vertexEntries) || !impl_->Owns(live.boneEntries,old.boneEntries) ||
            !impl_->Owns(live.groupEntries,old.groupEntries) || !impl_->Owns(live.materialEntries,old.materialEntries) ||
            !impl_->Owns(live.impulseEntries,old.impulseEntries) || !impl_->Owns(live.impulse2Entries,old.impulse2Entries))
            return false;
        for (size_t family = 0; family < 5; ++family)
            if (!impl_->Owns(live.uvEntries[family],old.uvEntries[family])) return false;
    }
    return true;
}
void LegacySceneMemoryView::DiscardChanges() {
    impl_->Thread();
    if (!impl_->baseline) return;
    Require(impl_->epoch != UINT64_MAX, "legacy view: publication epoch exhausted");
    std::vector<std::pair<std::shared_ptr<ID3DXMesh>, std::shared_ptr<ID3DXMesh>>> replacements;
    for (const auto& mesh : impl_->baseline->meshes_) {
        Require(LegacyAccessoryMeshStorageIdle(mesh->current), "legacy view: mesh lock still held");
        if (!mesh->image->SameContent(LegacyMeshImage::Capture(*mesh->current)))
            replacements.emplace_back(mesh->current, CloneLegacyAccessoryMesh(*mesh->baseline));
    }
    // All allocations and native COM calls complete before changing any record.
    for (const auto& replacement : replacements)
        if (!ExchangeLegacyAccessoryMeshStorage(replacement.first, replacement.second)) std::terminate();
    for (size_t i = 0; i < impl_->blocks.size(); ++i) {
        const auto used = impl_->baseline->ranges_[i].byteSize;
        std::memcpy(impl_->blocks[i]->data, impl_->baseline->blocks_[i].get(), used);
        std::memset(impl_->blocks[i]->data + used, 0, impl_->ranges[i].byteSize - used);
        impl_->blocks[i]->Published();
    }
    ++impl_->epoch;
}
LegacySceneMemoryEdits LegacySceneMemoryView::CaptureEdits(size_t byteLimit) const {
    impl_->Thread();
    Require(impl_->baseline != nullptr, "legacy view: no published scene to capture");
    LegacySceneMemoryEdits result;
    result.owner_ = impl_->identity; result.epoch_ = impl_->epoch;
    result.generation_ = impl_->descriptor.sceneGeneration; result.revision_ = impl_->descriptor.sceneRevision;
    result.source_ = reinterpret_cast<uintptr_t>(impl_->baseline->allocations_.front().source);
    result.frame_ = impl_->baseline->Root().currentFrame;
    // Charge both immutable images and the span/pointer catalogues
    // before allocation. A malicious alternating-byte edit must not allocate
    // unbounded metadata. This temporary budget is separate from the live view.
    const size_t limit = (std::min)(byteLimit, size_t(512) * 1024 * 1024);
    size_t charged = 0;
    const auto charge = [&](size_t bytes) {
        Require(bytes <= limit - charged, "legacy view: edit capture budget exceeded");
        charged += bytes;
    };
    for (size_t i = 0; i < impl_->blocks.size(); ++i) {
        const auto* current = impl_->blocks[i]->data;
        const auto* baseline = impl_->baseline->blocks_[i].get();
        const auto used = size_t(impl_->baseline->ranges_[i].byteSize);
        const auto capacity = size_t(impl_->ranges[i].byteSize);
        const auto differs = [&](size_t offset) { return current[offset] != (offset < used ? baseline[offset] : 0); };
        size_t first = 0;
        while (first < capacity && !differs(first)) ++first;
        if (first == capacity) continue;
        const auto& allocation = impl_->baseline->allocations_[i];
        if (impl_->baseline->timeline_.previewDelta && (
            allocation.type == AllocationType<mdl::CameraKey>() || allocation.type == AllocationType<mdl::LightKey>() ||
            allocation.type == AllocationType<mdl::SelfShadowKey>() || allocation.type == AllocationType<mdl::GravityKey>() ||
            allocation.type == AllocationType<mdl::AccessoryKey>() || allocation.type == AllocationType<mdl::BoneKey>() ||
            allocation.type == AllocationType<mdl::MorphKey>() || allocation.type == AllocationType<mdl::DisplayKey>() ||
            allocation.displaySlot != UINT32_MAX))
            result.previewKeys_ = true;
        // Cover temporary old/new vector storage during geometric growth.
        charge(4 * sizeof(LegacySceneMemoryEdits::Block)); charge(capacity); charge(capacity);
        // Count exact runs before reserving so metadata has a bounded charge.
        size_t runs = 0;
        for (size_t at = first; at < capacity;) {
            ++runs;
            while (at < capacity && differs(at)) ++at;
            while (at < capacity && !differs(at)) ++at;
        }
        Require(runs <= (limit - charged) / sizeof(LegacySceneMemoryEdits::Span),
                "legacy view: edit span budget exceeded");
        charge(runs * sizeof(LegacySceneMemoryEdits::Span));
        LegacySceneMemoryEdits::Block block{reinterpret_cast<uintptr_t>(allocation.source), allocation.storageType,
            i, allocation.elementBytes, allocation.count, allocation.capacityBytes, {}, {}, {}, {}};
        block.before.resize(capacity);
        std::memcpy(block.before.data(), baseline, used);
        block.after.assign(current, current + capacity);
        block.changed.reserve(runs);
        for (size_t at = first; at < capacity;) {
            const auto start = at;
            while (at < capacity && differs(at)) ++at;
            block.changed.push_back({start, at - start});
            while (at < capacity && !differs(at)) ++at;
        }
        struct Context {
            LegacySceneMemoryEdits::Block& block;
            const unsigned char* current;
            size_t pointerCount = 0;
        } context{block, current};
        // Enumeration reads field addresses only; even a bogus pointer in a
        // newly used pool slot is classified without following its value.
        const auto countPointers = [](void* opaque, void* field) {
            auto& context = *static_cast<Context*>(opaque);
            const auto offset = static_cast<unsigned char*>(field) - context.current;
            Require(offset >= 0 && size_t(offset) <= context.block.after.size() - sizeof(void*),
                    "legacy view: edit pointer slot outside allocation");
            if (std::memcmp(context.block.before.data() + offset, context.block.after.data() + offset, sizeof(void*)))
                ++context.pointerCount;
        };
        Require(allocation.elementBytes && capacity % allocation.elementBytes == 0,
                "legacy view: invalid edit allocation extent");
        allocation.enumerate(impl_->blocks[i]->data, capacity / allocation.elementBytes, &context, countPointers);
        Require(context.pointerCount <= (limit - charged) / sizeof(size_t), "legacy view: edit pointer budget exceeded");
        charge(context.pointerCount * sizeof(size_t));
        block.changedPointers.reserve(context.pointerCount);
        allocation.enumerate(impl_->blocks[i]->data, capacity / allocation.elementBytes, &context,
            [](void* opaque, void* field) {
                auto& context = *static_cast<Context*>(opaque);
                const auto offset = static_cast<unsigned char*>(field) - context.current;
                if (std::memcmp(context.block.before.data() + offset, context.block.after.data() + offset, sizeof(void*)))
                    context.block.changedPointers.push_back(size_t(offset));
            });
        result.blocks_.push_back(std::move(block));
    }
    for (size_t i = 0; i < impl_->baseline->meshes_.size(); ++i) {
        const auto& resource = impl_->baseline->meshes_[i];
        Require(LegacyAccessoryMeshStorageIdle(resource->current), "legacy view: cannot capture an open mesh lock");
        auto after = std::make_shared<LegacyMeshImage>(LegacyMeshImage::Capture(*resource->current, limit - charged));
        if (resource->image->SameContent(*after)) continue;
        charge(resource->image->Bytes()); charge(after->Bytes()); charge(4 * sizeof(LegacySceneMemoryEdits::Mesh));
        result.meshes_.push_back({i, resource->sourceIdentity, resource->image, std::move(after)});
    }
    return result;
}
bool LegacySceneMemoryView::AccessoryProjectionSlot(const LegacySceneMemoryEdits::Block& block, unsigned& slot) const noexcept {
    if (!impl_->baseline || block.allocationIndex >= impl_->baseline->allocations_.size()) return false;
    const auto& allocation = impl_->baseline->allocations_[block.allocationIndex];
    if (!allocation.storageType || *allocation.storageType != typeid(mdl::AccessoryRecord) ||
        allocation.source != reinterpret_cast<const void*>(block.sourceIdentity) || allocation.count != 1 ||
        allocation.elementBytes != sizeof(mdl::AccessoryRecord)) return false;
    const auto* image = impl_->blocks[block.allocationIndex]->data;
    bool found = false;
    unsigned candidate = 0;
    for (unsigned index = 0; index < 255; ++index) {
        if (impl_->baseline->Root().objectSlots[index] != image) continue;
        if (found) return false;
        found = true; candidate = index;
    }
    if (!found) return false;
    slot = candidate;
    return true;
}
bool LegacySceneMemoryView::IsCurrent(const LegacySceneMemoryEdits& edits) const {
    if (!OwnsEdits(edits)) return false;
    size_t changed = 0;
    for (size_t i = 0; i < impl_->blocks.size(); ++i) {
        const auto* current = impl_->blocks[i]->data;
        const auto bytes = size_t(impl_->ranges[i].byteSize);
        if (changed < edits.blocks_.size() && edits.blocks_[changed].allocationIndex == i) {
            const auto& expected = edits.blocks_[changed++].after;
            if (expected.size() != bytes || std::memcmp(current, expected.data(), bytes)) return false;
        } else {
            const auto used = size_t(impl_->baseline->ranges_[i].byteSize);
            if (std::memcmp(current, impl_->baseline->blocks_[i].get(), used) ||
                std::any_of(current + used, current + bytes, [](unsigned char value) { return value != 0; })) return false;
        }
    }
    if (changed != edits.blocks_.size()) return false;
    changed = 0;
    for (size_t i = 0; i < impl_->baseline->meshes_.size(); ++i) {
        const auto& resource = impl_->baseline->meshes_[i];
        if (!LegacyAccessoryMeshStorageIdle(resource->current)) return false;
        const LegacyMeshImage* expected = resource->image.get();
        if (changed < edits.meshes_.size() && edits.meshes_[changed].resourceIndex == i) {
            const auto& edit = edits.meshes_[changed++];
            if (edit.sourceMeshIdentity != resource->sourceIdentity || !edit.after) return false;
            expected = edit.after.get();
        }
        if (!expected->SameContent(LegacyMeshImage::Capture(*resource->current))) return false;
    }
    return changed == edits.meshes_.size();
}
bool LegacySceneMemoryView::CheckDisjointRebase(
    const LegacySceneMemoryEdits& edits,
    std::vector<LegacySceneByteConflict>* conflicts) const {
    if (conflicts) conflicts->clear();
    if (!OwnsEdits(edits) || !edits.meshes_.empty()) return false;
    for (const auto& block : edits.blocks_) {
        if (block.allocationIndex >= impl_->blocks.size()) return false;
        const auto* current = impl_->blocks[block.allocationIndex]->data;
        const auto* base = impl_->baseline->blocks_[block.allocationIndex].get();
        const auto bytes = size_t(impl_->ranges[block.allocationIndex].byteSize);
        const auto baseBytes = size_t(impl_->baseline->ranges_[block.allocationIndex].byteSize);
        if (block.after.size() != bytes || block.before.size() != bytes) return false;
        for (const auto& span : block.changed) {
            if (span.offset > bytes || span.bytes > bytes - span.offset) return false;
            size_t runStart = SIZE_MAX;
            for (size_t off = span.offset; off < span.offset + span.bytes; ++off) {
                const unsigned char baseByte = off < baseBytes ? base[off] : 0;
                const unsigned char liveByte = current[off];
                const unsigned char afterByte = block.after[off];
                const bool diverged = (liveByte != baseByte) && (liveByte != afterByte);
                if (diverged) {
                    if (runStart == SIZE_MAX) runStart = off;
                } else if (runStart != SIZE_MAX) {
                    if (conflicts) conflicts->push_back({block.allocationIndex, runStart, off - runStart});
                    else return false;
                    runStart = SIZE_MAX;
                }
            }
            if (runStart != SIZE_MAX) {
                if (conflicts) conflicts->push_back({block.allocationIndex, runStart, (span.offset + span.bytes) - runStart});
                else return false;
            }
        }
    }
    return !conflicts || conflicts->empty();
}
bool LegacySceneMemoryView::ApplyDisjointRebase(
    const LegacySceneMemoryEdits& edits,
    std::vector<LegacySceneByteConflict>* conflicts) {
    if (!CheckDisjointRebase(edits, conflicts)) return false;
    for (const auto& block : edits.blocks_) {
        auto* current = impl_->blocks[block.allocationIndex]->data;
        for (const auto& span : block.changed) {
            if (span.bytes) {
                std::memcpy(current + span.offset, block.after.data() + span.offset, span.bytes);
            }
        }
    }
    return true;
}
void LegacySceneMemoryView::Refresh(std::unique_ptr<LegacySceneMemory> incoming) {
    impl_->Thread();
    Require(incoming && !incoming->blocks_.empty(), "legacy view: snapshot required");
    Require(impl_->epoch != UINT64_MAX, "legacy view: publication epoch exhausted");
    Require(!HasChanges(), "legacy view: uncommitted writes require reconciliation");
    Require(!impl_->baseline || incoming->allocations_[0].source == impl_->baseline->allocations_[0].source,
            "legacy view: different scene owner");
    Require(!impl_->baseline || incoming->descriptor_.sceneGeneration > impl_->descriptor.sceneGeneration ||
            (incoming->descriptor_.sceneGeneration == impl_->descriptor.sceneGeneration &&
             incoming->descriptor_.sceneRevision >= impl_->descriptor.sceneRevision),
            "legacy view: stale snapshot generation or revision");
    Require(!impl_->baseline || incoming->geometry_ == impl_->baseline->geometry_,
            "legacy view: snapshot capabilities changed during its lifetime");
    Require(!impl_->baseline || incoming->layout_.version == impl_->baseline->layout_.version,
            "legacy view: MMD layout changed during its lifetime");
    Require(!impl_->baseline || incoming->accessoryMeshes_ == impl_->baseline->accessoryMeshes_,
            "legacy view: mesh capabilities changed during its lifetime");
    for (const auto& mesh : incoming->meshes_) {
        Require(LegacyAccessoryMeshStorageIdle(mesh->baseline) && LegacyAccessoryMeshStorageIdle(mesh->current),
            "legacy view: incoming mesh storage is busy or unowned");
        Require(mesh->image->SameContent(LegacyMeshImage::Capture(*mesh->baseline)) &&
            mesh->image->SameContent(LegacyMeshImage::Capture(*mesh->current)) &&
            mesh->image->SameContent(LegacyMeshImage::Capture(*mesh->source)),
            "legacy view: incoming mesh content changed after capture");
    }
    // Recheck explicit pointer fields without following any mutable pointers.
    incoming->CollectPointers();
    const bool sameGeneration = impl_->baseline &&
        incoming->descriptor_.sceneGeneration == impl_->descriptor.sceneGeneration;
    std::vector<std::pair<std::shared_ptr<ID3DXMesh>, std::shared_ptr<ID3DXMesh>>> replacements;
    if (sameGeneration) for (const auto& next : incoming->meshes_) {
        for (const auto& previous : impl_->baseline->meshes_) if (next->sourceIdentity == previous->sourceIdentity) {
            Require(LegacyAccessoryMeshStorageIdle(previous->current), "legacy view: mesh lock still held during refresh");
            if (!next->image->SameContent(*previous->image)) replacements.emplace_back(previous->current, next->current);
            next->current = previous->current;
            for (const auto allocation : next->allocations)
                reinterpret_cast<mdl::AccessoryRecord*>(incoming->blocks_[allocation].get())->mesh = next->current.get();
            break;
        }
    }
    std::map<Impl::Key, size_t> occurrences;
    std::map<Impl::Key, Impl::Owner> owners;
    std::vector<std::shared_ptr<Impl::Block>> blocks;
    std::vector<MmsLegacyMemoryRangeV1> ranges;
    std::map<uint64_t, uint64_t> translated;
    SYSTEM_INFO info{}; GetSystemInfo(&info);
    size_t reserved = 0, committed = incoming->Bytes();
    const auto count = incoming->blocks_.size();
    blocks.reserve(count); ranges.reserve(count);
    auto group = incoming->modelOwners_.begin();
    for (size_t i = 0; i < count; ++i) {
        const auto& allocation = incoming->allocations_[i];
        if (group != incoming->modelOwners_.end() && i == group->end) ++group;
        const auto* model = group != incoming->modelOwners_.end() && i >= group->first ? &*group : nullptr;
        const auto bytes = static_cast<size_t>(incoming->ranges_[i].byteSize);
        const Impl::Key base{reinterpret_cast<uintptr_t>(allocation.source), reinterpret_cast<uintptr_t>(allocation.type), 0};
        auto key = base;
        std::get<2>(key) = allocation.displaySlot != UINT32_MAX ? allocation.displaySlot : occurrences[base]++;
        // The main-data record itself remains stable across scene replacement.
        if (!i) key = {};
        std::shared_ptr<Impl::Block> target;
        const auto old = impl_->owners.find(key);
        if ((sameGeneration || !i) && old != impl_->owners.end()) {
            const auto* previous = old->second.model;
            if (model ? previous && model->Matches(*previous, allocation) : !previous)
                target = old->second.block;
        }
        const bool pool = allocation.type == AllocationType<mdl::BoneKey>() ||
                          allocation.type == AllocationType<mdl::MorphKey>() ||
                          allocation.type == AllocationType<mdl::DisplayKey>();
        if (target && pool && (allocation.capacityBytes < target->committed ||
                              allocation.capacityBytes > target->capacity)) target.reset();
        // Derived arrays retain a field identity across length changes.
        // Replace on both growth and shrink to avoid exposing a stale tail.
        if (target && target->capacity != allocation.capacityBytes &&
            (allocation.type == AllocationType<SelectionRecord>() ||
             allocation.displaySlot != UINT32_MAX ||
             allocation.type == AllocationType<ProjectedBoneMark>() ||
             allocation.type == AllocationType<ProjectedBoneEdit>() ||
             BoneTrackArray(allocation.type) || MorphTrackArray(allocation.type) ||
             allocation.type == AllocationType<ProjectedKeyIndex>() ||
             allocation.type == AllocationType<mdl::BoneRecord>() ||
             allocation.type == AllocationType<mdl::MorphRecord>() ||
             allocation.type == AllocationType<mdl::DisplayGroup>() ||
             allocation.type == AllocationType<mdl::FrameGroup>())) target.reset();
        const auto capacity = target && !pool ? target->capacity : allocation.capacityBytes;
        Require(capacity >= bytes && capacity >= allocation.capacityBytes,
                "legacy view: source capacity changed without a new allocation identity");
        const auto reservation = target ? target->capacity : Reservation(allocation.type, capacity);
        ChargeViewBlock(reservation, capacity, info.dwPageSize, reserved, committed);
        // The root is touched by every input projection. Track only large
        // dependent allocations owned by the ordinary UI-thread view.
        if (!target) target = std::make_shared<Impl::Block>(reservation, impl_->watchInput && i != 0);
        owners.emplace(key, Impl::Owner{target, model});
        blocks.push_back(target);
        ranges.push_back({reinterpret_cast<uint64_t>(target->data), capacity});
        translated.emplace(incoming->ranges_[i].address, reinterpret_cast<uint64_t>(target->data));
    }
    incoming->RelocatePointers(translated);
    auto descriptor = incoming->descriptor_;
    descriptor.rootPointerAddress = translated.at(descriptor.rootPointerAddress);
    // Prepare free slots only after validation and relocation. Undo extra
    // pages on retained pools if a later allocation fails to commit.
    size_t prepared = 0;
    try {
        for (; prepared < count; ++prepared) blocks[prepared]->Prepare(ranges[prepared].byteSize);
    } catch (...) {
        for (size_t i = 0; i < prepared; ++i)
            blocks[i]->CancelGrowth(ranges[i].byteSize, info.dwPageSize);
        throw;
    }
    auto previous = std::move(impl_->baseline);
    // Publication contains no allocation, callbacks or graph traversal.
    for (const auto& replacement : replacements)
        if (!ExchangeLegacyAccessoryMeshStorage(replacement.first, replacement.second)) std::terminate();
    for (size_t i = 0; i < count; ++i) {
        const auto used = incoming->ranges_[i].byteSize;
        std::memcpy(blocks[i]->data, incoming->blocks_[i].get(), used);
        std::memset(blocks[i]->data + used, 0, ranges[i].byteSize - used);
        blocks[i]->committed = ranges[i].byteSize;
        blocks[i]->Published();
    }
    impl_->owners = std::move(owners);
    impl_->blocks = std::move(blocks);
    impl_->ranges = std::move(ranges);
    impl_->descriptor = descriptor;
    impl_->descriptor.ranges = reinterpret_cast<uint64_t>(impl_->ranges.data());
    impl_->baseline = std::move(incoming);
    ++impl_->epoch;
}
}
