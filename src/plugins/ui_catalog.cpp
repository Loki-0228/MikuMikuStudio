#include "ui_registry.hpp"
#include "common.hpp"
#include "mikumikustudio/frame_limits.hpp"
#include "../window/curve_coordinates.hpp"

#include <cmath>
#include <array>
#include <cstring>
#include <limits>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mikumikustudio::plugins {
namespace {

constexpr std::uint64_t kMaxEntries = 16384;
constexpr std::uint64_t kMaxSnapshotBytes = 8ull * 1024ull * 1024ull;
constexpr std::uint32_t kMaxLeasesPerPlugin = 16;
constexpr std::uint64_t kMaxLeasesGlobal = 128;
constexpr std::uint64_t kMaxRetainedBytesPerPlugin = 16ull * 1024ull * 1024ull;
constexpr std::uint64_t kMaxRetainedBytesGlobal = 64ull * 1024ull * 1024ull;
constexpr std::size_t kMaxLabelBytes = 65536;
// Three vector allocations can each carry MSVC alignment slack (>= 4 KiB
// blocks lose about 39 bytes), and a map node plus ownerId's trailing NUL add
// more. 256 is a conservative per-lease bookkeeping charge.
constexpr std::uint64_t kLeaseBookkeeping = 256;
constexpr char kHostOwner[] = "mms";
constexpr std::uint64_t kHostOwnerBytes = 3;

constexpr std::uint32_t kNativeScopes =
    MMS_UI_CATALOG_MAIN_MENU | MMS_UI_CATALOG_MAIN_CONTROLS;
constexpr std::uint32_t kAllScopes = MMS_UI_CATALOG_REGISTRY | kNativeScopes;
constexpr std::uint32_t kKnownFields =
    MMS_UI_CATALOG_LABEL | MMS_UI_CATALOG_ENABLED | MMS_UI_CATALOG_VISIBLE |
    MMS_UI_CATALOG_CHECKED | MMS_UI_CATALOG_BOUNDS | MMS_UI_CATALOG_PRESENTATION;
constexpr std::uint32_t kStateFields =
    MMS_UI_CATALOG_STATE_ENABLED | MMS_UI_CATALOG_STATE_VISIBLE | MMS_UI_CATALOG_STATE_CHECKED;
constexpr std::uint32_t kCoverageFields =
    MMS_UI_CATALOG_REGISTRY_COMPLETE | MMS_UI_CATALOG_MATERIALIZED_MENU |
    MMS_UI_CATALOG_DECLARED_CONTROLS | MMS_UI_CATALOG_INCOMPLETE_NATIVE;

bool AddBytes(std::uint64_t& total, std::uint64_t value) noexcept {
    if (value > std::numeric_limits<std::uint64_t>::max() - total) return false;
    total += value;
    return true;
}

bool AddProduct(std::uint64_t& total, std::uint64_t count, std::uint64_t size) noexcept {
    if (count && size > std::numeric_limits<std::uint64_t>::max() / count) return false;
    return AddBytes(total, count * size);
}

bool ValidUtf8NoNul(std::string_view text) {
    if (text.find('\0') != std::string_view::npos) return false;
    if (text.empty()) return true;
    if (text.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) return false;
    return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
        static_cast<int>(text.size()), nullptr, 0) != 0;
}

bool ValidEntryScope(std::uint32_t scope) noexcept {
    return scope != 0 && (scope & ~kNativeScopes) == 0;
}

bool ValidKind(std::uint32_t kind) noexcept {
    return kind >= MMS_UI_MENU && kind <= MMS_UI_GROUP;
}

bool ValidRole(std::uint32_t role) noexcept {
    return role <= MMS_UI_CATALOG_ROLE_SEPARATOR;
}

std::uint32_t RoleForKind(std::uint32_t kind) noexcept {
    switch (kind) {
    case MMS_UI_BUTTON: return MMS_UI_CATALOG_ROLE_BUTTON;
    case MMS_UI_INPUT: return MMS_UI_CATALOG_ROLE_INPUT;
    case MMS_UI_MENU: return MMS_UI_CATALOG_ROLE_MENU;
    case MMS_UI_MENU_ITEM: return MMS_UI_CATALOG_ROLE_MENU_ITEM;
    case MMS_UI_SEPARATOR: return MMS_UI_CATALOG_ROLE_SEPARATOR;
    default: return MMS_UI_CATALOG_ROLE_UNKNOWN;
    }
}

bool FiniteBounds(const MmsUiDirtyRectV1& bounds) noexcept {
    return std::isfinite(bounds.x) && std::isfinite(bounds.y) &&
        std::isfinite(bounds.width) && std::isfinite(bounds.height) &&
        bounds.width >= 0.0f && bounds.height >= 0.0f;
}

std::uint32_t KnownStateFields(std::uint32_t known) noexcept {
    std::uint32_t result = 0;
    if (known & MMS_UI_CATALOG_ENABLED) result |= MMS_UI_CATALOG_STATE_ENABLED;
    if (known & MMS_UI_CATALOG_VISIBLE) result |= MMS_UI_CATALOG_STATE_VISIBLE;
    if (known & MMS_UI_CATALOG_CHECKED) result |= MMS_UI_CATALOG_STATE_CHECKED;
    return result;
}

bool SameText(MmsString text, std::string_view value) noexcept {
    return text.bytes == value.size() &&
        (text.bytes == 0 || (text.data && std::memcmp(text.data, value.data(),
            static_cast<std::size_t>(text.bytes)) == 0));
}

bool SameBounds(const MmsUiDirtyRectV1& a, const MmsUiDirtyRectV1& b) noexcept {
    return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
}

struct PublishedAncestor {
    std::string id;
    MmsHandle handle = 0;
};

struct PublishedEntry {
    MmsHandle handle = 0;
    bool observation = false;
    bool alias = false;
    std::string id, parentId, label, commandId, propertyId;
    MmsHandle parentHandle = 0;
    std::vector<PublishedAncestor> ancestors;
    std::uint64_t instance = 0;
    std::uint64_t geometryRevision = 0;
    std::uint32_t coordinateDpi = 0;
    bool localSpaceOnly = false, pixelBounds = false, pointerInput = false, paintLayer = false;
    std::shared_ptr<const HostTimelinePart> timeline;
    std::optional<HostCurveClip> curve;
    std::array<std::int32_t, 4> pixels{};
    MmsUiDirtyRectV1 bounds{};
    std::uint32_t kind = MMS_UI_GROUP;
    std::uint32_t role = MMS_UI_CATALOG_ROLE_UNKNOWN;
    std::uint32_t scope = 0, knownFields = 0, state = 0, ordinal = 0;
};

bool SameTimeline(const HostTimelinePart* a, const HostTimelinePart* b) noexcept {
    return a == b || (a && b && a->part == b->part && a->rightPx == b->rightPx &&
        a->bottomPx == b->bottomPx && a->columns == b->columns && a->rows == b->rows);
}

bool SameGeometry(const PublishedEntry& a, const PublishedEntry& b) noexcept {
    constexpr auto presence = MMS_UI_CATALOG_VISIBLE | MMS_UI_CATALOG_BOUNDS | MMS_UI_CATALOG_PRESENTATION;
    return a.handle == b.handle && a.instance == b.instance && a.parentHandle == b.parentHandle &&
        a.coordinateDpi == b.coordinateDpi && a.localSpaceOnly == b.localSpaceOnly &&
        a.pointerInput == b.pointerInput && a.paintLayer == b.paintLayer &&
        SameTimeline(a.timeline.get(), b.timeline.get()) &&
        a.curve == b.curve &&
        a.pixelBounds == b.pixelBounds && a.pixels == b.pixels && SameBounds(a.bounds, b.bounds) &&
        ((a.knownFields ^ b.knownFields) & presence) == 0 &&
        ((a.state ^ b.state) & MMS_UI_CATALOG_STATE_VISIBLE) == 0;
}

bool SamePublished(const PublishedEntry& a, const PublishedEntry& b) noexcept {
    if (!(a.handle == b.handle && a.observation == b.observation && a.alias == b.alias &&
        a.id == b.id && a.parentId == b.parentId && a.label == b.label &&
        a.commandId == b.commandId && a.propertyId == b.propertyId &&
        a.parentHandle == b.parentHandle && a.instance == b.instance &&
        SameGeometry(a, b) && a.kind == b.kind && a.role == b.role &&
        a.scope == b.scope && a.knownFields == b.knownFields && a.state == b.state &&
        a.ordinal == b.ordinal && a.ancestors.size() == b.ancestors.size()))
        return false;
    for (std::size_t i = 0; i < a.ancestors.size(); ++i) {
        if (a.ancestors[i].id != b.ancestors[i].id ||
            a.ancestors[i].handle != b.ancestors[i].handle)
            return false;
    }
    return true;
}

bool SamePublication(const std::map<MmsHandle, PublishedEntry>& a,
    const std::map<MmsHandle, PublishedEntry>& b) noexcept {
    if (a.size() != b.size()) return false;
    auto ia = a.begin();
    auto ib = b.begin();
    for (; ia != a.end(); ++ia, ++ib) {
        if (ia->first != ib->first || !SamePublished(ia->second, ib->second)) return false;
    }
    return true;
}

struct Projection {
    const ElementRecord* record = nullptr;
    MmsString id{}, ownerPlugin{}, parentId{}, label{}, commandId{}, propertyId{};
    std::uint64_t descriptionGeneration = 0;
    MmsUiTargetRefV1 target{};
    MmsUiDirtyRectV1 bounds{};
    std::uint32_t kind = 0, origin = 0, scope = 0, knownFields = 0;
    std::uint32_t state = 0, role = 0, ordinal = 0;
};

struct Lease {
    UiClient* owner = nullptr;
    std::string ownerId;
    bool entryOnly = false;
    MmsUiGeometrySnapshotV1 geometry{};
    std::string geometryId;
    bool geometryStale = false;
    std::uint64_t charge = 0;
    MmsUiCatalogSnapshotV1 snapshot{};
    std::vector<MmsUiCatalogEntryV1> elements;
    std::vector<MmsUiCatalogRegistrationV1> registrations;
    std::vector<char> text;
};

struct Usage {
    std::uint32_t leases = 0;
    std::uint64_t bytes = 0;
};

std::uint64_t LeaseCharge(const Lease& lease) noexcept {
    std::uint64_t charge = sizeof(Lease) + kLeaseBookkeeping;
    if (!AddBytes(charge, lease.ownerId.capacity())) return std::numeric_limits<std::uint64_t>::max();
    if (!AddBytes(charge, lease.geometryId.capacity())) return std::numeric_limits<std::uint64_t>::max();
    if (!AddProduct(charge, lease.elements.capacity(), sizeof(MmsUiCatalogEntryV1)))
        return std::numeric_limits<std::uint64_t>::max();
    if (!AddProduct(charge, lease.registrations.capacity(), sizeof(MmsUiCatalogRegistrationV1)))
        return std::numeric_limits<std::uint64_t>::max();
    if (!AddBytes(charge, lease.text.capacity())) return std::numeric_limits<std::uint64_t>::max();
    return charge;
}

bool AddProjectionBytes(const Projection& projection, std::uint64_t& total) noexcept {
    return AddBytes(total, projection.id.bytes) &&
        AddBytes(total, projection.ownerPlugin.bytes) &&
        AddBytes(total, projection.parentId.bytes) &&
        AddBytes(total, projection.label.bytes) &&
        AddBytes(total, projection.commandId.bytes) &&
        AddBytes(total, projection.propertyId.bytes);
}

bool AddRegistrationBytes(std::uint64_t& total, MmsString id, MmsString owner,
    MmsString label) noexcept {
    return AddBytes(total, id.bytes) && AddBytes(total, owner.bytes) &&
        AddBytes(total, label.bytes);
}

MmsString CopyText(std::vector<char>& text, std::size_t& offset, MmsString source) {
    if (source.bytes && !source.data) throw std::invalid_argument("catalog string");
    if (offset > text.size() || source.bytes > text.size() - offset)
        throw std::invalid_argument("catalog text");
    if (!source.bytes) return MmsString{};
    MmsString result{text.data() + offset, source.bytes};
    std::memcpy(text.data() + offset, source.data, static_cast<std::size_t>(source.bytes));
    offset += static_cast<std::size_t>(source.bytes);
    return result;
}

MmsUiCatalogEntryV1 BuildEntry(const Projection& projection, std::vector<char>& text,
    std::size_t& offset) {
    MmsUiCatalogEntryV1 entry{};
    entry.h = Header<MmsUiCatalogEntryV1>();
    entry.element = projection.record->handle;
    entry.id = CopyText(text, offset, projection.id);
    entry.ownerPlugin = CopyText(text, offset, projection.ownerPlugin);
    entry.parentId = CopyText(text, offset, projection.parentId);
    entry.label = CopyText(text, offset, projection.label);
    entry.commandId = CopyText(text, offset, projection.commandId);
    entry.propertyId = CopyText(text, offset, projection.propertyId);
    entry.descriptionGeneration = projection.descriptionGeneration;
    entry.target = projection.target;
    entry.bounds = projection.bounds;
    entry.kind = projection.kind;
    entry.origin = projection.origin;
    entry.scope = projection.scope;
    entry.knownFields = projection.knownFields;
    entry.state = projection.state;
    entry.role = projection.role;
    entry.ordinal = projection.ordinal;
    entry.reserved = 0;
    return entry;
}

MmsUiCatalogRegistrationV1 BuildRegistration(MmsHandle handle, MmsString id,
    MmsString owner, MmsString label, std::uint32_t kind, std::uint32_t flags,
    std::vector<char>& text, std::size_t& offset) {
    MmsUiCatalogRegistrationV1 registration{};
    registration.h = Header<MmsUiCatalogRegistrationV1>();
    registration.handle = handle;
    registration.id = CopyText(text, offset, id);
    registration.ownerPlugin = CopyText(text, offset, owner);
    registration.label = CopyText(text, offset, label);
    registration.kind = kind;
    registration.flags = flags;
    return registration;
}

void ValidatePublicationEntry(const HostUiCatalogEntry& entry) {
    if (!ValidId(entry.id)) throw std::invalid_argument("catalog id");
    if (!entry.parentId.empty() && !ValidId(entry.parentId))
        throw std::invalid_argument("catalog parent");
    if (!entry.parentId.empty() && entry.parentId == entry.id)
        throw std::invalid_argument("catalog parent cycle");
    if (entry.label.size() > kMaxLabelBytes || !ValidUtf8NoNul(entry.label))
        throw std::invalid_argument("catalog label");
    if (!entry.commandId.empty() && !ValidId(entry.commandId))
        throw std::invalid_argument("catalog command");
    if (!entry.propertyId.empty() && !ValidId(entry.propertyId))
        throw std::invalid_argument("catalog property");
    if (entry.reuseElement && (!entry.commandId.empty() || !entry.propertyId.empty()))
        throw std::invalid_argument("catalog alias semantics");
    if (entry.reuseElement == 0) {
        static constexpr std::string_view kPrefix = "mms.catalog.";
        if (entry.id.size() <= kPrefix.size() ||
            entry.id.compare(0, kPrefix.size(), kPrefix.data(), kPrefix.size()) != 0)
            throw std::invalid_argument("catalog observation id");
    }
    if (!ValidKind(entry.kind)) throw std::invalid_argument("catalog kind");
    if (!ValidRole(entry.role)) throw std::invalid_argument("catalog role");
    if (!ValidEntryScope(entry.scope)) throw std::invalid_argument("catalog scope");
    if (entry.knownFields & ~kKnownFields) throw std::invalid_argument("catalog known fields");
    if (entry.state & ~kStateFields) throw std::invalid_argument("catalog state");
    if (!FiniteBounds(entry.bounds)) throw std::invalid_argument("catalog bounds");
    constexpr auto pointerFields = MMS_UI_CATALOG_ENABLED | MMS_UI_CATALOG_VISIBLE |
                                   MMS_UI_CATALOG_PRESENTATION | MMS_UI_CATALOG_BOUNDS;
    if (entry.pointerInput && (entry.reuseElement || entry.localSpaceOnly ||
            entry.scope != MMS_UI_CATALOG_MAIN_CONTROLS || (entry.knownFields & pointerFields) != pointerFields))
        throw std::invalid_argument("input requires published native main-client geometry and state");
    constexpr auto paintFields = MMS_UI_CATALOG_VISIBLE | MMS_UI_CATALOG_PRESENTATION | MMS_UI_CATALOG_BOUNDS;
    if (entry.paintLayer && (entry.reuseElement || entry.localSpaceOnly || !entry.pixelBounds ||
            entry.scope != MMS_UI_CATALOG_MAIN_CONTROLS || (entry.knownFields & paintFields) != paintFields))
        throw std::invalid_argument("painting requires published native main-client pixels");
    if (entry.curve && (!entry.paintLayer || entry.timeline ||
        entry.curve->rightPx > entry.rightPx || entry.curve->bottomPx > entry.bottomPx ||
        ((entry.state & MMS_UI_CATALOG_STATE_VISIBLE) &&
         (entry.curve->rightPx <= entry.leftPx || entry.curve->bottomPx <= entry.topPx))))
        throw std::invalid_argument("invalid curve clip or target");
    if (entry.timeline) {
        const auto& t = *entry.timeline;
        const auto ordered = [](const auto& edges, int low, int high) {
            return edges.empty() || (edges.size() < 200 && edges.front() > low && edges.back() < high &&
                std::adjacent_find(edges.begin(), edges.end(), std::greater_equal<>()) == edges.end());
        };
        if (!entry.paintLayer || t.part < MMS_UI_TIMELINE_RULER || t.part > MMS_UI_TIMELINE_TRACKS ||
            (t.part == MMS_UI_TIMELINE_RULER && !t.rows.empty()) ||
            (t.part == MMS_UI_TIMELINE_TRACKS && !t.columns.empty()) ||
            t.rightPx > entry.rightPx || t.bottomPx > entry.bottomPx ||
            ((entry.state & MMS_UI_CATALOG_STATE_VISIBLE) &&
                (t.rightPx <= entry.leftPx || t.bottomPx <= entry.topPx)) ||
            !ordered(t.columns, entry.leftPx, t.rightPx) || !ordered(t.rows, entry.topPx, t.bottomPx))
            throw std::invalid_argument("invalid timeline part or separators");
    }
    if ((entry.knownFields & MMS_UI_CATALOG_BOUNDS) &&
        (entry.scope & MMS_UI_CATALOG_MAIN_MENU))
        throw std::invalid_argument("menu bounds");
    const bool presentation = (entry.knownFields & MMS_UI_CATALOG_PRESENTATION) != 0;
    if (presentation != (entry.instance != 0))
        throw std::invalid_argument("catalog presentation");
    if (entry.reuseElement && (entry.instance != 0 || presentation))
        throw std::invalid_argument("catalog alias presentation");
}

MmsString InternString(Arena& arena, const std::string& value) {
    arena.strings.emplace_back(value);
    const std::string& stored = arena.strings.back();
    return MmsString{stored.data(), static_cast<std::uint64_t>(stored.size())};
}

} // namespace

struct UiCatalog::Impl {
    struct ApiContext {
        Impl* owner = nullptr;
        UiClient* client = nullptr;
    };

    UiRegistry& registry_;
    bool editorGeometryPending_ = false;
    HostTimelineSource timelineSource_;
    HostCurveSource curveSource_;
    HostCurveRateSource curveRateSource_;
    HostPointerSource pointerSource_;
    HostViewportLockSink viewportLockSink_;
    std::map<MmsHandle, UiClient*> viewportLocks_;
    MmsHandle nextViewportLock_ = 1;
    std::uint64_t revision_ = 1;
    std::uint64_t description_ = 1;
    std::uint32_t availableScopes_ = 0;
    std::uint32_t coverageFlags_ =
        MMS_UI_CATALOG_REGISTRY_COMPLETE | MMS_UI_CATALOG_INCOMPLETE_NATIVE;
    std::map<MmsHandle, PublishedEntry> publication_;
    std::map<MmsHandle, std::unique_ptr<Lease>> leases_;
    std::map<std::string, Usage> usage_;
    std::uint32_t globalLeases_ = 0;
    std::uint64_t retainedGlobal_ = 0;
    std::map<UiClient*, std::unique_ptr<ApiContext>> contexts_;

    explicit Impl(UiRegistry& registry) : registry_(registry) {}

    ApiContext* Context(UiClient& client) {
        auto found = contexts_.find(&client);
        if (found != contexts_.end()) return found->second.get();
        auto context = std::make_unique<ApiContext>();
        context->owner = this;
        context->client = &client;
        ApiContext* raw = context.get();
        contexts_.emplace(&client, std::move(context));
        return raw;
    }

    MmsResult CheckClient(UiClient& client, bool allowStopping) const noexcept {
        if (GetCurrentThreadId() != registry_.thread_) return MMS_E_THREAD;
        if (!client.registry || client.registry != &registry_) return MMS_E_ARGUMENT;
        if (!allowStopping && client.stopping) return MMS_E_NOT_READY;
        return MMS_OK;
    }

    MmsResult ReserveSharedHandle(MmsHandle& handle) noexcept {
        const std::uint64_t next = registry_.next_;
        if (!next || next == std::numeric_limits<std::uint64_t>::max()) return MMS_E_NOT_READY;
        handle = next;
        registry_.next_ = next + 1;
        return MMS_OK;
    }

    const ElementRecord* FindElement(MmsHandle handle) const noexcept {
        for (const auto& item : registry_.elements) {
            if (item.second.handle == handle) return &item.second;
        }
        return nullptr;
    }

    bool NativeBranchValid(const PublishedEntry& published) const {
        if (!published.observation) return false;
        if (published.parentId.empty())
            return published.parentHandle == 0 && published.ancestors.empty();
        if (!published.parentHandle || published.ancestors.empty() ||
            published.ancestors.front().handle != published.parentHandle ||
            published.ancestors.front().id != published.parentId)
            return false;
        for (const auto& ancestor : published.ancestors) {
            const auto found = registry_.elements.find(ancestor.id);
            if (found == registry_.elements.end() || found->second.handle != ancestor.handle)
                return false;
        }
        return true;
    }

    MmsResult Project(const ElementRecord& record, const PublishedEntry* published,
        std::uint64_t epoch, Projection& projection) const {
        projection.record = &record;
        projection.descriptionGeneration = record.desc.generation;
        projection.target.h = Header<MmsUiTargetRefV1>();
        projection.target.element = record.handle;
        projection.target.projectEpoch = epoch;
        if (record.nativeObserved) {
            if (!published || !published->observation) return MMS_E_STALE;
            projection.id = Text(published->id);
            projection.ownerPlugin = MmsString{kHostOwner, kHostOwnerBytes};
            projection.parentId = Text(published->parentId);
            projection.label = Text(published->label);
            projection.commandId = Text(published->commandId);
            projection.propertyId = Text(published->propertyId);
            projection.kind = published->kind;
            projection.origin = MMS_UI_CATALOG_NATIVE_OBSERVATION;
            projection.scope = published->scope;
            projection.knownFields = published->knownFields & kKnownFields;
            projection.state = published->state;
            projection.role = published->role;
            projection.ordinal = published->ordinal;
            projection.target.instanceGeneration = published->instance;
            projection.bounds = published->bounds;
            if (published->instance) projection.knownFields |= MMS_UI_CATALOG_PRESENTATION;
            else projection.knownFields &= ~MMS_UI_CATALOG_PRESENTATION;
            if (projection.scope & MMS_UI_CATALOG_MAIN_MENU)
                projection.knownFields &= ~MMS_UI_CATALOG_BOUNDS;
            if (!(projection.knownFields & MMS_UI_CATALOG_BOUNDS))
                projection.bounds = MmsUiDirtyRectV1{};
            projection.knownFields &= kKnownFields;
            projection.state &= KnownStateFields(projection.knownFields);
            return MMS_OK;
        }

        projection.id = record.desc.id;
        projection.ownerPlugin = record.desc.ownerPlugin;
        projection.parentId = record.desc.parentId;
        projection.label = record.desc.label;
        projection.commandId = record.desc.commandId;
        projection.propertyId = record.desc.propertyId;
        projection.kind = record.desc.kind;
        projection.origin = SameText(record.desc.ownerPlugin, "mms") ?
            MMS_UI_CATALOG_HOST_ANCHOR : MMS_UI_CATALOG_REGISTERED;
        projection.scope = MMS_UI_CATALOG_REGISTRY;
        projection.knownFields = MMS_UI_CATALOG_LABEL;
        projection.state = 0;
        projection.role = RoleForKind(record.desc.kind);
        projection.ordinal = 0;

        const bool alias = published && published->alias;
        if (alias) {
            if (!published->parentId.empty()) projection.parentId = Text(published->parentId);
            if (published->knownFields & MMS_UI_CATALOG_LABEL)
                projection.label = Text(published->label);
            projection.kind = published->kind;
            projection.scope |= published->scope;
            projection.knownFields |= published->knownFields &
                (MMS_UI_CATALOG_ENABLED | MMS_UI_CATALOG_VISIBLE |
                    MMS_UI_CATALOG_CHECKED);
            projection.state = published->state;
            projection.role = published->role;
            projection.ordinal = published->ordinal;
        }

        MmsUiTargetRefV1 refreshTarget{};
        MmsUiDirtyRectV1 refreshBounds{};
        bool refreshVisible = false;
        bool menu = false;
        const bool presented = registry_.Refresh().CatalogTarget(record.handle, refreshTarget,
            refreshBounds, refreshVisible, menu);
        if (presented) {
            projection.target = refreshTarget;
            projection.knownFields |= MMS_UI_CATALOG_PRESENTATION | MMS_UI_CATALOG_VISIBLE;
            if (menu) {
                projection.knownFields &= ~MMS_UI_CATALOG_BOUNDS;
                projection.bounds = MmsUiDirtyRectV1{};
            } else {
                projection.knownFields |= MMS_UI_CATALOG_BOUNDS;
                projection.bounds = refreshBounds;
            }
            projection.state = (projection.state & ~MMS_UI_CATALOG_STATE_VISIBLE) |
                (refreshVisible ? MMS_UI_CATALOG_STATE_VISIBLE : 0);
        }

        projection.target.h = Header<MmsUiTargetRefV1>();
        projection.target.element = record.handle;
        projection.target.projectEpoch = epoch;
        if (!projection.target.instanceGeneration)
            projection.knownFields &= ~MMS_UI_CATALOG_PRESENTATION;
        else
            projection.knownFields |= MMS_UI_CATALOG_PRESENTATION;
        if (projection.scope & MMS_UI_CATALOG_MAIN_MENU) {
            projection.knownFields &= ~MMS_UI_CATALOG_BOUNDS;
        }
        if (!(projection.knownFields & MMS_UI_CATALOG_BOUNDS))
            projection.bounds = MmsUiDirtyRectV1{};
        projection.knownFields &= kKnownFields;
        projection.state &= KnownStateFields(projection.knownFields);
        return MMS_OK;
    }

    template<class F>
    MmsResult ForEachProjectedElement(std::uint32_t scopes, std::uint64_t epoch,
        F&& visit) const {
        for (const auto& item : registry_.elements) {
            const ElementRecord& record = item.second;
            const PublishedEntry* published = nullptr;
            const auto found = publication_.find(record.handle);
            if (found != publication_.end()) published = &found->second;
            if (record.nativeObserved) {
                if (!published || !published->observation) return MMS_E_STALE;
                if (!(published->scope & scopes)) continue;
                if (!NativeBranchValid(*published)) continue;
            } else {
                const bool alias = published && published->alias;
                if (alias) {
                    if (!(scopes & MMS_UI_CATALOG_REGISTRY) &&
                        !(published->scope & scopes)) continue;
                } else if (!(scopes & MMS_UI_CATALOG_REGISTRY)) {
                    continue;
                }
            }
            Projection projection;
            const MmsResult result = Project(record, published, epoch, projection);
            if (result) return result;
            const MmsResult visited = visit(projection);
            if (visited) return visited;
        }
        return MMS_OK;
    }

    MmsResult CheckLeaseBudget(UiClient& client, std::uint64_t charge,
        std::map<std::string, Usage>::iterator& usage) {
        usage = usage_.find(client.id);
        if (usage == usage_.end()) usage = usage_.emplace(client.id, Usage{}).first;
        if (globalLeases_ >= kMaxLeasesGlobal ||
            usage->second.leases >= kMaxLeasesPerPlugin)
            return MMS_E_MEMORY;
        if (charge > kMaxSnapshotBytes) return MMS_E_MEMORY;
        if (usage->second.bytes > kMaxRetainedBytesPerPlugin ||
            charge > kMaxRetainedBytesPerPlugin - usage->second.bytes)
            return MMS_E_MEMORY;
        if (retainedGlobal_ > kMaxRetainedBytesGlobal ||
            charge > kMaxRetainedBytesGlobal - retainedGlobal_)
            return MMS_E_MEMORY;
        return MMS_OK;
    }

    void AddLeaseUsage(std::map<std::string, Usage>::iterator usage,
        std::uint64_t charge) noexcept {
        ++usage->second.leases;
        usage->second.bytes += charge;
        ++globalLeases_;
        retainedGlobal_ += charge;
    }

    void RemoveLeaseUsage(const Lease& lease) noexcept {
        auto usage = usage_.find(lease.ownerId);
        if (usage != usage_.end()) {
            if (usage->second.leases) --usage->second.leases;
            if (usage->second.bytes >= lease.charge) usage->second.bytes -= lease.charge;
            else usage->second.bytes = 0;
        }
        if (globalLeases_) --globalLeases_;
        if (retainedGlobal_ >= lease.charge) retainedGlobal_ -= lease.charge;
        else retainedGlobal_ = 0;
    }

    MmsResult Capabilities(UiClient& client, MmsUiCatalogCapabilitiesV1* out) {
        const MmsResult check = CheckClient(client, false);
        if (check) return check;
        if (!Valid(out) || out->reserved) return MMS_E_ARGUMENT;
        MmsUiCatalogCapabilitiesV1 result{};
        result.h = Header<MmsUiCatalogCapabilitiesV1>();
        result.supportedScopes = kAllScopes;
        result.maxLeasesPerPlugin = kMaxLeasesPerPlugin;
        result.maxLeasesGlobal = kMaxLeasesGlobal;
        result.maxSnapshotBytes = kMaxSnapshotBytes;
        result.maxRetainedBytesPerPlugin = kMaxRetainedBytesPerPlugin;
        result.maxRetainedBytesGlobal = kMaxRetainedBytesGlobal;
        result.maxEntries = static_cast<std::uint32_t>(kMaxEntries);
        result.reserved = 0;
        *out = result;
        return MMS_OK;
    }

    MmsResult BuildSnapshot(UiClient& client, std::uint32_t scopes, std::uint64_t epoch,
        MmsUiCatalogSnapshotV1& result) {
        std::uint64_t elementCount = 0;
        std::uint64_t registrationCount = 0;
        std::uint64_t textBytes = 0;
        MmsResult status = ForEachProjectedElement(scopes, epoch,
            [&](const Projection& projection) -> MmsResult {
                if (elementCount >= kMaxEntries) return MMS_E_MEMORY;
                ++elementCount;
                if (!AddProjectionBytes(projection, textBytes)) return MMS_E_MEMORY;
                return MMS_OK;
            });
        if (status) return status;
        if (scopes & MMS_UI_CATALOG_REGISTRY) {
            for (const auto& item : registry_.commands) {
                const auto& command = item.second;
                if (!command) return MMS_E_STALE;
                if (elementCount + registrationCount >= kMaxEntries) return MMS_E_MEMORY;
                ++registrationCount;
                if (!AddRegistrationBytes(textBytes, command->desc.info.id,
                    command->desc.info.ownerPlugin, command->desc.info.label))
                    return MMS_E_MEMORY;
            }
            for (const auto& item : registry_.properties) {
                const auto& property = item.second;
                if (!property) return MMS_E_STALE;
                if (elementCount + registrationCount >= kMaxEntries) return MMS_E_MEMORY;
                ++registrationCount;
                if (!AddRegistrationBytes(textBytes, property->desc.info.id,
                    property->desc.info.ownerPlugin, property->desc.info.label))
                    return MMS_E_MEMORY;
            }
        }
        const std::uint64_t totalCount = elementCount + registrationCount;
        if (totalCount > kMaxEntries || textBytes > kMaxSnapshotBytes) return MMS_E_MEMORY;
        if (elementCount > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max()) ||
            registrationCount > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max()) ||
            textBytes > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max()))
            return MMS_E_MEMORY;

        std::vector<MmsUiCatalogEntryV1> elements(static_cast<std::size_t>(elementCount));
        std::vector<MmsUiCatalogRegistrationV1> registrations(
            static_cast<std::size_t>(registrationCount));
        std::vector<char> text(static_cast<std::size_t>(textBytes));
        std::size_t offset = 0;
        std::size_t elementIndex = 0;
        std::size_t registrationIndex = 0;
        status = ForEachProjectedElement(scopes, epoch,
            [&](const Projection& projection) -> MmsResult {
                if (elementIndex >= elements.size()) return MMS_E_FAILED;
                elements[elementIndex++] = BuildEntry(projection, text, offset);
                return MMS_OK;
            });
        if (status) return status;
        if (scopes & MMS_UI_CATALOG_REGISTRY) {
            for (const auto& item : registry_.commands) {
                const auto& command = item.second;
                if (registrationIndex >= registrations.size()) return MMS_E_FAILED;
                registrations[registrationIndex++] = BuildRegistration(command->handle,
                    command->desc.info.id, command->desc.info.ownerPlugin, command->desc.info.label,
                    MMS_UI_CATALOG_COMMAND, command->desc.info.flags, text, offset);
            }
            for (const auto& item : registry_.properties) {
                const auto& property = item.second;
                if (registrationIndex >= registrations.size()) return MMS_E_FAILED;
                registrations[registrationIndex++] = BuildRegistration(property->handle,
                    property->desc.info.id, property->desc.info.ownerPlugin, property->desc.info.label,
                    MMS_UI_CATALOG_PROPERTY, property->desc.info.flags, text, offset);
            }
        }
        if (elementIndex != elements.size() || registrationIndex != registrations.size() ||
            offset != text.size())
            return MMS_E_FAILED;

        auto lease = std::make_unique<Lease>();
        lease->owner = &client;
        lease->ownerId = client.id;
        lease->entryOnly = false;
        lease->elements = std::move(elements);
        lease->registrations = std::move(registrations);
        lease->text = std::move(text);
        lease->snapshot = MmsUiCatalogSnapshotV1{};
        lease->snapshot.h = Header<MmsUiCatalogSnapshotV1>();
        lease->snapshot.revision = revision_;
        lease->snapshot.registryRevision = registry_.Revision();
        lease->snapshot.projectEpoch = epoch;
        lease->snapshot.requestedScopes = scopes;
        lease->snapshot.availableScopes = MMS_UI_CATALOG_REGISTRY | availableScopes_;
        lease->snapshot.coverageFlags = coverageFlags_ | MMS_UI_CATALOG_INCOMPLETE_NATIVE;
        lease->snapshot.elements = MmsSpan{lease->elements.data(),
            static_cast<std::uint64_t>(lease->elements.size()),
            static_cast<std::uint32_t>(sizeof(MmsUiCatalogEntryV1)), 1};
        lease->snapshot.registrations = MmsSpan{lease->registrations.data(),
            static_cast<std::uint64_t>(lease->registrations.size()),
            static_cast<std::uint32_t>(sizeof(MmsUiCatalogRegistrationV1)), 1};

        const std::uint64_t charge = LeaseCharge(*lease);
        if (charge == std::numeric_limits<std::uint64_t>::max()) return MMS_E_MEMORY;
        lease->charge = charge;
        std::map<std::string, Usage>::iterator usage;
        status = CheckLeaseBudget(client, charge, usage);
        if (status) return status;
        MmsHandle handle = 0;
        status = ReserveSharedHandle(handle);
        if (status) return status;
        lease->snapshot.handle = handle;
        const auto inserted = leases_.emplace(handle, std::move(lease));
        if (!inserted.second) return MMS_E_NOT_READY;
        const Lease& stored = *inserted.first->second;
        AddLeaseUsage(usage, charge);
        result = stored.snapshot;
        return MMS_OK;
    }

    MmsResult AcquireSnapshot(UiClient& client, std::uint32_t scopes,
        MmsUiCatalogSnapshotV1* out) {
        const MmsResult check = CheckClient(client, false);
        if (check) return check;
        if (!scopes || (scopes & ~kAllScopes)) return MMS_E_ARGUMENT;
        if (!Valid(out) || out->reserved) return MMS_E_ARGUMENT;
        const std::uint64_t epoch = registry_.Refresh().ProjectEpoch();
        if (!epoch) return MMS_E_THREAD;
        MmsUiCatalogSnapshotV1 result{};
        const MmsResult status = BuildSnapshot(client, scopes, epoch, result);
        if (status) return status;
        *out = result;
        return MMS_OK;
    }

    MmsResult Resolve(UiClient& client, const MmsUiTargetRefV1* expected,
        MmsUiCatalogEntryV1* out, MmsHandle* leaseOut) {
        const MmsResult check = CheckClient(client, false);
        if (check) return check;
        if (!expected || !Valid(expected) || !expected->element || !out ||
            !Valid(out) || out->reserved || !leaseOut)
            return MMS_E_ARGUMENT;
        const std::uint64_t epoch = registry_.Refresh().ProjectEpoch();
        if (!epoch) return MMS_E_THREAD;
        const ElementRecord* record = FindElement(expected->element);
        if (!record) return MMS_E_STALE;
        const auto found = publication_.find(record->handle);
        const PublishedEntry* published =
            found == publication_.end() ? nullptr : &found->second;
        if (record->nativeObserved && (!published || !NativeBranchValid(*published)))
            return MMS_E_STALE;
        Projection projection;
        MmsResult status = Project(*record, published, epoch, projection);
        if (status) return status;
        if (expected->projectEpoch != epoch ||
            expected->instanceGeneration != projection.target.instanceGeneration)
            return MMS_E_STALE;

        std::uint64_t textBytes = 0;
        if (!AddProjectionBytes(projection, textBytes)) return MMS_E_MEMORY;
        if (textBytes > kMaxSnapshotBytes) return MMS_E_MEMORY;
        if (textBytes > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max()))
            return MMS_E_MEMORY;

        auto lease = std::make_unique<Lease>();
        lease->owner = &client;
        lease->ownerId = client.id;
        lease->entryOnly = true;
        lease->elements.resize(1);
        lease->text.resize(static_cast<std::size_t>(textBytes));
        std::size_t offset = 0;
        lease->elements[0] = BuildEntry(projection, lease->text, offset);
        if (offset != lease->text.size()) return MMS_E_FAILED;

        const std::uint64_t charge = LeaseCharge(*lease);
        if (charge == std::numeric_limits<std::uint64_t>::max()) return MMS_E_MEMORY;
        lease->charge = charge;
        std::map<std::string, Usage>::iterator usage;
        status = CheckLeaseBudget(client, charge, usage);
        if (status) return status;
        MmsHandle handle = 0;
        status = ReserveSharedHandle(handle);
        if (status) return status;
        const auto inserted = leases_.emplace(handle, std::move(lease));
        if (!inserted.second) return MMS_E_NOT_READY;
        const Lease& stored = *inserted.first->second;
        AddLeaseUsage(usage, charge);
        *out = stored.elements[0];
        *leaseOut = handle;
        return MMS_OK;
    }

    // Registry lookups are owner-thread only. Native observations and plugin
    // views both use their published target identity, never an HWND lookup.
    MmsResult Geometry(const ElementRecord& record, MmsUiGeometrySnapshotV1& value,
                       const MmsUiTargetRefV1* expected) const {
        const auto epoch = registry_.Refresh().ProjectEpoch();
        if (!epoch || (expected && (record.handle != expected->element || epoch != expected->projectEpoch)))
            return MMS_E_STALE;
        value.h = Header<MmsUiGeometrySnapshotV1>();
        bool visible = false;
        if (record.nativeObserved) {
            const auto found = publication_.find(record.handle);
            if (found == publication_.end() || !NativeBranchValid(found->second)) return MMS_E_STALE;
            const auto& p = found->second;
            if ((p.pointerInput || p.paintLayer) && editorGeometryPending_) return MMS_E_NOT_READY;
            if (expected && p.instance != expected->instanceGeneration) return MMS_E_STALE;
            if ((p.scope & MMS_UI_CATALOG_MAIN_MENU) || p.localSpaceOnly) return MMS_E_UNSUPPORTED;
            if (!p.instance || !(p.knownFields & MMS_UI_CATALOG_BOUNDS)) return MMS_E_NOT_READY;
            value.target = {Header<MmsUiTargetRefV1>(), p.handle, p.instance, epoch};
            value.geometryRevision = p.geometryRevision;
            value.targetDpi = value.clientDpi = p.coordinateDpi;
            const double scale = p.coordinateDpi / 96.0;
            if (p.pixelBounds) {
                value.originPx = {double(p.pixels[0]), double(p.pixels[1])};
                value.widthDip = (double(p.pixels[2]) - p.pixels[0]) / scale;
                value.heightDip = (double(p.pixels[3]) - p.pixels[1]) / scale;
            } else {
                value.originPx = {p.bounds.x * scale, p.bounds.y * scale};
                value.widthDip = p.bounds.width;
                value.heightDip = p.bounds.height;
            }
            visible = (p.knownFields & MMS_UI_CATALOG_VISIBLE) && (p.state & MMS_UI_CATALOG_STATE_VISIBLE);
        } else {
            if (record.desc.kind == MMS_UI_MENU || record.desc.kind == MMS_UI_MENU_ITEM) return MMS_E_UNSUPPORTED;
            MmsUiDirtyRectV1 bounds{};
            bool menu = false;
            if (!registry_.Refresh().CatalogTarget(record.handle, value.target, bounds, visible, menu, &value))
                return MMS_E_NOT_READY;
            if (menu) return MMS_E_UNSUPPORTED;
            if (expected && value.target.instanceGeneration != expected->instanceGeneration) return MMS_E_STALE;
        }
        // A hidden instance can still be resolved, but cannot be acquired.
        if (expected && (!visible || !value.geometryRevision || value.widthDip <= 0 || value.heightDip <= 0))
            return MMS_E_NOT_READY;
        return MMS_OK;
    }

    MmsResult ResolveGeometry(UiClient& client, MmsString id, MmsUiTargetRefV1* out) {
        if (auto result = CheckClient(client, false)) return result;
        if (!Valid(out) || !id.data || !id.bytes || id.bytes > 128) return MMS_E_ARGUMENT;
        const auto name = String(id);
        if (!ValidId(name)) return MMS_E_ARGUMENT;
        const auto found = registry_.elements.find(name);
        if (found == registry_.elements.end()) return MMS_E_NOT_FOUND;
        MmsUiGeometrySnapshotV1 value{};
        if (auto result = Geometry(found->second, value, nullptr)) return result;
        *out = value.target;
        return MMS_OK;
    }

    MmsResult AcquireGeometry(UiClient& client, const MmsUiTargetRefV1* expected,
                              std::uint64_t revision, MmsUiGeometrySnapshotV1* out) {
        if (auto result = CheckClient(client, false)) return result;
        if (!Valid(expected) || !expected->element || !expected->instanceGeneration ||
            !expected->projectEpoch || !Valid(out)) return MMS_E_ARGUMENT;
        const auto published = publication_.find(expected->element);
        const ElementRecord* record = nullptr;
        if (published != publication_.end()) {
            const auto found = registry_.elements.find(published->second.id);
            if (found != registry_.elements.end()) record = &found->second;
        } else record = FindElement(expected->element);
        if (!record) return MMS_E_STALE;
        MmsUiGeometrySnapshotV1 value{};
        if (auto result = Geometry(*record, value, expected)) return result;
        if (revision && revision != value.geometryRevision) return MMS_E_STALE;
        auto lease = std::make_unique<Lease>();
        lease->owner = &client;
        lease->ownerId = client.id;
        lease->geometryId = String(record->desc.id);
        lease->charge = LeaseCharge(*lease);
        std::map<std::string, Usage>::iterator usage;
        if (auto result = CheckLeaseBudget(client, lease->charge, usage)) return result;
        if (auto result = ReserveSharedHandle(value.handle)) return result;
        lease->geometry = value;
        const auto inserted = leases_.emplace(value.handle, std::move(lease));
        if (!inserted.second) return MMS_E_NOT_READY;
        AddLeaseUsage(usage, inserted.first->second->charge);
        *out = value;
        return MMS_OK;
    }

    MmsResult MapPoints(UiClient& client, MmsHandle handle, std::uint32_t from, std::uint32_t to,
                        const MmsUiGeometryPointV1* points, std::uint32_t count, MmsUiGeometryPointV1* out) {
        if (auto result = CheckClient(client, false)) return result;
        const auto space = [](std::uint32_t id) {
            return id == MMS_UI_GEOMETRY_LOCAL_DIP || id == MMS_UI_GEOMETRY_CLIENT_DIP ||
                   id == MMS_UI_GEOMETRY_CLIENT_PX || id == MMS_UI_GEOMETRY_SCREEN_PX;
        };
        if (!space(from) || !space(to) || !handle || !count || count > MMS_UI_GEOMETRY_MAX_POINTS ||
            !points || !out) return MMS_E_ARGUMENT;
        const auto a = reinterpret_cast<std::uintptr_t>(points);
        const auto b = reinterpret_cast<std::uintptr_t>(out);
        const auto bytes = count * sizeof(*points);
        if (a > UINTPTR_MAX - bytes || b > UINTPTR_MAX - bytes ||
            (a != b && a < b + bytes && b < a + bytes)) return MMS_E_ARGUMENT;
        const auto found = leases_.find(handle);
        if (found == leases_.end() || !found->second->geometry.handle) return MMS_E_NOT_FOUND;
        Lease& lease = *found->second;
        if (lease.owner != &client) return MMS_E_ARGUMENT;
        if (lease.geometryStale) return MMS_E_STALE;
        const auto& snapshot = lease.geometry;
        const auto record = registry_.elements.find(lease.geometryId);
        MmsUiGeometrySnapshotV1 current{};
        if (record == registry_.elements.end() || Geometry(record->second, current, &snapshot.target) ||
            current.geometryRevision != snapshot.geometryRevision) {
            // Once an input operation has observed a failed publication, it
            // must reacquire even if the same HWND and dimensions return.
            lease.geometryStale = true;
            return MMS_E_STALE;
        }

        const bool usesScreen = (from == MMS_UI_GEOMETRY_SCREEN_PX) != (to == MMS_UI_GEOMETRY_SCREEN_PX);
        POINT screenOrigin{0, 0};
        if (usesScreen) {
            const HWND hwnd = registry_.Paint().Window();
            if (!hwnd || !ClientToScreen(hwnd, &screenOrigin)) return MMS_E_NOT_READY;
        }
        const auto scale = [&](std::uint32_t id) {
            return id == MMS_UI_GEOMETRY_LOCAL_DIP ? snapshot.targetDpi / 96.0 :
                   id == MMS_UI_GEOMETRY_CLIENT_DIP ? snapshot.clientDpi / 96.0 : 1.0;
        };
        const auto localOffset = (from == MMS_UI_GEOMETRY_LOCAL_DIP) - (to == MMS_UI_GEOMETRY_LOCAL_DIP);
        const auto screenOffset = (to == MMS_UI_GEOMETRY_SCREEN_PX) - (from == MMS_UI_GEOMETRY_SCREEN_PX);
        const double source = scale(from), destination = scale(to);
        const auto convert = [&](MmsUiGeometryPointV1 p) -> MmsUiGeometryPointV1 {
            if (from == to) return p;
            return {(p.x * source + localOffset * snapshot.originPx.x + screenOffset * screenOrigin.x) / destination,
                    (p.y * source + localOffset * snapshot.originPx.y + screenOffset * screenOrigin.y) / destination};
        };
        // Stage ordinary pointer/rectangle batches on the stack. Validate a
        // large batch in full before writing even one in-place result.
        MmsUiGeometryPointV1 small[8];
        for (std::uint32_t i = 0; i < count; ++i) {
            const auto point = convert(points[i]);
            if (!std::isfinite(point.x) || !std::isfinite(point.y)) return MMS_E_ARGUMENT;
            if (count <= 8) small[i] = point;
        }
        if (count <= 8) std::memcpy(out, small, bytes);
        else for (std::uint32_t i = 0; i < count; ++i) out[i] = convert(points[i]);
        return MMS_OK;
    }

    struct TimelineAxis {
        const std::vector<int32_t>& dividers;
        double origin, scale, size;

        double Local(int32_t px) const { return (px - origin) / scale; }
        uint32_t Hit(double dip) const {
            // Compare in DIP, exactly as in the pointer event and inverse
            // bounds. Multiplying back and truncating can lose a pixel.
            return uint32_t(std::upper_bound(dividers.begin(), dividers.end(), dip,
                [&](double value, int32_t px) { return value < Local(px); }) - dividers.begin());
        }
        void Bounds(uint32_t index, double& low, double& high) const {
            low = index ? Local(dividers[index - 1]) : 0.0;
            high = index < dividers.size() ? Local(dividers[index]) : size;
        }
    };

    struct TimelineQuery {
        const MmsUiTimelineViewV1* expected;
        MmsUiTimelineCellV1* out = nullptr;
        const MmsUiGeometryPointV1* point = nullptr;
        int32_t frame = 0;
        uint32_t row = 0;
    };

    MmsResult Timeline(UiClient& client, TimelineQuery query, MmsUiTimelineViewV1* read = nullptr,
                       const MmsUiTargetRefV1* target = nullptr, uint64_t revision = 0) {
        const auto& [expected, out, point, frame, row] = query;
        if (auto r = CheckClient(client, false)) return r;
        if (out && !Valid(out)) return MMS_E_ARGUMENT;
        if (read) {
            if (!Valid(read)) return MMS_E_ARGUMENT;
        } else {
            if (!Valid(expected) || !expected->scrollRevision || !expected->rowsRevision) return MMS_E_ARGUMENT;
            target = &expected->target;
            revision = expected->geometryRevision;
        }
        if (!Valid(target) || !target->element || !target->instanceGeneration || !target->projectEpoch ||
            !revision || (point && (!std::isfinite(point->x) || !std::isfinite(point->y)))) return MMS_E_ARGUMENT;
        const auto native = publication_.find(target->element);
        if (native == publication_.end()) return FindElement(target->element) ? MMS_E_UNSUPPORTED : MMS_E_STALE;
        if (!native->second.timeline || !timelineSource_) return MMS_E_UNSUPPORTED;
        if (!read && !out && (!native->second.pointerInput ||
            !(native->second.state & MMS_UI_CATALOG_STATE_ENABLED))) return MMS_E_NOT_READY;
        const auto record = registry_.elements.find(native->second.id);
        if (record == registry_.elements.end() || !record->second.nativeObserved) return MMS_E_STALE;
        MmsUiGeometrySnapshotV1 g{};
        if (auto r = Geometry(record->second, g, target)) return r;
        if (revision != g.geometryRevision) return MMS_E_STALE;

        const auto& t = *native->second.timeline;
        MmsUiTimelineViewV1 v{Header<MmsUiTimelineViewV1>(), g.target, revision};
        v.part = t.part;
        const double scale = g.targetDpi / 96.0;
        const TimelineAxis x{t.columns, g.originPx.x, scale, (t.rightPx - g.originPx.x) / scale};
        const TimelineAxis y{t.rows, g.originPx.y, scale, (t.bottomPx - g.originPx.y) / scale};
        v.columnCount = t.part == MMS_UI_TIMELINE_TRACKS ? 0 : uint32_t(t.columns.size() + 1);
        v.rowCount = t.part == MMS_UI_TIMELINE_RULER ? 0 : uint32_t(t.rows.size() + 1);
        MmsUiTimelineCellV1 cell{Header<MmsUiTimelineCellV1>()};
        cell.kind = MMS_UI_TIMELINE_EMPTY;
        cell.ownerSlot = cell.index = cell.column = cell.row = UINT32_MAX;
        if (out && v.rowCount) cell.row = point ? y.Hit(point->y) : row;
        if (auto r = timelineSource_(v, cell.row < v.rowCount ? &cell : nullptr)) return r;
        if (!v.scrollRevision || !v.rowsRevision || v.firstFrame < frame_limits::minimum ||
            v.firstFrame > frame_limits::maximum) return MMS_E_NOT_READY;
        const auto remaining = int64_t(frame_limits::maximum) - v.firstFrame + 1;
        if (remaining < v.columnCount) v.columnCount = uint32_t(remaining);
        if (expected && (expected->scrollRevision != v.scrollRevision || expected->rowsRevision != v.rowsRevision ||
            expected->part != v.part || expected->firstFrame != v.firstFrame || expected->columnCount != v.columnCount ||
            expected->rowCount != v.rowCount || expected->modelSlot != v.modelSlot || expected->listScroll != v.listScroll))
            return MMS_E_STALE;
        if (read) *read = v;
        if (!out) return MMS_OK;
        if (point) {
            if (point->x < 0 || point->x >= x.size || point->y < 0 || point->y >= y.size) return MMS_E_NOT_FOUND;
        } else if ((!v.columnCount && frame != 0) || (!v.rowCount && row != UINT32_MAX)) return MMS_E_ARGUMENT;
        if (v.rowCount && cell.row >= v.rowCount) return MMS_E_NOT_FOUND;
        if (v.columnCount) {
            const int64_t column = point ? int64_t(x.Hit(point->x)) : int64_t(frame) - v.firstFrame;
            const auto signedFrame = v.firstFrame + column;
            if (column < 0 || column >= v.columnCount || signedFrame < frame_limits::minimum ||
                signedFrame > frame_limits::maximum) return MMS_E_NOT_FOUND;
            cell.column = uint32_t(column);
            cell.frame = int32_t(signedFrame);
        }
        x.Bounds(v.columnCount ? cell.column : 0, cell.left, cell.right);
        y.Bounds(v.rowCount ? cell.row : 0, cell.top, cell.bottom);
        *out = cell;
        return MMS_OK;
    }

    MmsResult ReleaseLease(UiClient& client, MmsHandle handle, bool geometry = false) {
        const MmsResult check = CheckClient(client, true);
        if (check) return check;
        if (!handle) return MMS_E_ARGUMENT;
        auto found = leases_.find(handle);
        if (found == leases_.end()) return MMS_E_NOT_FOUND;
        const Lease& lease = *found->second;
        if (bool(lease.geometry.handle) != geometry) return MMS_E_NOT_FOUND;
        if (lease.owner != &client) return MMS_E_ARGUMENT;
        RemoveLeaseUsage(lease);
        leases_.erase(found);
        return MMS_OK;
    }

    void SaturateRevision() noexcept {
        if (revision_ != std::numeric_limits<std::uint64_t>::max()) ++revision_;
    }

    MmsResult Publish(const HostUiCatalogPublication& publication) {
        if (GetCurrentThreadId() != registry_.thread_) return MMS_E_THREAD;
        if (registry_.InCallback()) return MMS_E_BUSY;
        if (publication.coordinateDpi < 48 || publication.coordinateDpi > 960) return MMS_E_ARGUMENT;
        if (publication.availableScopes & ~kAllScopes)
            throw std::invalid_argument("catalog available scopes");
        if (publication.coverageFlags & ~kCoverageFields)
            throw std::invalid_argument("catalog coverage");
        if (publication.entries.size() > kMaxEntries) return MMS_E_MEMORY;
        std::uint64_t textBytes = 0;
        for (const auto& entry : publication.entries) {
            ValidatePublicationEntry(entry);
            if (!AddBytes(textBytes, entry.id.size()) ||
                !AddBytes(textBytes, entry.parentId.size()) ||
                !AddBytes(textBytes, entry.label.size()) ||
                !AddBytes(textBytes, entry.commandId.size()) ||
                !AddBytes(textBytes, entry.propertyId.size()))
                return MMS_E_MEMORY;
        }
        if (textBytes > kMaxSnapshotBytes) return MMS_E_MEMORY;

        std::map<std::string, MmsHandle> previousObservations;
        for (const auto& item : publication_) {
            if (item.second.observation)
                previousObservations.emplace(item.second.id, item.second.handle);
        }

        std::map<std::string, ElementRecord> candidate = registry_.elements;
        for (auto it = candidate.begin(); it != candidate.end();) {
            if (it->second.nativeObserved) it = candidate.erase(it);
            else ++it;
        }

        std::shared_ptr<Arena> arena;
        std::map<MmsHandle, PublishedEntry> next;
        std::set<std::string> newIds;
        std::uint64_t localNext = registry_.next_;
        std::uint64_t localDescription = description_;
        auto allocateHandle = [&](MmsHandle& handle) noexcept -> bool {
            if (!localNext || localNext == std::numeric_limits<std::uint64_t>::max())
                return false;
            handle = localNext++;
            return true;
        };
        auto intern = [&](const std::string& value) -> MmsString {
            if (!arena) arena = std::make_shared<Arena>();
            return InternString(*arena, value);
        };

        for (const auto& entry : publication.entries) {
            if (entry.reuseElement) continue;
            if (candidate.find(entry.id) != candidate.end() ||
                !newIds.insert(entry.id).second)
                throw std::invalid_argument("catalog observation conflict");
            MmsHandle handle = 0;
            const auto previous = previousObservations.find(entry.id);
            if (previous != previousObservations.end()) handle = previous->second;
            else if (!allocateHandle(handle)) return MMS_E_NOT_READY;
            if (!next.emplace(handle, PublishedEntry{}).second)
                throw std::invalid_argument("catalog handle conflict");

            std::uint64_t generation = 0;
            const auto previousElement = registry_.elements.find(entry.id);
            if (previousElement != registry_.elements.end() &&
                previousElement->second.nativeObserved &&
                previousElement->second.handle == handle) {
                generation = previousElement->second.desc.generation;
            } else {
                if (localDescription == std::numeric_limits<std::uint64_t>::max())
                    return MMS_E_NOT_READY;
                generation = localDescription++;
            }

            ElementRecord element;
            element.nativeObserved = true;
            element.handle = handle;
            element.desc.h = Header<MmsUiElementV1>();
            element.desc.id = intern(entry.id);
            element.desc.ownerPlugin = MmsString{kHostOwner, kHostOwnerBytes};
            element.desc.parentId = intern(entry.parentId);
            element.desc.label = intern(entry.label);
            element.desc.commandId = entry.commandId.empty() ? MmsString{} : intern(entry.commandId);
            element.desc.propertyId = entry.propertyId.empty() ? MmsString{} : intern(entry.propertyId);
            element.desc.surfaceId = MmsString{};
            element.desc.kind = entry.kind;
            element.desc.capabilities = 0;
            element.desc.generation = generation;
            element.arena = arena;
            element.defaultParent = entry.parentId;
            element.visible = true;
            if (!candidate.emplace(entry.id, std::move(element)).second)
                throw std::invalid_argument("catalog observation conflict");

            PublishedEntry& stored = next[handle];
            stored.handle = handle;
            stored.observation = true;
            stored.alias = false;
            stored.id = entry.id;
            stored.parentId = entry.parentId;
            stored.label = entry.label;
            stored.commandId = entry.commandId;
            stored.propertyId = entry.propertyId;
            stored.instance = entry.instance;
            stored.bounds = entry.bounds;
            stored.localSpaceOnly = entry.localSpaceOnly;
            stored.pointerInput = entry.pointerInput;
            stored.paintLayer = entry.paintLayer;
            if (entry.timeline) stored.timeline = std::make_shared<const HostTimelinePart>(*entry.timeline);
            stored.curve = entry.curve;
            stored.coordinateDpi = publication.coordinateDpi;
            if (entry.pixelBounds) {
                if (!(entry.knownFields & MMS_UI_CATALOG_BOUNDS) || entry.rightPx < entry.leftPx ||
                    entry.bottomPx < entry.topPx) return MMS_E_ARGUMENT;
                stored.pixelBounds = true;
                stored.pixels = {entry.leftPx, entry.topPx, entry.rightPx, entry.bottomPx};
            }
            stored.kind = entry.kind;
            stored.role = entry.role;
            stored.scope = entry.scope;
            stored.knownFields = entry.knownFields;
            stored.state = entry.state;
            stored.ordinal = entry.ordinal;
        }

        std::map<MmsHandle, const ElementRecord*> byHandle;
        for (const auto& item : candidate) {
            if (!byHandle.emplace(item.second.handle, &item.second).second)
                return MMS_E_STALE;
        }
        for (const auto& entry : publication.entries) {
            if (!entry.reuseElement) continue;
            const auto found = byHandle.find(entry.reuseElement);
            if (found == byHandle.end() || found->second->nativeObserved)
                throw std::invalid_argument("catalog reuse element");
            if (!SameText(found->second->desc.id, entry.id))
                throw std::invalid_argument("catalog reuse id");
            if (!next.emplace(entry.reuseElement, PublishedEntry{}).second)
                throw std::invalid_argument("catalog reuse conflict");
            PublishedEntry& stored = next[entry.reuseElement];
            stored.handle = entry.reuseElement;
            stored.observation = false;
            stored.alias = true;
            stored.id = entry.id;
            stored.parentId = entry.parentId;
            stored.label = entry.label;
            stored.instance = entry.instance;
            stored.bounds = entry.bounds;
            stored.kind = entry.kind;
            stored.role = entry.role;
            stored.scope = entry.scope;
            stored.knownFields = entry.knownFields;
            stored.state = entry.state;
            stored.ordinal = entry.ordinal;
        }

        std::map<std::string, std::string> effectiveParents;
        for (const auto& item : candidate) {
            const MmsString parent = item.second.desc.parentId;
            std::string value;
            if (parent.bytes) {
                if (!parent.data) throw std::invalid_argument("catalog parent");
                value.assign(parent.data, static_cast<std::size_t>(parent.bytes));
            }
            effectiveParents.emplace(item.first, std::move(value));
        }
        for (const auto& item : next) {
            const PublishedEntry& published = item.second;
            if (published.observation) {
                effectiveParents[published.id] = published.parentId;
            } else if (published.alias && !published.parentId.empty()) {
                effectiveParents[published.id] = published.parentId;
            }
        }
        // Bound all repeated parent walks, including validation before storage.
        // This is a work quota, not a claim about process peak memory.
        constexpr std::uint64_t kMaxParentSteps =
            kMaxSnapshotBytes / (2 * sizeof(PublishedAncestor) + 1);
        std::uint64_t parentSteps = 0;
        for (const auto& item : next) {
            std::set<std::string> seen;
            std::string current = item.second.id;
            std::uint64_t steps = 0;
            while (!current.empty()) {
                if (++parentSteps > kMaxParentSteps) return MMS_E_MEMORY;
                if (!seen.insert(current).second) throw std::invalid_argument("catalog cycle");
                const auto parent = effectiveParents.find(current);
                if (parent == effectiveParents.end() || parent->second.empty()) break;
                current = parent->second;
                if (++steps > effectiveParents.size()) throw std::invalid_argument("catalog cycle");
            }
        }
        std::uint64_t ancestryBudget = textBytes;
        for (auto& item : next) {
            PublishedEntry& entry = item.second;
            if (!entry.observation) continue;
            entry.parentHandle = 0;
            entry.ancestors.clear();
            if (entry.parentId.empty()) continue;
            std::string currentId = entry.parentId;
            std::uint64_t steps = 0;
            while (!currentId.empty()) {
                if (++parentSteps > kMaxParentSteps) return MMS_E_MEMORY;
                if (++steps > effectiveParents.size()) throw std::invalid_argument("catalog cycle");
                const auto parent = candidate.find(currentId);
                if (parent == candidate.end()) throw std::invalid_argument("catalog parent");
                PublishedAncestor ancestor;
                ancestor.id = currentId;
                ancestor.handle = parent->second.handle;
                // Pre-charge growth slack before push_back can allocate. All
                // ancestor copies share this publication-wide text/storage cap.
                if (!AddProduct(ancestryBudget, 2, sizeof(PublishedAncestor)) ||
                    !AddBytes(ancestryBudget, ancestor.id.capacity()) ||
                    !AddBytes(ancestryBudget, 1) || ancestryBudget > kMaxSnapshotBytes)
                    return MMS_E_MEMORY;
                entry.ancestors.push_back(std::move(ancestor));
                if (entry.ancestors.size() == 1) entry.parentHandle = parent->second.handle;
                const auto nextParent = effectiveParents.find(currentId);
                if (nextParent == effectiveParents.end() || nextParent->second.empty()) break;
                currentId = nextParent->second;
            }
        }
        std::uint64_t actualAncestryBytes = textBytes;
        for (const auto& item : next) {
            if (!AddProduct(actualAncestryBytes, item.second.ancestors.capacity(), sizeof(PublishedAncestor)))
                return MMS_E_MEMORY;
            for (const auto& ancestor : item.second.ancestors)
                if (!AddBytes(actualAncestryBytes, ancestor.id.capacity()) || !AddBytes(actualAncestryBytes, 1))
                    return MMS_E_MEMORY;
        }
        if (actualAncestryBytes > kMaxSnapshotBytes) return MMS_E_MEMORY;
        for (const auto& entry : publication.entries) {
            if (entry.reuseElement && !entry.parentId.empty() &&
                candidate.find(entry.parentId) == candidate.end())
                throw std::invalid_argument("catalog parent");
        }

        std::uint32_t available = publication.availableScopes & kNativeScopes;
        for (const auto& entry : publication.entries) available |= entry.scope;
        available &= kNativeScopes;
        const std::uint32_t coverage = publication.coverageFlags |
            MMS_UI_CATALOG_REGISTRY_COMPLETE | MMS_UI_CATALOG_INCOMPLETE_NATIVE;
        if (!editorGeometryPending_ && SamePublication(next, publication_) && available == availableScopes_ &&
            coverage == coverageFlags_)
            return MMS_OK;
        if (revision_ == std::numeric_limits<std::uint64_t>::max()) return MMS_E_NOT_READY;

        // Preserve unrelated leases on label/state updates. A move away and
        // back is still two publications, even when the bounds match again.
        for (auto& [handle, item] : next) {
            const auto old = publication_.find(handle);
            item.geometryRevision = !(editorGeometryPending_ && (item.pointerInput || item.paintLayer)) &&
                old != publication_.end() && SameGeometry(old->second, item)
                ? old->second.geometryRevision : revision_ + 1;
        }
        registry_.elements.swap(candidate);
        registry_.next_ = localNext;
        description_ = localDescription;
        publication_.swap(next);
        editorGeometryPending_ = false;
        availableScopes_ = available;
        coverageFlags_ = coverage;
        ++revision_;
        return MMS_OK;
    }

    void RetireInstance(std::uint64_t instance) noexcept {
        if (GetCurrentThreadId() != registry_.thread_) return;
        bool changed = false;
        for (auto it = registry_.elements.begin(); it != registry_.elements.end();) {
            const auto published = publication_.find(it->second.handle);
            if (published != publication_.end() && published->second.observation &&
                published->second.instance == instance) {
                it = registry_.elements.erase(it);
                changed = true;
            } else {
                ++it;
            }
        }
        for (auto it = publication_.begin(); it != publication_.end();) {
            if (it->second.instance == instance) {
                it = publication_.erase(it);
                changed = true;
            } else {
                ++it;
            }
        }
        if (changed) SaturateRevision();
    }

    void Suspend() noexcept {
        if (GetCurrentThreadId() != registry_.thread_) return;
        bool changed = false;
        for (auto it = registry_.elements.begin(); it != registry_.elements.end();) {
            if (it->second.nativeObserved) {
                it = registry_.elements.erase(it);
                changed = true;
            } else {
                ++it;
            }
        }
        if (!publication_.empty()) {
            publication_.clear();
            changed = true;
        }
        if (availableScopes_) {
            availableScopes_ = 0;
            changed = true;
        }
        const std::uint32_t coverage =
            (coverageFlags_ & MMS_UI_CATALOG_REGISTRY_COMPLETE) |
            MMS_UI_CATALOG_INCOMPLETE_NATIVE;
        if (coverage != coverageFlags_) {
            coverageFlags_ = coverage;
            changed = true;
        }
        if (changed) SaturateRevision();
    }

    bool HasLeases(const UiClient& client) const noexcept {
        for (const auto& item : leases_) {
            if (item.second && item.second->owner == &client) return true;
        }
        for (const auto& lock : viewportLocks_) {
            if (lock.second == &client) return true;
        }
        return false;
    }
};

UiCatalog::UiCatalog(UiRegistry& registry)
    : impl_(std::make_unique<Impl>(registry)) {}

UiCatalog::~UiCatalog() = default;

MmsUiCatalogApiV1 UiCatalog::Api(UiClient& client) {
    Impl::ApiContext* apiContext = impl_->Context(client);
    MmsUiCatalogApiV1 api{};
    api.h = Header<MmsUiCatalogApiV1>();
    api.context = apiContext;
    api.getCapabilities = +[](void* raw, MmsUiCatalogCapabilitiesV1* out) -> MmsResult {
        auto* context = static_cast<Impl::ApiContext*>(raw);
        if (!context || !context->owner || !context->client) return MMS_E_ARGUMENT;
        if (!context->client->registry || context->client->registry != &context->owner->registry_)
            return MMS_E_ARGUMENT;
        return Boundary([&] { return context->owner->Capabilities(*context->client, out); });
    };
    api.acquireSnapshot = +[](void* raw, std::uint32_t scopes,
        MmsUiCatalogSnapshotV1* out) -> MmsResult {
        auto* context = static_cast<Impl::ApiContext*>(raw);
        if (!context || !context->owner || !context->client) return MMS_E_ARGUMENT;
        if (!context->client->registry || context->client->registry != &context->owner->registry_)
            return MMS_E_ARGUMENT;
        return Boundary([&] {
            return context->owner->AcquireSnapshot(*context->client, scopes, out);
        });
    };
    api.resolveElement = +[](void* raw, const MmsUiTargetRefV1* expected,
        MmsUiCatalogEntryV1* out, MmsHandle* lease) -> MmsResult {
        auto* context = static_cast<Impl::ApiContext*>(raw);
        if (!context || !context->owner || !context->client) return MMS_E_ARGUMENT;
        if (!context->client->registry || context->client->registry != &context->owner->registry_)
            return MMS_E_ARGUMENT;
        return Boundary([&] {
            return context->owner->Resolve(*context->client, expected, out, lease);
        });
    };
    api.releaseSnapshot = +[](void* raw, MmsHandle handle) -> MmsResult {
        auto* context = static_cast<Impl::ApiContext*>(raw);
        if (!context || !context->owner || !context->client) return MMS_E_ARGUMENT;
        if (!context->client->registry || context->client->registry != &context->owner->registry_)
            return MMS_E_ARGUMENT;
        return Boundary([&] {
            return context->owner->ReleaseLease(*context->client, handle);
        });
    };
    return api;
}

MmsUiGeometryApiV1 UiCatalog::GeometryApi(UiClient& client) {
    MmsUiGeometryApiV1 api{Header<MmsUiGeometryApiV1>(), impl_->Context(client)};
    api.resolve = [](void* raw, MmsString id, MmsUiTargetRefV1* out) {
        auto* c = static_cast<Impl::ApiContext*>(raw);
        return c ? Boundary([&] { return c->owner->ResolveGeometry(*c->client, id, out); }) : MMS_E_ARGUMENT;
    };
    api.acquire = [](void* raw, const MmsUiTargetRefV1* target, uint64_t rev, MmsUiGeometrySnapshotV1* out) {
        auto* c = static_cast<Impl::ApiContext*>(raw);
        return c ? Boundary([&] { return c->owner->AcquireGeometry(*c->client, target, rev, out); }) : MMS_E_ARGUMENT;
    };
    api.mapPoints = [](void* raw, MmsHandle lease, uint32_t from, uint32_t to,
                       const MmsUiGeometryPointV1* in, uint32_t count, MmsUiGeometryPointV1* out) {
        auto* c = static_cast<Impl::ApiContext*>(raw);
        return c ? Boundary([&] { return c->owner->MapPoints(*c->client, lease, from, to, in, count, out); }) : MMS_E_ARGUMENT;
    };
    api.releaseSnapshot = [](void* raw, MmsHandle lease) {
        auto* c = static_cast<Impl::ApiContext*>(raw);
        return c ? Boundary([&] { return c->owner->ReleaseLease(*c->client, lease, true); }) : MMS_E_ARGUMENT;
    };
    return api;
}

void UiCatalog::SetTimelineSource(HostTimelineSource source) {
    impl_->timelineSource_ = std::move(source);
}

bool UiCatalog::TimelineCurrent(UiClient& client, const MmsUiTimelineViewV1& view) const noexcept {
    return Boundary([&] { return impl_->Timeline(client, {&view}); }) == MMS_OK;
}

MmsUiTimelineApiV1 UiCatalog::TimelineApi(UiClient& client) {
    MmsUiTimelineApiV1 api{Header<MmsUiTimelineApiV1>(), impl_->Context(client)};
    api.readView = [](void* raw, const MmsUiTargetRefV1* target, uint64_t revision, MmsUiTimelineViewV1* out) {
        auto* c = static_cast<Impl::ApiContext*>(raw);
        if (!c || !out) return MMS_E_ARGUMENT;
        return Boundary([&] { return c->owner->Timeline(*c->client, {}, out, target, revision); });
    };
    api.hitTest = [](void* raw, const MmsUiTimelineViewV1* view, const MmsUiGeometryPointV1* point, MmsUiTimelineCellV1* out) {
        auto* c = static_cast<Impl::ApiContext*>(raw);
        if (!c || !point || !out) return MMS_E_ARGUMENT;
        return Boundary([&] { return c->owner->Timeline(*c->client, {view, out, point}); });
    };
    api.locate = [](void* raw, const MmsUiTimelineViewV1* view, int32_t frame, uint32_t row, MmsUiTimelineCellV1* out) {
        auto* c = static_cast<Impl::ApiContext*>(raw);
        if (!c || !out) return MMS_E_ARGUMENT;
        return Boundary([&] { return c->owner->Timeline(*c->client, {view, out, nullptr, frame, row}); });
    };
    api.bindPointer = [](void* raw, const MmsUiTimelineViewV1* view, MmsHandle region) {
        auto* c = static_cast<Impl::ApiContext*>(raw);
        if (!c || !region) return MMS_E_ARGUMENT;
        return Boundary([&] {
            if (auto r = c->owner->Timeline(*c->client, {view})) return r;
            return c->owner->registry_.Input().BindTimeline(*c->client, *view, region);
        });
    };
    api.applyScroll = [](void* raw, const MmsUiTimelineViewV1* expected, const MmsUiTimelineScrollV1* request) {
        auto* c = static_cast<Impl::ApiContext*>(raw);
        if (!c) return MMS_E_ARGUMENT;
        return c->owner->registry_.Input().ApplyTimelineScroll(*c->client, expected, request);
    };
    api.seekFrame = [](void* raw, const MmsUiTimelineViewV1* expected, int32_t targetFrame, uint32_t flags) {
        auto* c = static_cast<Impl::ApiContext*>(raw);
        if (!c) return MMS_E_ARGUMENT;
        return c->owner->registry_.Input().ApplyTimelineSeek(*c->client, expected, targetFrame, flags);
    };
    api.setEditMode = [](void* raw, const MmsUiTimelineViewV1* expected, int32_t editMode) {
        auto* c = static_cast<Impl::ApiContext*>(raw);
        if (!c) return MMS_E_ARGUMENT;
        return c->owner->registry_.Input().ApplyTimelineEditMode(*c->client, expected, editMode);
    };
    api.selectActiveModel = [](void* raw, const MmsUiTimelineViewV1* expected, const MmsObjectRef* model) {
        auto* c = static_cast<Impl::ApiContext*>(raw);
        if (!c) return MMS_E_ARGUMENT;
        return c->owner->registry_.Input().ApplyTimelineSelectModel(*c->client, expected, model);
    };
    return api;
}

void UiCatalog::SetPointerSource(HostPointerSource source) { impl_->pointerSource_ = std::move(source); }
void UiCatalog::SetViewportLockSink(HostViewportLockSink sink) { impl_->viewportLockSink_ = std::move(sink); }

MmsUiPointerApiV1 UiCatalog::PointerApi(UiClient& client) {
    MmsUiPointerApiV1 api{Header<MmsUiPointerApiV1>(), impl_->Context(client)};
    api.readState = [](void* raw, MmsUiPointerStateV1* out) -> MmsResult {
        auto* c = static_cast<Impl::ApiContext*>(raw);
        if (!c) return MMS_E_ARGUMENT;
        return Boundary([&]() -> MmsResult {
            if (const auto r = c->owner->CheckClient(*c->client, false)) return r;
            if (!Valid(out)) return MMS_E_ARGUMENT;
            if (!c->owner->pointerSource_) return MMS_E_UNSUPPORTED;
            MmsUiPointerStateV1 state{Header<MmsUiPointerStateV1>()};
            if (const auto r = c->owner->pointerSource_(state)) return r;
            if (!Valid(&state) || state.h.size != sizeof(state)) return MMS_E_FAILED;
            *out = state;
            return MMS_OK;
        });
    };
    api.acquireViewportLock = [](void* raw, MmsHandle* outLock) -> MmsResult {
        auto* c = static_cast<Impl::ApiContext*>(raw);
        if (!c || !outLock) return MMS_E_ARGUMENT;
        *outLock = 0;
        return Boundary([&]() -> MmsResult {
            if (const auto r = c->owner->CheckClient(*c->client, false)) return r;
            if (!c->owner->viewportLockSink_) return MMS_E_UNSUPPORTED;
            const MmsHandle handle = c->owner->nextViewportLock_++;
            if (!handle) return MMS_E_NOT_READY;
            c->owner->viewportLocks_.emplace(handle, c->client);
            c->owner->viewportLockSink_(true);
            *outLock = handle;
            return MMS_OK;
        });
    };
    api.releaseViewportLock = [](void* raw, MmsHandle lock) -> MmsResult {
        auto* c = static_cast<Impl::ApiContext*>(raw);
        if (!c || !lock) return MMS_E_ARGUMENT;
        return Boundary([&]() -> MmsResult {
            auto it = c->owner->viewportLocks_.find(lock);
            if (it == c->owner->viewportLocks_.end() || it->second != c->client) return MMS_E_STALE;
            c->owner->viewportLocks_.erase(it);
            if (c->owner->viewportLockSink_) c->owner->viewportLockSink_(false);
            return MMS_OK;
        });
    };
    return api;
}

void UiCatalog::SetCurveSource(HostCurveSource source) { impl_->curveSource_ = std::move(source); }
void UiCatalog::SetCurveRateSource(HostCurveRateSource source) { impl_->curveRateSource_ = std::move(source); }

MmsResult UiCatalog::ReadCurveRateState(UiClient& client, MmsUiCurveRateStateV1* out) const {
    if (const auto r = impl_->CheckClient(client, false)) return r;
    if (!Valid(out)) return MMS_E_ARGUMENT;
    if (!impl_->curveRateSource_) return MMS_E_UNSUPPORTED;
    MmsUiCurveRateStateV1 state{Header<MmsUiCurveRateStateV1>()};
    if (const auto r = impl_->curveRateSource_(state)) return r;
    if (!Valid(&state) || state.h.size != sizeof(state) || state.reserved ||
        (state.flags & ~(MMS_UI_RATE_UNIFORM | MMS_UI_RATE_HAS_COPY)) ||
        state.dragHandle > MMS_UI_CURVE_SECOND) return MMS_E_FAILED;
    *out = state;
    return MMS_OK;
}

MmsResult UiCatalog::ReadCurve(UiClient& client, const MmsUiTargetRefV1* target, uint64_t revision,
                               MmsUiGeometrySnapshotV1& geometry, HostCurveClip& clip,
                               bool& enabled, interpolation_ui::Mapping& plot) const {
    if (auto r = impl_->CheckClient(client, false)) return r;
    if (!Valid(target) || !target->element || !target->instanceGeneration ||
        !target->projectEpoch || !revision) return MMS_E_ARGUMENT;
    const auto it = impl_->publication_.find(target->element);
    if (it == impl_->publication_.end())
        return impl_->FindElement(target->element) ? MMS_E_UNSUPPORTED : MMS_E_STALE;
    const auto& p = it->second;
    if (!p.curve || !impl_->curveSource_) return MMS_E_UNSUPPORTED;
    if (auto r = PaintGeometry(*target, revision, geometry)) return r;
    enabled = p.pointerInput && (p.state & MMS_UI_CATALOG_STATE_ENABLED);
    clip = *p.curve;
    return impl_->curveSource_(plot);
}

void UiCatalog::InvalidateEditorGeometry() noexcept {
    if (GetCurrentThreadId() != impl_->registry_.thread_) return;
    impl_->editorGeometryPending_ = true;
    impl_->registry_.Paint().Validate();
}

MmsResult UiCatalog::ReservePresentationHandle(MmsHandle& handle) noexcept {
    return GetCurrentThreadId() == impl_->registry_.thread_ ? impl_->ReserveSharedHandle(handle) : MMS_E_THREAD;
}

MmsResult UiCatalog::InputGeometry(const MmsUiTargetRefV1& target, std::uint64_t revision,
                                   MmsUiGeometrySnapshotV1& out) const {
    return PresentationGeometry(target, revision, out, false);
}

MmsResult UiCatalog::PanelInputGeometry(UiClient& client, const MmsUiTargetRefV1& target, std::uint64_t revision,
                                        MmsUiGeometrySnapshotV1& out, PanelInputTarget& cached) const {
    if (auto r = impl_->CheckClient(client, false)) return r;
    if (!Valid(&target) || !target.element || !target.instanceGeneration || !target.projectEpoch || !revision)
        return MMS_E_ARGUMENT;
    auto& registry = impl_->registry_;
    const auto& elements = registry.elements;
    const bool bind = cached.id.empty();
    // Only the initial registration needs a handle search. Never retain a
    // registry iterator across descriptor changes or layout publications.
    const auto found = bind ? std::find_if(elements.begin(), elements.end(),
        [&](const auto& entry) { return entry.second.handle == target.element; }) : elements.find(cached.id);
    if (found == elements.end() || found->second.handle != target.element) return MMS_E_STALE;
    const auto& record = found->second;
    if (record.nativeObserved || record.desc.kind != MMS_UI_PANEL ||
        !SameText(record.desc.parentId, "mms.workspace.tabs.extensions") ||
        !SameText(record.desc.ownerPlugin, client.id)) return MMS_E_UNSUPPORTED;
    UiRegistry::SurfacePresentation view;
    if (!registry.ExistingSurface(found->first, view)) return bind ? MMS_E_NOT_READY : MMS_E_STALE;
    // A matching plugin ID alone is insufficient after client retirement.
    if (view.owner != &client) return MMS_E_UNSUPPORTED;
    if (!bind && (cached.root != view.window || cached.instance != view.instance)) return MMS_E_STALE;
    if (!registry.GeometryReady() || !view.visible) return MMS_E_NOT_READY;

    MmsUiGeometrySnapshotV1 current{};
    HWND host = nullptr;
    if (auto r = registry.Refresh().PanelGeometry(target, client, view.window, view.instance, current, host)) return r;
    if (current.geometryRevision != revision || (!bind && host != cached.host)) return MMS_E_STALE;

    // Check the live client rectangle after dropping the refresh lock. An
    // ancestor can scroll without changing the panel's own parent-relative rect.
    if (GetWindowThreadProcessId(host, nullptr) != registry.thread_ || !IsChild(host, view.window)) return MMS_E_STALE;
    const auto style = GetWindowLongPtrW(view.window, GWL_STYLE);
    if (!(style & WS_CHILD)) return MMS_E_STALE;
    if (!(style & WS_VISIBLE) || !IsWindowEnabled(view.window)) return MMS_E_NOT_READY;
    RECT rect{};
    POINT origin{};
    if (!GetClientRect(view.window, &rect)) return MMS_E_STALE;
    SetLastError(ERROR_SUCCESS);
    if (!MapWindowPoints(view.window, host, &origin, 1) && GetLastError() != ERROR_SUCCESS) return MMS_E_STALE;
    if (origin.x != current.originPx.x || origin.y != current.originPx.y ||
        (rect.right - rect.left) * 96.0f / current.targetDpi != current.widthDip ||
        (rect.bottom - rect.top) * 96.0f / current.targetDpi != current.heightDip) return MMS_E_STALE;
    using DpiFn = UINT(WINAPI*)(HWND);
    static const auto dpi = reinterpret_cast<DpiFn>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow"));
    if (dpi && (dpi(view.window) != current.targetDpi || dpi(host) != current.clientDpi)) return MMS_E_STALE;
    if (bind) cached = {found->first, view.window, host, view.instance};
    out = current;
    return MMS_OK;
}

MmsResult UiCatalog::PaintGeometry(const MmsUiTargetRefV1& target, std::uint64_t revision,
                                   MmsUiGeometrySnapshotV1& out, HostCurveClip* clip) const {
    return PresentationGeometry(target, revision, out, true, clip);
}

MmsResult UiCatalog::PresentationGeometry(const MmsUiTargetRefV1& target, std::uint64_t revision,
                                          MmsUiGeometrySnapshotV1& out, bool paint, HostCurveClip* clip) const {
    if (GetCurrentThreadId() != impl_->registry_.thread_) return MMS_E_THREAD;
    const auto found = impl_->publication_.find(target.element);
    if (found == impl_->publication_.end())
        return impl_->FindElement(target.element) ? MMS_E_UNSUPPORTED : MMS_E_STALE;
    const auto& native = found->second;
    if (!(paint ? native.paintLayer : native.pointerInput)) return MMS_E_UNSUPPORTED;
    const auto record = impl_->registry_.elements.find(native.id);
    if (record == impl_->registry_.elements.end() || !record->second.nativeObserved) return MMS_E_STALE;
    MmsUiGeometrySnapshotV1 current{};
    if (auto r = impl_->Geometry(record->second, current, &target)) return r;
    if (current.geometryRevision != revision) return MMS_E_STALE;
    if (!paint && !(native.state & MMS_UI_CATALOG_STATE_ENABLED)) return MMS_E_NOT_READY;
    if (!paint && native.curve) {
        if (!impl_->curveSource_) return MMS_E_UNSUPPORTED;
        interpolation_ui::Mapping plot;
        if (auto r = Boundary([&] { return impl_->curveSource_(plot); })) return r;
        if (!plot.revision || plot.step || plot.preview) return MMS_E_NOT_READY;
    }
    if (clip) {
        if (native.curve) *clip = *native.curve;
        else if (native.timeline && (native.timeline->part == MMS_UI_TIMELINE_GRID ||
                 native.timeline->part == MMS_UI_TIMELINE_RULER ||
                 native.timeline->part == MMS_UI_TIMELINE_TRACKS))
            *clip = HostCurveClip{native.timeline->rightPx, native.timeline->bottomPx};
        else return MMS_E_UNSUPPORTED;
    }
    out = current;
    return MMS_OK;
}

MmsResult UiCatalog::Publish(const HostUiCatalogPublication& publication) noexcept {
    return Boundary([&] { return impl_->Publish(publication); });
}

void UiCatalog::RetireInstance(std::uint64_t instance) noexcept {
    impl_->RetireInstance(instance);
    impl_->registry_.Paint().Validate();
}

void UiCatalog::Suspend() noexcept {
    impl_->Suspend();
    impl_->registry_.Paint().Validate();
}

bool UiCatalog::HasLeases(const UiClient& client) const noexcept {
    return impl_->HasLeases(client);
}

} // namespace mikumikustudio::plugins
