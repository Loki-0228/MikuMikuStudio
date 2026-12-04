#include "legacy_scene_memory.hpp"
#include "legacy_accessory_mesh.hpp"
#include "../legacy_adapter/native_scene.hpp"
#include "mikumikustudio/accessory_layout.hpp"
#include "mikumikustudio/global_key_layout.hpp"
#include "mikumikustudio/owned_text.hpp"
#include "mikumikustudio/pmx21_morph.hpp"
#include <algorithm>
#include <cstring>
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
void Require(bool valid, const char* message = "legacy scene memory: invalid or oversized source") {
    if (!valid) throw std::runtime_error(message);
}
void ChargeViewBlock(size_t capacity, size_t pageSize, size_t& reserved, size_t& committed) {
    constexpr size_t maxReserved = size_t(16) * 1024 * 1024 * 1024;
    constexpr size_t maxCommitted = size_t(1024) * 1024 * 1024;
    Require(capacity <= maxReserved - reserved, "legacy view: reservation budget exceeded");
    reserved += capacity;
    const auto pages = (capacity + pageSize - 1) / pageSize * pageSize;
    Require(committed <= maxCommitted && pages <= maxCommitted - committed, "legacy view: committed memory budget exceeded");
    committed += pages;
}
template<class T> const void* AllocationType() { static unsigned char tag; return &tag; }
template<class T, class Visit> void Pointers(T&, Visit) {}
template<class T, class Visit> void Pointers(T*& value, Visit visit) { visit(&value); }
template<class Visit> void Pointers(MMDAppState& value, Visit visit) {
    for (auto& pointer : value.modelSlots) visit(&pointer);
    for (auto& pointer : value.objectSlots) visit(&pointer);
    for (auto& pointer : value.accKeyTracks) visit(&pointer);
    visit(&value.axisMeshObject); visit(&value.cameraKeyTrack); visit(&value.lightKeyTrack);
    visit(&value.selfShadowKeyTrack); visit(&value.gravityKeyTrack);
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

template<class T> T* LegacySceneMemory::Allocate(size_t count, const void* source, size_t capacity) {
    Require(count <= kByteLimit / sizeof(T) && count <= (byteLimit_ - bytes_) / sizeof(T),
            "legacy scene memory: snapshot byte limit exceeded");
    if (!count) return nullptr;
    const auto size = count * sizeof(T);
    auto block = std::make_unique<unsigned char[]>(size);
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
    auto* result = Allocate<T>(count, source);
    std::memcpy(result, source, count * sizeof(T));
    return result;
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

    // The reference always declares uint32_t[index_count]. PMD in MMS owns
    // uint16_t indices; PMX owns int32_t regardless of its GPU index format.
    auto* indices = Allocate<std::uint32_t>(source.indexCount, source.indices);
    for (size_t i = 0; i < source.indexCount; ++i) {
        const auto index = source.pmxVertices ? static_cast<const std::uint32_t*>(source.indices)[i]
                                             : static_cast<const std::uint16_t*>(source.indices)[i];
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
}

void LegacySceneMemory::Morphs(mdl::ModelRecord& out, const mdl::ModelRecord& source) {
    const auto array = [this](const auto* data, std::int64_t count) {
        Require(count >= 0 && count <= kItemLimit && (!count || data),
                "legacy scene memory: invalid morph array");
        return Copy(data, static_cast<size_t>(count));
    };
    out.morphs = array(source.morphs, source.morphCount);
    for (size_t i = 0; i < source.morphCount; ++i) {
        auto& morph = out.morphs[i];
        morph.jpText = Text(morph.jpText); morph.enText = Text(morph.enText);
        // PMX 2.1 impulse uses the generic count for its own table. PMD and
        // PMX vertex morphs use it for vertex entries; never infer a vertex
        // allocation from the count alone.
        Require(morph.offsetCount >= 0 && morph.offsetCount <= kItemLimit,
                "legacy scene memory: invalid morph offset count");
        morph.vertexEntries = array(morph.vertexEntries, morph.type == 10 ? 0 : morph.offsetCount);
        morph.boneEntries = array(morph.boneEntries, morph.boneCount);
        morph.groupEntries = array(morph.groupEntries, morph.groupCount);
        for (size_t family = 0; family < 5; ++family)
            morph.uvEntries[family] = array(morph.uvEntries[family], morph.uvCounts[family]);
        morph.materialEntries = array(morph.materialEntries, morph.materialCount);
        // The old reserved type-9 table has no allocation path in MMS. Modern
        // flip morphs use groupEntries, and impulse2Entries owns typed records.
        Require(!morph.impulseEntries, "legacy scene memory: unknown legacy impulse allocation");
        Require(morph.type == 10 || !morph.impulse2Entries,
                "legacy scene memory: unexpected impulse allocation");
        morph.impulse2Entries = reinterpret_cast<unsigned char*>(array(
            reinterpret_cast<const pmx21::Impulse*>(morph.impulse2Entries),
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

mdl::ModelRecord* LegacySceneMemory::Model(const mdl::ModelRecord& source, const LegacyMemoryCapacities::Model& caps) {
    Require(source.boneCount <= 65535 && source.morphCount <= 65535 &&
            source.ikChainCount <= source.boneCount && source.boneOrderCount <= source.boneCount + 1);
    auto* out = Allocate<mdl::ModelRecord>(1, &source);
    // Names are 50-byte legacy fields; the native declaration splits their
    // tail into padding, which still contains the rest of a long model name.
    std::memcpy(out->name, source.name, 50);
    std::memcpy(out->nameEn, source.nameEn, 50);
#define FIELD(name) std::memcpy(&out->name, &source.name, sizeof(out->name))
    FIELD(path); FIELD(comment); FIELD(commentEn);
    FIELD(boneCount); FIELD(morphCount); FIELD(ikChainCount);
    FIELD(selectedBone); FIELD(selectedMorphs); FIELD(boneListSelLine);
    FIELD(boneListRowType); FIELD(boneListRowRecord); FIELD(boneListRows); FIELD(boneListPos);
    FIELD(maxFrame); FIELD(loadComplete); FIELD(displayState); FIELD(displayKeyframesPresent);
    FIELD(boneOrderCount); FIELD(centerBone); FIELD(frameRegistrationSelection);
    FIELD(localTransforms); FIELD(poseHistory); FIELD(maxBoneLayer); FIELD(searchCursor);
    FIELD(displayKeyCursor); FIELD(displayTrackActive);
#undef FIELD
    if (geometry_) { Geometry(*out, source); Morphs(*out, source); }
    Require(!source.boneCount || (source.boneTable && source.boneKeys));
    Require(!source.morphCount || source.morphKeys);
    out->boneTable = Copy(source.boneTable, source.boneCount);
    for (size_t i = 0; i < source.boneCount; ++i) {
        auto& bone = out->boneTable[i];
        bone.jpText = Text(bone.jpText); bone.enText = Text(bone.enText);
        Require(bone.ikLinkCount >= 0 && size_t(bone.ikLinkCount) <= source.boneCount);
        bone.ikLinks = Copy(bone.ikLinks, bone.ikLinkCount);
    }
    out->boneSelection = Copy(source.boneSelection, source.boneCount);
    out->bonePhysicsState = Copy(source.bonePhysicsState, source.boneCount);
    out->boneKeyIndices = Copy(source.boneKeyIndices, source.boneCount);
    out->morphKeyIndices = Copy(source.morphKeyIndices, source.morphCount);
    out->boneKeyCursors = Copy(source.boneKeyCursors, source.boneCount);
    out->boneTrackActive = Copy(source.boneTrackActive, source.boneCount);
    out->morphKeyCursors = Copy(source.morphKeyCursors, source.morphCount);
    out->morphTrackActive = Copy(source.morphTrackActive, source.morphCount);
    out->ikChains = Copy(source.ikChains, source.ikChainCount);
    if (out->ikChains) for (size_t i = 0; i < source.ikChainCount; ++i) {
        auto& chain = out->ikChains[i];
        Require(chain.linkCount <= source.boneCount && (!chain.linkCount || chain.links));
        chain.links = Copy(chain.links, chain.linkCount);
    }
    out->boneOrderTable = Copy(static_cast<const mdl::BoneOrderEntry*>(source.boneOrderTable), source.boneOrderCount);
    size_t count = 0;
    out->boneKeys = Keys(source.boneKeys, caps.bones, source.boneCount, count);
    // This legacy bitmap has a fixed 600000-slot extent. The exported range
    // table carries the true extent of larger, dynamically grown key pools.
    if (out->boneKeys) {
        for (size_t head = 0; head < source.boneCount; ++head) {
            size_t index = head;
            do {
                if (index < sizeof(out->keyVisitMap)) out->keyVisitMap[index] = 1;
                index = out->boneKeys[index].next;
            } while (index);
        }
    }
    out->morphKeys = Keys(source.morphKeys, caps.morphs, source.morphCount, count);
    out->displayKeys = Keys(source.displayKeys, caps.display, source.displayKeys ? 1 : 0, count);
    for (size_t i = 0; i < count; ++i) {
        auto& key = out->displayKeys[i];
        key.ikStates = Copy(key.ikStates, source.ikChainCount);
        key.selectorStates = Copy(key.selectorStates, source.boneOrderCount);
    }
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
    FIELD(order); FIELD(additiveBlend); FIELD(opacity); FIELD(materialCount);
    FIELD(currentMaterial); FIELD(rowSelected);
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
                                   EditorFlagsProjector editorFlags)
    : byteLimit_(geometry ? 4 * kByteLimit : kByteLimit), geometry_(geometry), accessoryMeshes_(accessoryMeshes) {
    static_assert(sizeof(void*) == 8, "MMD 9.32 memory contract is x64");
    lightSource_ = sceneLight; lightIdentity_ = caps.lightIdentity;
    std::memcpy(lightColor_.data(), source.lightColor, sizeof(source.lightColor));
    root_ = Allocate<MMDAppState>(1, &source);
    root_->slotIdx = source.slotIdx;
    root_->editMode = source.editMode;
    root_->currentFrame = source.currentFrame;
    root_->timelineStartFrame = source.timelineStartFrame;
    root_->englishUI = source.englishUI != 0;
    // The reference and host have equal total size, but padding differs inside
    // the camera block. Serialize audited scalar destinations individually;
    // copying the host block would silently shift fields and expose pointers.
#define MMS_LEGACY_ROOT_FIELD(reference, native, destinationOffset, type) \
    { \
        static_assert(destinationOffset + sizeof(type) <= sizeof(MMDAppState)); \
        if (!editorFlags || std::none_of(std::begin(facade_native::editorFlags), std::end(facade_native::editorFlags), \
                [](const auto& field) { return field.offset == destinationOffset; })) { \
            const type value = static_cast<type>(source.native); \
            std::memcpy(reinterpret_cast<unsigned char*>(root_) + destinationOffset, &value, sizeof(value)); \
        } \
    }
#include "legacy_root_fields.inc"
#undef MMS_LEGACY_ROOT_FIELD
    if (editorFlags) Require(editorFlags(root_, sizeof(MMDAppState)) == MMS_OK,
        "legacy scene memory: native editor flags unavailable");
    // The x64 host keeps the actual D3D light outside MMDAppState. Never use
    // its obsolete in-blob padding as a light, or synthesize missing fields.
    static_assert(sizeof(D3DLIGHT9) == 104);
    if (sceneLight) std::memcpy(reinterpret_cast<unsigned char*>(root_) + 0x9F04C,
                               sceneLight, sizeof(*sceneLight));
    for (size_t i = 0; i < 255; ++i) {
        if (source.modelSlots[i]) {
            const auto& model = *static_cast<const mdl::ModelRecord*>(source.modelSlots[i]);
            root_->modelSlots[i] = Model(model, caps.models[i]);
            boneSources_[i] = {&model, model.boneTable, model.bonePhysicsState,
                caps.models[i].boneIdentity, model.boneCount, model.physicsMode};
            morphSources_[i] = {&model, model.morphs, caps.models[i].morphIdentity, model.morphCount};
        }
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
        accessories.emplace(sourceObject, copy);
        return copy;
    };
    for (size_t i = 0; i < 255; ++i) root_->objectSlots[i] = accessory(source.objectSlots[i]);
    root_->axisMeshObject = accessory(source.axisMeshObject);
    root_->displayObjectListScrollPosition = source.displayObjectListScrollPosition;
    root_->displayObjectListMatchCount = source.displayObjectListMatchCount;
    std::memcpy(root_->jointLineMap, source.jointLineMap, sizeof(root_->jointLineMap));
    root_->selectedObjectSlot = source.selectedObjectSlot;
    root_->lastRegisteredFrame = source.lastRegisteredFrame;
    size_t count = 0;
    root_->cameraKeyTrack = Keys(static_cast<const mdl::CameraKey*>(source.cameraKeyTrack), caps.camera, source.cameraKeyTrack ? 1 : 0, count);
    root_->lightKeyTrack = Keys(static_cast<const mdl::LightKey*>(source.lightKeyTrack), caps.light, source.lightKeyTrack ? 1 : 0, count);
    root_->selfShadowKeyTrack = Keys(static_cast<const mdl::SelfShadowKey*>(source.selfShadowKeyTrack), caps.shadow, source.selfShadowKeyTrack ? 1 : 0, count);
    // mmd_plugin.h exposes shadow_mode as an int; MMS stores a byte followed
    // by padding. Do not publish stale padding as the upper bytes of its value.
    auto* shadows = static_cast<mdl::SelfShadowKey*>(root_->selfShadowKeyTrack);
    for (size_t i = 0; i < count; ++i)
        std::memset(shadows[i].reserved0, 0, sizeof(shadows[i].reserved0));
    root_->gravityKeyTrack = Keys(static_cast<const mdl::GravityKey*>(source.gravityKeyTrack), caps.gravity, source.gravityKeyTrack ? 1 : 0, count);
    for (size_t i = 0; i < 255; ++i) {
        root_->accKeyTracks[i] = Keys(static_cast<const mdl::AccessoryKey*>(source.accKeyTracks[i]), caps.accessories[i], source.accKeyTracks[i] ? 1 : 0, count);
    }
    auto** anchor = Allocate<MMDAppState*>(1, &source);
    *anchor = root_;
    CollectPointers();
    descriptor_ = {MMS_LEGACY_MEMORY_MAGIC, sizeof(descriptor_), MMS_LEGACY_MEMORY_VERSION,
        generation, revision, reinterpret_cast<uint64_t>(anchor),
        reinterpret_cast<uint64_t>(ranges_.data()), static_cast<uint32_t>(ranges_.size()), sizeof(void*)};
}

size_t LegacySceneMemory::WorkerViewBytes() const {
    Require(!blocks_.empty(), "legacy worker view: frozen snapshot required");
    Require(meshes_.empty(), "legacy worker view: CPU-only snapshot required");
    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    size_t reserved = 0, committed = Bytes();
    for (const auto& allocation : allocations_)
        ChargeViewBlock(allocation.capacityBytes, info.dwPageSize, reserved, committed);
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
    copy->geometry_ = geometry_;
    copy->byteLimit_ = byteLimit_;
    copy->bytes_ = bytes_;
    // Allocation source addresses are opaque identity keys for stable view
    // updates. Host-only bone, morph and light writeback evidence stays empty.
    copy->allocations_ = allocations_;
    copy->ranges_.reserve(ranges_.size());
    copy->blocks_.reserve(blocks_.size());
    std::map<uint64_t, uint64_t> addresses;
    for (size_t i = 0; i < blocks_.size(); ++i) {
        const auto bytes = static_cast<size_t>(ranges_[i].byteSize);
        auto block = std::make_unique<unsigned char[]>(bytes);
        std::memcpy(block.get(), blocks_[i].get(), bytes);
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
        explicit Block(size_t bytes) : capacity(bytes) {
            data = static_cast<unsigned char*>(VirtualAlloc(nullptr, bytes, MEM_RESERVE, PAGE_NOACCESS));
            Require(data != nullptr, "legacy view: cannot reserve allocation");
        }
        ~Block() { if (data) VirtualFree(data, 0, MEM_RELEASE); }
        void Commit(size_t bytes) {
            Require(bytes <= capacity, "legacy view: source grew beyond its stable allocation");
            if (bytes <= committed) return;
            Require(VirtualAlloc(data, bytes, MEM_COMMIT, PAGE_READWRITE) != nullptr,
                    "legacy view: cannot commit allocation");
            committed = bytes;
        }
    };
    DWORD thread = GetCurrentThreadId();
    const std::shared_ptr<const unsigned char> identity = std::make_shared<const unsigned char>(0);
    uint64_t epoch = 0;
    std::unique_ptr<LegacySceneMemory> baseline;
    std::map<Key, std::shared_ptr<Block>> owners;
    std::vector<std::shared_ptr<Block>> blocks;
    std::vector<MmsLegacyMemoryRangeV1> ranges;
    MmsLegacyMemorySnapshotV1 descriptor{};
    void Thread() const { Require(thread == GetCurrentThreadId(), "legacy view: owner thread required"); }
};
LegacySceneMemoryView::LegacySceneMemoryView() : impl_(std::make_unique<Impl>()) {}
LegacySceneMemoryView::~LegacySceneMemoryView() = default;
void* LegacySceneMemoryView::Root() const {
    impl_->Thread();
    return impl_->blocks.empty() ? nullptr : impl_->blocks.front()->data;
}
const MmsLegacyMemorySnapshotV1& LegacySceneMemoryView::Descriptor() const { impl_->Thread(); return impl_->descriptor; }
bool LegacySceneMemoryView::HasChanges() const {
    impl_->Thread();
    if (!impl_->baseline) return false;
    for (size_t i = 0; i < impl_->blocks.size(); ++i) {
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
bool LegacySceneMemoryView::BoneSourceCurrent(unsigned slot, const mdl::ModelRecord& model, uint64_t keyIdentity) const {
    impl_->Thread();
    if (!impl_->baseline || slot >= impl_->baseline->boneSources_.size()) return false;
    const auto& saved = impl_->baseline->boneSources_[slot];
    if (saved.model != &model || saved.bones != model.boneTable || saved.dirty != model.bonePhysicsState ||
        saved.count != model.boneCount || saved.physicsMode != model.physicsMode || !saved.keyIdentity ||
        saved.keyIdentity != keyIdentity) return false;
    const auto baseline = [&](const void* source, const std::type_info& type, size_t bytes) -> const unsigned char* {
        const unsigned char* found = nullptr;
        for (size_t i = 0; i < impl_->blocks.size(); ++i) {
            const auto& allocation = impl_->baseline->allocations_[i];
            if (allocation.source != source || *allocation.storageType != type) continue;
            if (found || allocation.count * allocation.elementBytes != bytes) return nullptr;
            found = impl_->baseline->blocks_[i].get();
        }
        return found;
    };
    const auto pointerMatches = [&](const void* source, const unsigned char* field) {
        const void* projected = nullptr; std::memcpy(&projected, field, sizeof(projected));
        if (!source || !projected) return source == projected;
        for (size_t i = 0; i < impl_->blocks.size(); ++i)
            if (impl_->blocks[i]->data == projected) return impl_->baseline->allocations_[i].source == source;
        return false;
    };
    const auto* bones = baseline(model.boneTable, typeid(mdl::BoneRecord), model.boneCount * sizeof(mdl::BoneRecord));
    if (!bones) return false;
    const size_t pointers[]{offsetof(mdl::BoneRecord, jpText), offsetof(mdl::BoneRecord, enText), offsetof(mdl::BoneRecord, ikLinks)};
    for (unsigned i = 0; i < model.boneCount; ++i) {
        const auto* live = reinterpret_cast<const unsigned char*>(&model.boneTable[i]);
        const auto* old = bones + i * sizeof(mdl::BoneRecord);
        size_t start = 0;
        for (const auto offset : pointers) {
            if (std::memcmp(live + start, old + start, offset - start)) return false;
            const void* source = nullptr; std::memcpy(&source, live + offset, sizeof(source));
            if (!pointerMatches(source, old + offset)) return false;
            start = offset + sizeof(void*);
        }
        if (std::memcmp(live + start, old + start, sizeof(mdl::BoneRecord) - start)) return false;
    }
    if (model.bonePhysicsState) {
        const auto* flags = baseline(model.bonePhysicsState, typeid(unsigned char), model.boneCount);
        if (!flags || std::memcmp(flags, model.bonePhysicsState, model.boneCount)) return false;
    }
    return true;
}
bool LegacySceneMemoryView::MorphSourceCurrent(unsigned slot, const mdl::ModelRecord& model, uint64_t keyIdentity) const {
    impl_->Thread();
    if (!impl_->baseline || slot >= impl_->baseline->morphSources_.size()) return false;
    const auto& saved = impl_->baseline->morphSources_[slot];
    if (saved.model != &model || saved.morphs != model.morphs || saved.count != model.morphCount ||
        !saved.keyIdentity || saved.keyIdentity != keyIdentity || !model.morphs) return false;
    const unsigned char* baseline = nullptr;
    for (size_t i = 0; i < impl_->blocks.size(); ++i) {
        const auto& allocation = impl_->baseline->allocations_[i];
        if (allocation.source != model.morphs || *allocation.storageType != typeid(mdl::MorphRecord)) continue;
        if (baseline || allocation.count != model.morphCount || allocation.elementBytes != sizeof(mdl::MorphRecord)) return false;
        baseline = impl_->baseline->blocks_[i].get();
    }
    if (!baseline) return false;
    for (unsigned index = 0; index < model.morphCount; ++index) {
        mdl::MorphRecord live;
        std::memcpy(&live, model.morphs + index, sizeof(live));
        const auto* old = baseline + index * sizeof(live);
        bool valid = true;
        Pointers(live, [&](auto* field) {
            const auto offset = reinterpret_cast<const unsigned char*>(field) - reinterpret_cast<const unsigned char*>(&live);
            const void* source = nullptr; const void* projected = nullptr;
            std::memcpy(&source, field, sizeof(source)); std::memcpy(&projected, old + offset, sizeof(projected));
            bool matches = source == nullptr && projected == nullptr;
            if (source && projected) for (size_t i = 0; i < impl_->blocks.size(); ++i)
                if (impl_->blocks[i]->data == projected && impl_->baseline->allocations_[i].source == source) matches = true;
            valid &= matches;
            // Normalize only verified pointer identities in this stack copy;
            // never follow either the plugin's pointers or unverified targets.
            std::memcpy(field, &projected, sizeof(projected));
        });
        if (!valid || std::memcmp(&live, old, sizeof(live))) return false;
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
    impl_->Thread();
    if (!impl_->baseline || edits.owner_ != impl_->identity || edits.epoch_ != impl_->epoch) return false;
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
    std::map<Impl::Key, std::shared_ptr<Impl::Block>> owners;
    std::vector<std::shared_ptr<Impl::Block>> blocks;
    std::vector<MmsLegacyMemoryRangeV1> ranges;
    std::map<uint64_t, uint64_t> translated;
    SYSTEM_INFO info{}; GetSystemInfo(&info);
    size_t reserved = 0, committed = incoming->Bytes();
    const auto count = incoming->blocks_.size();
    blocks.reserve(count); ranges.reserve(count);
    for (size_t i = 0; i < count; ++i) {
        const auto& allocation = incoming->allocations_[i];
        const auto bytes = static_cast<size_t>(incoming->ranges_[i].byteSize);
        const Impl::Key base{reinterpret_cast<uintptr_t>(allocation.source), reinterpret_cast<uintptr_t>(allocation.type), 0};
        auto key = base;
        std::get<2>(key) = occurrences[base]++;
        // The main-data record itself remains stable across scene replacement.
        if (!i) key = {};
        std::shared_ptr<Impl::Block> target;
        const auto old = impl_->owners.find(key);
        if ((sameGeneration || !i) && old != impl_->owners.end()) target = old->second;
        const auto capacity = target ? target->capacity : allocation.capacityBytes;
        Require(capacity >= bytes && capacity >= allocation.capacityBytes,
                "legacy view: source capacity changed without a new allocation identity");
        ChargeViewBlock(capacity, info.dwPageSize, reserved, committed);
        if (!target) target = std::make_shared<Impl::Block>(capacity);
        // Native code may inspect or edit a free pool slot. Keep the whole
        // declared capacity accessible and include its zero tail in change detection.
        target->Commit(capacity);
        owners.emplace(key, target);
        blocks.push_back(target);
        ranges.push_back({reinterpret_cast<uint64_t>(target->data), capacity});
        translated.emplace(incoming->ranges_[i].address, reinterpret_cast<uint64_t>(target->data));
    }
    incoming->RelocatePointers(translated);
    auto descriptor = incoming->descriptor_;
    descriptor.rootPointerAddress = translated.at(descriptor.rootPointerAddress);
    auto previous = std::move(impl_->baseline);
    // Publication contains no allocation, callbacks or graph traversal.
    for (const auto& replacement : replacements)
        if (!ExchangeLegacyAccessoryMeshStorage(replacement.first, replacement.second)) std::terminate();
    for (size_t i = 0; i < count; ++i) {
        const auto used = incoming->ranges_[i].byteSize;
        std::memcpy(blocks[i]->data, incoming->blocks_[i].get(), used);
        std::memset(blocks[i]->data + used, 0, ranges[i].byteSize - used);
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
