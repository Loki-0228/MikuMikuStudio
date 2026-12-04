#include "scene_live_index.hpp"
#include "common.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/plugin_scene.hpp"
#include "mikumikustudio/scene_metadata_read.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/accessory_layout.hpp"
#include "mikumikustudio/mesh_bake_cache.hpp"
#include "mikumikustudio/native_mesh.hpp"
#include "mikumikustudio/text_encoding.hpp"
#include "mikumikustudio/ui_language.hpp"
#include <array>
#include <cwchar>
#include <iterator>
#include <limits>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace mikumikustudio::plugins {
namespace {
struct IdHash {
    size_t operator()(MmsId id) const noexcept {
        const auto mixed = id.lo ^ (id.hi + UINT64_C(0x9e3779b97f4a7c15) + (id.lo << 6) + (id.lo >> 2));
        return static_cast<size_t>(mixed);
    }
};
struct IdEqual {
    bool operator()(MmsId a, MmsId b) const noexcept { return a.lo == b.lo && a.hi == b.hi; }
};
bool Equal(MmsObjectRef a, MmsObjectRef b) noexcept {
    return IdEqual{}(a.id, b.id) && a.generation == b.generation;
}
bool EmptyId(MmsId id) noexcept { return !id.lo && !id.hi; }
constexpr uint32_t slotCount = 255;
// Bound the retained identity-vector storage independently of live model
// geometry. Describe can refuse a corrupt/oversized count before registering
// millions of element identities or attempting an unbounded allocation.
constexpr uint64_t boneIdentityByteLimit = UINT64_C(64) * 1024 * 1024;
static_assert(kModelSlotCount == slotCount, "live discovery follows the actual host slot arrays");
}

struct SceneLiveIndex::Impl {
    struct Observed {
        MmsSceneLiveObjectV1 record{};
        const void* token = nullptr;
        const mdl::BoneRecord* bones = nullptr;
        uint32_t slot = 0;
    };
    struct Entry : Observed {
        std::shared_ptr<const std::vector<MmsId>> boneIds;
    };
    struct Location { uint32_t kind, index; };
    struct State {
        uint64_t scene = 0, revision = 0;
        std::vector<Entry> models, accessories;
        std::unordered_map<MmsId, Location, IdHash, IdEqual> byId;
        std::unordered_map<const void*, Location> byToken;
        std::array<int32_t, slotCount> modelSlots{};
        State() { modelSlots.fill(-1); }
        const Entry& At(Location location) const noexcept {
            return (location.kind == MMS_OBJECT_MODEL ? models : accessories)[location.index];
        }
    };
    MMDApp* const app;
    const DWORD thread = GetCurrentThreadId();
    ObjectIdentity objectIdentity;
    BoneIdentity boneIdentity;
    ElementIdentity elementIdentity;
    State state;
    bool prepared = false, describing = false, naming = false;

    Impl(MMDApp* a, ObjectIdentity object, BoneIdentity bone, ElementIdentity element)
        : app(a), objectIdentity(std::move(object)), boneIdentity(std::move(bone)),
          elementIdentity(std::move(element)) {}
    bool MetadataReadable() const noexcept {
        return app && !app->sceneRecoveryPending &&
            ((app->WindowLayoutReady() && !app->SceneMutationInProgress()) || SceneMetadataReadAllowed(app));
    }
    MmsResult Ready() const noexcept {
        if (GetCurrentThreadId() != thread) return MMS_E_THREAD;
        if (!MetadataReadable()) return MMS_E_NOT_READY;
        return describing || naming ? MMS_E_BUSY : MMS_OK;
    }
    const void* Token(uint32_t kind, uint32_t slot) const noexcept {
        return kind == MMS_OBJECT_MODEL ? static_cast<const void*>(app->ModelSlot(slot)) : app->AccessorySlot(slot);
    }
    bool Current(const Observed& entry) const noexcept {
        if (Token(entry.record.kind, entry.slot) != entry.token) return false;
        MmsObjectRef current{};
        if (!FindSceneObjectIdentity(entry.token, current) || !Equal(current, entry.record.object)) return false;
        if (entry.record.kind == MMS_OBJECT_MODEL) {
            const auto* model = mdl::Mdl(static_cast<const unsigned char*>(entry.token));
            if (model->boneTable != entry.bones || model->boneCount != entry.record.boneCount) return false;
        }
        return true;
    }
    static bool SameLayout(const Observed& a, const Observed& b) noexcept {
        return a.record.kind == b.record.kind && Equal(a.record.object, b.record.object) &&
            a.record.boneCount == b.record.boneCount && a.token == b.token && a.bones == b.bones;
    }
    static bool Same(const Observed& a, const Observed& b) noexcept {
        return SameLayout(a, b) && a.slot == b.slot;
    }
    MmsResult ReadReady() const noexcept {
        if (const auto status = Ready()) return status;
        if (!prepared) return MMS_E_NOT_READY;
        return app->SceneGeneration() == state.scene ? MMS_OK : MMS_E_STALE;
    }
};

SceneLiveIndex::SceneLiveIndex(MMDApp* app, ObjectIdentity object, BoneIdentity bone, ElementIdentity element)
    : impl_(std::make_unique<Impl>(app, std::move(object), std::move(bone), std::move(element))) {}
SceneLiveIndex::~SceneLiveIndex() = default;

MmsResult SceneLiveIndex::Describe(MmsSceneObjectListV1& out) noexcept {
    auto& s = *impl_;
    if (const auto status = s.Ready()) return status;
    if (!Valid(&out)) return MMS_E_ARGUMENT;
    if (!s.objectIdentity || !s.boneIdentity) return MMS_E_NOT_READY;
    s.describing = true;
    struct Guard { bool& busy; ~Guard() { busy = false; } } guard{s.describing};
    return Boundary([&]() -> MmsResult {
        const auto scene = s.app->SceneGeneration();
        std::array<Impl::Observed, slotCount * 2> observed{};
        uint32_t models = 0, accessories = 0, size = 0;
        uint64_t boneCount = 0;
        for (const auto kind : {MMS_OBJECT_MODEL, MMS_OBJECT_ACCESSORY}) {
            for (uint32_t slot = 0; slot < slotCount; ++slot) {
                const auto* token = s.Token(kind, slot);
                if (!token) continue;
                auto& row = observed[size++];
                row.token = token; row.slot = slot;
                row.record.h = Header<MmsSceneLiveObjectV1>();
                row.record.kind = kind;
                row.record.object = s.objectIdentity(token);
                if (EmptyId(row.record.object.id) || !row.record.object.generation) return MMS_E_FAILED;
                if (s.prepared && scene != s.state.scene) {
                    const auto retired = s.state.byId.find(row.record.object.id);
                    if (retired != s.state.byId.end() &&
                        Equal(s.state.At(retired->second).record.object, row.record.object))
                        return MMS_E_STALE;
                }
                if (kind == MMS_OBJECT_MODEL) {
                    const auto* model = mdl::Mdl(static_cast<const unsigned char*>(token));
                    row.bones = model->boneTable;
                    row.record.boneCount = model->boneCount;
                    if (row.record.boneCount && !row.bones) return MMS_E_NOT_READY;
                    if (row.record.boneCount > boneIdentityByteLimit / sizeof(MmsId) - boneCount)
                        return MMS_E_MEMORY;
                    boneCount += row.record.boneCount;
                    ++models;
                } else ++accessories;
            }
        }
        if (GetCurrentThreadId() != s.thread || s.app->SceneGeneration() != scene || !s.MetadataReadable()) return MMS_E_STALE;
        for (uint32_t i = 0; i < size; ++i) if (!s.Current(observed[i])) return MMS_E_STALE;
        bool changed = !s.prepared || scene != s.state.scene ||
            models != s.state.models.size() || accessories != s.state.accessories.size();
        if (!changed) {
            for (uint32_t i = 0; i < models && !changed; ++i)
                changed = !Impl::Same(observed[i], s.state.models[i]);
            for (uint32_t i = 0; i < accessories && !changed; ++i)
                changed = !Impl::Same(observed[models + i], s.state.accessories[i]);
        }
        if (!changed) {
            out = {Header<MmsSceneObjectListV1>(), s.state.revision, models, accessories};
            return MMS_OK;
        }
        if (s.state.revision == UINT64_MAX) return MMS_E_NOT_READY;
        Impl::State candidate;
        candidate.scene = scene; candidate.revision = s.state.revision + 1;
        candidate.models.reserve(models); candidate.accessories.reserve(accessories);
        candidate.byId.reserve(size); candidate.byToken.reserve(size);
        for (uint32_t i = 0; i < size; ++i) {
            Impl::Entry entry;
            static_cast<Impl::Observed&>(entry) = observed[i];
            if (s.prepared && scene == s.state.scene) {
                const auto found = s.state.byToken.find(entry.token);
                if (found != s.state.byToken.end()) {
                    const auto& previous = s.state.At(found->second);
                    if (Impl::SameLayout(entry, previous)) entry.boneIds = previous.boneIds;
                }
            }
            auto& target = entry.record.kind == MMS_OBJECT_MODEL ? candidate.models : candidate.accessories;
            const Impl::Location location{entry.record.kind, static_cast<uint32_t>(target.size())};
            if (!candidate.byId.emplace(entry.record.object.id, location).second ||
                !candidate.byToken.emplace(entry.token, location).second) return MMS_E_FAILED;
            if (entry.record.kind == MMS_OBJECT_MODEL) candidate.modelSlots[entry.slot] = static_cast<int32_t>(target.size());
            target.push_back(std::move(entry));
        }
        // Old vectors are reused unchanged. Only newly discovered bone layouts
        // register identities; all allocation and collision checks precede the
        // state swap, including the reverse lookup tables used by live reads.
        std::unordered_set<MmsId, IdHash, IdEqual> used;
        used.reserve(size);
        for (const auto& row : candidate.byId) used.insert(row.first);
        uint64_t boneBytes = 0;
        for (auto& entry : candidate.models) {
            if (!entry.boneIds) {
                auto ids = std::make_shared<std::vector<MmsId>>();
                if (entry.record.boneCount > ids->max_size()) return MMS_E_MEMORY;
                ids->reserve(entry.record.boneCount);
                for (uint32_t bone = 0; bone < entry.record.boneCount; ++bone)
                    ids->push_back(s.boneIdentity(entry.token, bone));
                entry.boneIds = std::move(ids);
            }
            if (entry.boneIds->size() != entry.record.boneCount) return MMS_E_FAILED;
            if (entry.boneIds->capacity() > (boneIdentityByteLimit - boneBytes) / sizeof(MmsId))
                return MMS_E_MEMORY;
            boneBytes += entry.boneIds->capacity() * sizeof(MmsId);
            for (const auto id : *entry.boneIds)
                if (EmptyId(id) || !used.insert(id).second) return MMS_E_FAILED;
        }
        if (GetCurrentThreadId() != s.thread || s.app->SceneGeneration() != scene || !s.MetadataReadable()) return MMS_E_STALE;
        for (uint32_t i = 0; i < size; ++i) if (!s.Current(observed[i])) return MMS_E_STALE;
        // Standard allocators and the nonthrowing hash/comparator make these
        // swaps a publication step with no fallible work left afterwards.
        s.state.models.swap(candidate.models); s.state.accessories.swap(candidate.accessories);
        s.state.byId.swap(candidate.byId); s.state.byToken.swap(candidate.byToken);
        s.state.modelSlots.swap(candidate.modelSlots);
        s.state.scene = candidate.scene; s.state.revision = candidate.revision; s.prepared = true;
        out = {Header<MmsSceneObjectListV1>(), s.state.revision, models, accessories};
        return MMS_OK;
    });
}

MmsResult SceneLiveIndex::Read(uint64_t revision, uint32_t kind, uint32_t first, uint32_t count,
                              MmsSceneLiveObjectV1* out) noexcept {
    const auto& s = *impl_;
    if (const auto status = s.ReadReady()) return status;
    if (kind != MMS_OBJECT_MODEL && kind != MMS_OBJECT_ACCESSORY) return MMS_E_ARGUMENT;
    if (revision != s.state.revision) return MMS_E_STALE;
    const auto& rows = kind == MMS_OBJECT_MODEL ? s.state.models : s.state.accessories;
    if (first > rows.size() || count > rows.size() - first || (count && !out)) return MMS_E_ARGUMENT;
    for (uint32_t i = 0; i < count; ++i) if (!s.Current(rows[first + i])) return MMS_E_STALE;
    if (GetCurrentThreadId() != s.thread || !s.MetadataReadable() || s.app->SceneGeneration() != s.state.scene)
        return MMS_E_STALE;
    for (uint32_t i = 0; i < count; ++i) out[i] = rows[first + i].record;
    return MMS_OK;
}

MmsResult SceneLiveIndex::Attachment(MmsObjectRef object, MmsSceneAttachmentV1& out) noexcept {
    const auto& s = *impl_;
    if (const auto status = s.ReadReady()) return status;
    if (!Valid(&out) || EmptyId(object.id) || !object.generation) return MMS_E_ARGUMENT;
    const auto found = s.state.byId.find(object.id);
    if (found == s.state.byId.end()) return MMS_E_NOT_FOUND;
    const auto& source = s.state.At(found->second);
    if (!Equal(source.record.object, object) || !s.Current(source)) return MMS_E_STALE;
    if (source.record.kind != MMS_OBJECT_ACCESSORY) return MMS_E_UNSUPPORTED;
    const auto& accessory = *static_cast<const mdl::AccessoryRecord*>(source.token);
    MmsSceneAttachmentV1 value{Header<MmsSceneAttachmentV1>()};
    value.parentBoneIndex = UINT32_MAX;
    if (accessory.parentModel == -1) {
        if (!s.MetadataReadable() || s.app->SceneGeneration() != s.state.scene || !s.Current(source)) return MMS_E_STALE;
        out = value; return MMS_OK;
    }
    if (accessory.parentModel < -1) return MMS_E_NOT_READY;
    const auto parentSlot = static_cast<uint32_t>(accessory.parentModel);
    if (parentSlot >= slotCount || !s.app->ModelSlot(parentSlot)) return MMS_E_NOT_READY;
    const auto parentIndex = s.state.modelSlots[parentSlot];
    if (parentIndex < 0) return MMS_E_STALE;
    const auto& parent = s.state.models[static_cast<uint32_t>(parentIndex)];
    if (!s.Current(parent)) return MMS_E_STALE;
    if (accessory.parentBone < 0 || static_cast<uint32_t>(accessory.parentBone) >= parent.record.boneCount ||
        !parent.boneIds || parent.boneIds->size() != parent.record.boneCount) return MMS_E_NOT_READY;
    value.parentObject = parent.record.object;
    value.parentBoneIndex = static_cast<uint32_t>(accessory.parentBone);
    value.parentBone = (*parent.boneIds)[value.parentBoneIndex];
    if (!s.MetadataReadable() || s.app->SceneGeneration() != s.state.scene || !s.Current(source) || !s.Current(parent))
        return MMS_E_STALE;
    out = value;
    return MMS_OK;
}

MmsResult SceneLiveIndex::Name(const MmsSceneNameQueryV1& request,
                               MmsSceneNameInfoV1& out, std::string& text) noexcept {
    auto& s = *impl_;
    if (const auto status = s.Ready()) return status;
    if (!Valid(&request) || !Valid(&out)) return MMS_E_ARGUMENT;
    // Identity preparation is a host callback. Preserve the caller's request
    // before it runs, and refuse recursive discovery/name reads until publish.
    const auto query = request;
    if (EmptyId(query.object.id) || !query.object.generation ||
        query.kind > MMS_SCENE_NAME_RENDER_MATERIAL || query.language > MMS_SCENE_NAME_UI ||
        query.form > MMS_SCENE_NAME_DISPLAY || (query.kind == MMS_SCENE_NAME_OBJECT && query.index))
        return MMS_E_ARGUMENT;
    if (query.kind == MMS_SCENE_NAME_RENDER_MATERIAL && !EmptyId(query.expectedElement))
        return MMS_E_UNSUPPORTED;
    // A caller may already own a native reference from a snapshot or another
    // scene service without ever using live enumeration. Prepare only the
    // metadata index when that reference cannot be resolved by its current
    // cache; an unrelated import does not force every valid name read to scan.
    const auto cached = s.state.byId.find(query.object.id);
    const bool previouslyKnown = cached != s.state.byId.end();
    if (!s.prepared || s.app->SceneGeneration() != s.state.scene ||
        cached == s.state.byId.end() || !s.Current(s.state.At(cached->second))) {
        MmsSceneObjectListV1 description{Header<MmsSceneObjectListV1>()};
        if (const auto status = Describe(description)) return status;
    }
    const auto found = s.state.byId.find(query.object.id);
    if (found == s.state.byId.end()) return previouslyKnown ? MMS_E_STALE : MMS_E_NOT_FOUND;
    const auto& source = s.state.At(found->second);
    if (!Equal(source.record.object, query.object) || !s.Current(source)) return MMS_E_STALE;
    const bool modelObject = source.record.kind == MMS_OBJECT_MODEL;
    if (!modelObject && (query.kind == MMS_SCENE_NAME_BONE || query.kind == MMS_SCENE_NAME_MORPH))
        return MMS_E_UNSUPPORTED;
    s.naming = true;
    struct Guard { bool& busy; ~Guard() { busy = false; } } guard{s.naming};
    return Boundary([&]() -> MmsResult {
        constexpr size_t byteLimit = size_t(MMS_SCENE_NAME_MAX_UTF8_BYTES);
        const auto* model = modelObject ? mdl::Mdl(static_cast<const unsigned char*>(source.token)) : nullptr;
        const auto* accessory = modelObject ? nullptr : static_cast<const mdl::AccessoryRecord*>(source.token);
        const auto* morphs = model ? model->morphs : nullptr;
        const auto morphCount = model ? model->morphCount : 0;
        const auto materialCount = model ? model->materialCount : accessory->materialCount;
        const bool english = query.language == MMS_SCENE_NAME_UI
            ? UiUsesEnglishNames(s.app->EnglishUI()) : query.language == MMS_SCENE_NAME_ALTERNATE;
        const bool display = query.form == MMS_SCENE_NAME_DISPLAY;
        auto current = [&]() noexcept {
            return GetCurrentThreadId() == s.thread && s.MetadataReadable() &&
                s.app->SceneGeneration() == s.state.scene && s.Current(source) &&
                (!model || (model->morphs == morphs && model->morphCount == morphCount &&
                            model->materialCount == materialCount)) &&
                (!accessory || accessory->materialCount == materialCount);
        };
        MmsSceneNameInfoV1 info{Header<MmsSceneNameInfoV1>()};
        switch (query.kind) {
        case MMS_SCENE_NAME_OBJECT:
            info.element = query.object.id;
            break;
        case MMS_SCENE_NAME_BONE:
            if (query.index >= source.record.boneCount) return MMS_E_NOT_FOUND;
            if (!source.boneIds || source.boneIds->size() != source.record.boneCount) return MMS_E_NOT_READY;
            info.element = (*source.boneIds)[query.index];
            break;
        case MMS_SCENE_NAME_MORPH:
            if (query.index >= morphCount) return MMS_E_NOT_FOUND;
            if (!morphs) return MMS_E_NOT_READY;
            if (!s.elementIdentity) return MMS_E_NOT_READY;
            info.element = s.elementIdentity(source.token, MMS_CHANNEL_MORPHS, query.index);
            break;
        case MMS_SCENE_NAME_MATERIAL:
            if (query.index >= materialCount) return MMS_E_NOT_FOUND;
            if (!s.elementIdentity) return MMS_E_NOT_READY;
            info.element = s.elementIdentity(source.token, MMS_CHANNEL_MATERIALS, query.index);
            break;
        case MMS_SCENE_NAME_RENDER_MATERIAL:
            break;
        }
        if (!current()) return MMS_E_STALE;
        if (query.kind != MMS_SCENE_NAME_RENDER_MATERIAL && EmptyId(info.element)) return MMS_E_FAILED;
        if (!EmptyId(query.expectedElement) && !IdEqual{}(query.expectedElement, info.element)) return MMS_E_STALE;
        // Limit imported wide fields before constructing name strings. Fixed
        // legacy bone/morph fields are bounded by their existing decoders.
        const auto wideFits = [&](const wchar_t* value) noexcept {
            return !value || wcsnlen_s(value, byteLimit + 1) <= byteLimit;
        };
        std::wstring value;
        if (query.kind == MMS_SCENE_NAME_OBJECT) {
            if (model) {
                if (display && !std::wmemchr(model->path, 0, std::size(model->path))) return MMS_E_NOT_READY;
                if (!wideFits(model->pmxTextBuffers[0]) || !wideFits(model->pmxTextBuffers[1])) return MMS_E_MEMORY;
                value = display ? text_encoding::ModelLabel(*model, english) : text_encoding::ModelName(*model, english);
            } else {
                if (!std::wmemchr(accessory->sourcePath, 0, std::size(accessory->sourcePath))) return MMS_E_NOT_READY;
                const std::string bounded(accessory->name, strnlen_s(accessory->name, sizeof accessory->name));
                value = !bounded.empty() ? text_encoding::Display(bounded.c_str())
                    : fs::path(accessory->sourcePath).stem().native();
                if (!bounded.empty() && value.empty()) return MMS_E_NOT_READY;
            }
        } else if (query.kind == MMS_SCENE_NAME_BONE) {
            const auto& bone = model->boneTable[query.index];
            if (!wideFits(bone.jpText) || !wideFits(bone.enText)) return MMS_E_MEMORY;
            value = display ? text_encoding::BoneLabel(bone, english) : text_encoding::BoneName(bone, english);
        } else if (query.kind == MMS_SCENE_NAME_MORPH) {
            const auto& morph = morphs[query.index];
            if (!wideFits(morph.jpText) || !wideFits(morph.enText)) return MMS_E_MEMORY;
            value = display ? text_encoding::MorphLabel(morph, english) : text_encoding::MorphName(morph, english);
        } else {
            std::wstring primary, alternate;
            const bool renderName = query.kind == MMS_SCENE_NAME_RENDER_MATERIAL &&
                native_mesh::ReadMaterialNames(source.token, query.index, primary, alternate);
            if (!renderName || (primary.empty() && alternate.empty() && query.index < materialCount)) {
                if (query.index >= materialCount) return MMS_E_NOT_FOUND;
                if (model) {
                    primary = text_encoding::MaterialName(*model, query.index, false);
                    alternate = text_encoding::MaterialName(*model, query.index, true);
                } else {
                    const auto names = mesh_bake_cache::ImportedMaterialNames(source.token);
                    if (names && query.index < names->size()) primary = (*names)[query.index];
                }
            }
            if (display) value = text_encoding::MaterialTextLabel(primary, alternate, english);
            else value = english ? (alternate.empty() ? primary : alternate) : (primary.empty() ? alternate : primary);
        }
        if (value.size() > byteLimit) return MMS_E_MEMORY;
        // Avoid replacement characters for malformed UTF-16 metadata. This is
        // a source-read failure, not an invalid caller request.
        if (value.find(L'\0') != std::wstring::npos) return MMS_E_NOT_READY;
        int bytes = value.empty() ? 0 : WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS,
            value.data(), int(value.size()), nullptr, 0, nullptr, nullptr);
        if (!value.empty() && !bytes) return MMS_E_NOT_READY;
        if (bytes > int(byteLimit)) return MMS_E_MEMORY;
        std::string encoded(size_t(bytes), '\0');
        if (bytes && WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(), int(value.size()),
            encoded.data(), bytes, nullptr, nullptr) != bytes) return MMS_E_NOT_READY;
        if (!current()) return MMS_E_STALE;
        info.utf8Bytes = encoded.size();
        // No fallible work remains. String swap and the POD copy publish both
        // owned outputs together, without exposing source text storage.
        text.swap(encoded); out = info;
        return MMS_OK;
    });
}

MmsResult SceneLiveIndex::SourcePath(MmsObjectRef object, std::string& out) noexcept {
    auto& s = *impl_;
    if (const auto status = s.Ready()) return status;
    if (EmptyId(object.id) || !object.generation) return MMS_E_ARGUMENT;
    const auto cached = s.state.byId.find(object.id);
    const bool previouslyKnown = cached != s.state.byId.end();
    if (!s.prepared || s.app->SceneGeneration() != s.state.scene ||
        cached == s.state.byId.end() || !s.Current(s.state.At(cached->second))) {
        MmsSceneObjectListV1 description{Header<MmsSceneObjectListV1>()};
        if (const auto status = Describe(description)) return status;
    }
    const auto found = s.state.byId.find(object.id);
    if (found == s.state.byId.end()) return previouslyKnown ? MMS_E_STALE : MMS_E_NOT_FOUND;
    const auto& source = s.state.At(found->second);
    if (!Equal(source.record.object, object) || !s.Current(source)) return MMS_E_STALE;
    // Reuse the metadata read guard: discovery and recursive name/path reads
    // cannot invalidate a retained entry while its owned text is prepared.
    s.naming = true;
    struct Guard { bool& busy; ~Guard() { busy = false; } } guard{s.naming};
    return Boundary([&]() -> MmsResult {
        const wchar_t* path = nullptr; size_t capacity = 0;
        if (source.record.kind == MMS_OBJECT_MODEL) {
            const auto& model = *mdl::Mdl(static_cast<const unsigned char*>(source.token));
            path = model.path; capacity = std::size(model.path);
        } else {
            const auto& accessory = *static_cast<const mdl::AccessoryRecord*>(source.token);
            path = accessory.sourcePath; capacity = std::size(accessory.sourcePath);
        }
        const auto* end = std::wmemchr(path, 0, capacity);
        if (!end) return MMS_E_NOT_READY;
        const std::wstring owned(path, end);
        constexpr int byteLimit = int(MMS_SCENE_SOURCE_PATH_MAX_UTF8_BYTES);
        const int bytes = owned.empty() ? 0 : WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS,
            owned.data(), int(owned.size()), nullptr, 0, nullptr, nullptr);
        if (!owned.empty() && !bytes) return MMS_E_NOT_READY;
        if (bytes > byteLimit) return MMS_E_MEMORY;
        std::string encoded(size_t(bytes), '\0');
        if (bytes && WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, owned.data(), int(owned.size()),
            encoded.data(), bytes, nullptr, nullptr) != bytes) return MMS_E_NOT_READY;
        if (GetCurrentThreadId() != s.thread || !s.MetadataReadable() ||
            s.app->SceneGeneration() != s.state.scene || !s.Current(source)) return MMS_E_STALE;
        // This is the real source path. No existence check, code-page alias,
        // display-name substitution or plugin-specific filename routing occurs.
        out.swap(encoded); return MMS_OK;
    });
}
}
