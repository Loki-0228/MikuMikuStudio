// MAINTENANCE: independent catalog backend contract. Link the production
// UiRegistry/UiCatalog/UiRefresh objects; do not include their .cpp files here.
// These tests never enumerate another process, invoke a menu, synthesize global
// input, run a scene, or inspect screen pixels. Owned windows remain invisible. The
// capture fixture has WS_VISIBLE but zero alpha and never takes focus.
#include "../src/plugins/ui_registry.hpp"
#include "../src/plugins/ui_catalog.hpp"
#include "../src/plugins/ui_timeline_draft.hpp"
#include "../src/plugins/native_ui.hpp"
#include "../src/window/curve_coordinates.hpp"
#include <mms/ui_curve.h>
#include <mms/ui_curve_edit.h>
#include <mms/ui_paint.h>
#include <mms/ui_workspace.h>
#include <mms/ui_timeline_edit.h>
#include <mms/selection.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <new>
#include <thread>

namespace {
thread_local long allocationCountdown = -1;
thread_local unsigned allocationFaults = 0;
}
void* operator new(std::size_t size) {
    if (allocationCountdown >= 0 && allocationCountdown-- == 0) {
        allocationCountdown = -1; ++allocationFaults; throw std::bad_alloc();
    }
    if (auto* memory = std::malloc(size ? size : 1)) return memory;
    throw std::bad_alloc();
}
void* operator new[](std::size_t size) { return ::operator new(size); }
void operator delete(void* memory) noexcept { std::free(memory); }
void operator delete[](void* memory) noexcept { std::free(memory); }
void operator delete(void* memory, std::size_t) noexcept { std::free(memory); }
void operator delete[](void* memory, std::size_t) noexcept { std::free(memory); }

using namespace mikumikustudio::plugins;
namespace {
unsigned checks = 0, cases = 0;
constexpr uint32_t kAllScopes = MMS_UI_CATALOG_REGISTRY | MMS_UI_CATALOG_MAIN_MENU | MMS_UI_CATALOG_MAIN_CONTROLS;
constexpr uint32_t kAllKnown = MMS_UI_CATALOG_LABEL | MMS_UI_CATALOG_ENABLED | MMS_UI_CATALOG_VISIBLE |
    MMS_UI_CATALOG_CHECKED | MMS_UI_CATALOG_BOUNDS | MMS_UI_CATALOG_PRESENTATION;
constexpr const char* kAnchors[] = {"mms.menu.plugins", "mms.toolbar.main.extensions", "mms.workspace.tabs.extensions",
    "mms.properties.main.extensions", "mms.sidebar.left.extensions", "mms.sidebar.right.extensions"};
void Check(bool value, const char* message) {
    ++checks;
    if (!value) { std::fprintf(stderr, "FAIL UI catalog after %u checks: %s\n", checks, message); std::fflush(stderr); std::exit(1); }
}
MmsString S(const char* value) { return {value, std::strlen(value)}; }
std::string Str(MmsString value) {
    Check(!value.bytes || value.data, "nonempty leased strings have storage");
    return {value.bytes ? value.data : "", std::size_t(value.bytes)};
}
template<class T> T OutputMarker() {
    T value; std::memset(&value, 0xa5, sizeof(value)); value.h = Header<T>(); return value;
}
MmsUiCatalogSnapshotV1 SnapshotMarker() {
    auto value = OutputMarker<MmsUiCatalogSnapshotV1>(); value.reserved = 0; return value;
}
MmsUiCatalogEntryV1 EntryMarker() {
    auto value = OutputMarker<MmsUiCatalogEntryV1>(); value.reserved = 0; return value;
}
template<class T> bool SameBytes(const T& a, const T& b) { return std::memcmp(&a, &b, sizeof(T)) == 0; }
bool SameRef(const MmsUiTargetRefV1& a, const MmsUiTargetRefV1& b) {
    return SameBytes(a.h, b.h) && a.element == b.element && a.instanceGeneration == b.instanceGeneration && a.projectEpoch == b.projectEpoch;
}
template<class T> const T& Record(const MmsSpan& span, uint64_t index) {
    Check(span.recordVersion == 1 && span.stride == sizeof(T) && index < span.count && span.data,
        "leased spans preserve the public record version, stride and extent");
    const auto* bytes = static_cast<const unsigned char*>(span.data) + index * span.stride;
    Check(reinterpret_cast<std::uintptr_t>(bytes) % alignof(T) == 0, "leased record storage has natural ABI alignment");
    const auto& record = *reinterpret_cast<const T*>(bytes);
    Check(record.h.size == sizeof(T) && record.h.major == 1 && record.h.minor == 0, "each leased record carries its own 1.0 header");
    return record;
}
const MmsUiCatalogEntryV1* Find(const MmsUiCatalogSnapshotV1& snapshot, const std::string& id) {
    const MmsUiCatalogEntryV1* result = nullptr;
    for (uint64_t i = 0; i < snapshot.elements.count; ++i) {
        const auto& entry = Record<MmsUiCatalogEntryV1>(snapshot.elements, i);
        if (Str(entry.id) == id) { Check(!result, "one element identity occurs only once per catalog"); result = &entry; }
    }
    return result;
}
const MmsUiCatalogRegistrationV1* Registration(const MmsUiCatalogSnapshotV1& snapshot, MmsHandle handle) {
    for (uint64_t i = 0; i < snapshot.registrations.count; ++i) {
        const auto& value = Record<MmsUiCatalogRegistrationV1>(snapshot.registrations, i);
        if (value.handle == handle) return &value;
    }
    return nullptr;
}
// Immutable-memory oracle independent of the publisher's implementation. It
// reads every public scalar and every byte of all six strings after retirement.
uint64_t Digest(const MmsUiCatalogSnapshotV1& snapshot) {
    uint64_t hash = 1469598103934665603ull;
    const auto bytes = [&](const void* data, std::size_t count) {
        const auto* p = static_cast<const unsigned char*>(data);
        for (std::size_t i = 0; i < count; ++i) { hash ^= p[i]; hash *= 1099511628211ull; }
    };
    const auto text = [&](MmsString value) { bytes(&value.bytes, sizeof(value.bytes)); if (value.bytes) bytes(value.data, std::size_t(value.bytes)); };
    const auto scalar = [&](auto value) { bytes(&value, sizeof(value)); };
    scalar(snapshot.revision); scalar(snapshot.registryRevision); scalar(snapshot.projectEpoch);
    scalar(snapshot.requestedScopes); scalar(snapshot.availableScopes); scalar(snapshot.coverageFlags);
    scalar(snapshot.elements.count); scalar(snapshot.registrations.count);
    for (uint64_t i = 0; i < snapshot.elements.count; ++i) {
        const auto& e = *reinterpret_cast<const MmsUiCatalogEntryV1*>(static_cast<const unsigned char*>(snapshot.elements.data) + i * snapshot.elements.stride);
        scalar(e.element); text(e.id); text(e.ownerPlugin); text(e.parentId); text(e.label); text(e.commandId); text(e.propertyId);
        scalar(e.descriptionGeneration); scalar(e.target.element); scalar(e.target.instanceGeneration); scalar(e.target.projectEpoch);
        bytes(&e.bounds, sizeof(e.bounds)); scalar(e.kind); scalar(e.origin); scalar(e.scope); scalar(e.knownFields);
        scalar(e.state); scalar(e.role); scalar(e.ordinal); scalar(e.reserved);
    }
    for (uint64_t i = 0; i < snapshot.registrations.count; ++i) {
        const auto& r = *reinterpret_cast<const MmsUiCatalogRegistrationV1*>(static_cast<const unsigned char*>(snapshot.registrations.data) + i * snapshot.registrations.stride);
        scalar(r.handle); text(r.id); text(r.ownerPlugin); text(r.label); scalar(r.kind); scalar(r.flags);
    }
    return hash;
}

struct Fixture {
    unsigned changes = 0, stateReads = 0, propertyReads = 0, providerReads = 0, invokes = 0, layouts = 0, dataReads = 0;
    UiRegistry registry{[this] { ++changes; }};
    UiClient owner{&registry, "example.catalog"}, reader{&registry, "example.catalog.reader"},
        foreign{&registry, "example.catalog.foreign"}, sameNameReader{&registry, "example.catalog.reader"};
    UiRefreshQueue& refresh = registry.Refresh();
    RefreshClient refreshOwner{&refresh, owner.id, &owner};
    MmsUiApiV1 ui = registry.Api(owner);
    MmsUiCatalogApiV1 api = registry.Catalog().Api(reader);
    MmsUiRefreshApiV1 refreshApi = refresh.Api(refreshOwner);
    MmsHandle command = 0, property = 0, group = 0, button = 0, input = 0, menu = 0, stateProvider = 0;
    HWND window = nullptr, child = nullptr, inputWindow = nullptr;
    std::vector<RefreshPresentation> presentations;
    std::vector<MmsHandle> tickets;
    explicit Fixture(bool registrations = true) {
        if (!registrations) return;
        auto c = Command("example.catalog.command");
        Check(ui.registerCommand(ui.context, &c, &command) == MMS_OK && command, "register original command");
        MmsPropertyDescV1 p{}; p.info.h = Header<MmsPropertyDescV1>();
        p.info.id = S("example.catalog.property"); p.info.ownerPlugin = Text(owner.id); p.info.label = S("Original property");
        p.info.flags = MMS_PROPERTY_READ_ONLY; p.info.valueType = MMS_VALUE_NUMBER; p.context = this;
        p.read = [](void* context, MmsObjectRef, MmsValue* value, MmsHandle* lease) -> MmsResult {
            ++static_cast<Fixture*>(context)->propertyReads; *value = {}; value->type = MMS_VALUE_NUMBER; value->value.number = 123; *lease = 0; return MMS_OK;
        };
        p.releaseValue = [](void*, MmsHandle) {};
        Check(ui.registerProperty(ui.context, &p, &property) == MMS_OK && property, "register original scalar property without reading it");
        auto e = Element("example.catalog.group", "mms.toolbar.main.extensions", MMS_UI_GROUP);
        e.capabilities |= MMS_UI_CONTAINER; e.label = S("Original group");
        Check(ui.registerElement(ui.context, &e, &group) == MMS_OK && group, "register original group");
        e = Element("example.catalog.button", "example.catalog.group", MMS_UI_BUTTON); e.commandId = c.info.id; e.label = S("Original button");
        Check(ui.registerElement(ui.context, &e, &button) == MMS_OK && button, "register original command button");
        e = Element("example.catalog.input", "example.catalog.group", MMS_UI_INPUT); e.propertyId = p.info.id; e.label = S("Original input");
        Check(ui.registerElement(ui.context, &e, &input) == MMS_OK && input, "register original property input");
        e = Element("example.catalog.menu", "mms.menu.plugins", MMS_UI_MENU_ITEM); e.capabilities = MMS_UI_HIDE;
        e.commandId = c.info.id; e.label = S("Original plugin menu");
        Check(ui.registerElement(ui.context, &e, &menu) == MMS_OK && menu, "register original plugin menu item");
    }
    ~Fixture() {
        for (auto ticket : tickets) { refreshApi.cancel(refreshApi.context, ticket); refreshApi.release(refreshApi.context, ticket); }
        refresh.Retire(refreshOwner);
        if (window) DestroyWindow(window);
    }
    MmsCommandDescV1 Command(const char* id) {
        MmsCommandDescV1 c{}; c.info.h = Header<MmsCommandDescV1>(); c.info.id = S(id); c.info.ownerPlugin = Text(owner.id);
        c.info.label = S("Original command"); c.info.flags = MMS_COMMAND_INVOKE_ONLY; c.context = this;
        c.getState = [](void* context, MmsObjectRef, MmsCommandStateV1* out) -> MmsResult {
            ++static_cast<Fixture*>(context)->stateReads; *out = {Header<MmsCommandStateV1>(), 0, 1, 0, 0, {}}; return MMS_OK;
        };
        c.invoke = [](void* context, MmsObjectRef, MmsSpan, MmsHandle) -> MmsResult { ++static_cast<Fixture*>(context)->invokes; return MMS_OK; };
        return c;
    }
    MmsUiElementV1 Element(const char* id, const char* parent, uint32_t kind) {
        MmsUiElementV1 e{}; e.h = Header<MmsUiElementV1>(); e.id = S(id); e.ownerPlugin = Text(owner.id);
        e.parentId = S(parent); e.kind = kind; e.capabilities = MMS_UI_HIDE | MMS_UI_MOVE | MMS_UI_LAYOUT; return e;
    }
    MmsUiCatalogSnapshotV1 Acquire(uint32_t scopes = kAllScopes) {
        MmsUiCatalogSnapshotV1 out{}; out.h = Header<MmsUiCatalogSnapshotV1>();
        Check(api.acquireSnapshot(api.context, scopes, &out) == MMS_OK && out.handle, "acquire complete original catalog lease");
        Check(out.h.size == sizeof(out) && out.h.major == 1 && out.h.minor == 0 && !out.reserved && out.requestedScopes == scopes,
            "snapshot returns normalized 1.0 header and the exact requested scopes");
        return out;
    }
    void Release(const MmsUiCatalogSnapshotV1& snapshot) { Check(api.releaseSnapshot(api.context, snapshot.handle) == MMS_OK, "release exact catalog snapshot owner"); }
    MmsUiSnapshotV1 Legacy() {
        MmsUiSnapshotV1 out{}; out.h = Header<MmsUiSnapshotV1>(); Check(ui.acquireSnapshot(ui.context, 0, &out) == MMS_OK, "acquire original V1 UI snapshot"); return out;
    }
    void NoCallbacks() const {
        Check(!stateReads && !propertyReads && !providerReads && !invokes && !layouts && !dataReads,
            "catalog publication/query never evaluates state/property/providers, refresh layout/data, or executes a command");
    }
    void Materialize() {
        window = CreateWindowExW(WS_EX_NOACTIVATE, L"STATIC", L"Owned catalog contract", WS_POPUP | WS_CLIPCHILDREN,
            0, 0, 400, 220, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        Check(window != nullptr, "create hidden process-owned refresh parent");
        child = CreateWindowExW(0, L"STATIC", L"Window text is not catalog metadata", WS_CHILD, 20, 30, 100, 25,
            window, nullptr, GetModuleHandleW(nullptr), nullptr);
        inputWindow = CreateWindowExW(0, L"STATIC", L"No implicit property read", WS_CHILD, 140, 30, 100, 25,
            window, nullptr, GetModuleHandleW(nullptr), nullptr);
        Check(child && inputWindow, "create hidden process-owned targets for every actual subtree member");
        RefreshPresentation g{group, owner.id, 400, window, 96, 0, 0, 300, 100, true}; g.container = true;
        RefreshPresentation b{button, owner.id, 401, child, 96, 20, 30, 100, 25, true}; b.stateRefresh = true; b.kind = MMS_UI_BUTTON;
        RefreshPresentation p{input, owner.id, 402, inputWindow, 96, 140, 30, 100, 25, true}; p.kind = MMS_UI_INPUT;
        presentations = {g, b, p}; refresh.SyncTargets(presentations);
        refresh.SetLayout([this](MmsHandle) -> MmsResult { ++layouts; return MMS_OK; });
        refresh.SetPropertyData([this](MmsHandle, const std::function<MmsResult()>&, uint64_t&) -> MmsResult { ++dataReads; return MMS_E_FAILED; });
        refresh.SetStateContent([](MmsHandle, const std::shared_ptr<const ButtonStateContent>&, bool) -> MmsResult { return MMS_OK; });
        auto state = registry.StateContentApi(owner); MmsUiStateContentDescV1 provider{}; provider.h = Header<MmsUiStateContentDescV1>();
        provider.target = Target(button).target; provider.context = this; provider.fields = MMS_UI_STATE_LABEL;
        provider.prepare = [](void* context, const MmsUiTargetRefV1*, MmsHandle) -> MmsResult { ++static_cast<Fixture*>(context)->providerReads; return MMS_E_FAILED; };
        Check(state.registerProvider(state.context, &provider, &stateProvider) == MMS_OK, "install a real callback provider which catalog reads must never call");
    }
    MmsUiRefreshTargetV1 Target(MmsHandle element) {
        MmsUiRefreshTargetV1 value{}; value.h = Header<MmsUiRefreshTargetV1>();
        Check(refreshApi.getTarget(refreshApi.context, element, &value) == MMS_OK, "obtain original refresh target identity"); return value;
    }
    MmsHandle Subtree() {
        MmsUiRefreshRequestV1 request{}; request.h = Header<MmsUiRefreshRequestV1>(); request.target = Target(group).target;
        request.kinds = MMS_UI_REFRESH_REPAINT; request.scope = MMS_UI_REFRESH_SUBTREE;
        MmsHandle handle = 0; Check(refreshApi.request(refreshApi.context, &request, &handle) == MMS_OK && handle, "accept unrelated real SUBTREE work before catalog publication");
        tickets.push_back(handle); return handle;
    }
    MmsUiRefreshStateV1 Ticket(MmsHandle handle) {
        MmsUiRefreshStateV1 state{}; state.h = Header<MmsUiRefreshStateV1>();
        Check(refreshApi.query(refreshApi.context, handle, &state) == MMS_OK, "query previously accepted original refresh ticket"); return state;
    }
};

HostUiCatalogEntry Native(const char* id, uint64_t instance, uint32_t scope = MMS_UI_CATALOG_MAIN_CONTROLS) {
    HostUiCatalogEntry e; e.id = id; e.label = "Published native metadata"; e.instance = instance;
    e.kind = MMS_UI_BUTTON; e.role = MMS_UI_CATALOG_ROLE_BUTTON; e.scope = scope;
    e.knownFields = kAllKnown; e.state = MMS_UI_CATALOG_STATE_VISIBLE | MMS_UI_CATALOG_STATE_CHECKED;
    e.bounds = {11.5f, 22.25f, 103.75f, 24.5f}; e.ordinal = 17; return e;
}
HostUiCatalogPublication Publication() {
    HostUiCatalogPublication p; p.availableScopes = kAllScopes;
    p.coverageFlags = MMS_UI_CATALOG_REGISTRY_COMPLETE | MMS_UI_CATALOG_MATERIALIZED_MENU |
        MMS_UI_CATALOG_DECLARED_CONTROLS | MMS_UI_CATALOG_INCOMPLETE_NATIVE;
    p.entries.push_back(Native("mms.catalog.control", 701));
    auto menu = Native("mms.catalog.menu", 702, MMS_UI_CATALOG_MAIN_MENU); menu.kind = MMS_UI_MENU; menu.role = MMS_UI_CATALOG_ROLE_MENU;
    menu.bounds = {}; menu.knownFields &= ~MMS_UI_CATALOG_BOUNDS; menu.ordinal = 3; p.entries.push_back(menu);
    auto row = menu; row.id = "mms.catalog.menu.item"; row.parentId = menu.id; row.kind = MMS_UI_MENU_ITEM;
    row.role = MMS_UI_CATALOG_ROLE_MENU_ITEM; row.ordinal = 4; p.entries.push_back(row); return p;
}

struct GeometryChecks {
    MmsUiGeometryApiV1 api;
    explicit GeometryChecks(Fixture& f) : api(f.registry.Catalog().GeometryApi(f.reader)) {
        const auto header = Header<MmsUiGeometryApiV1>();
        Check(SameBytes(api.h, header) && api.context && api.resolve && api.acquire && api.mapPoints && api.releaseSnapshot,
            "complete geometry 1.0 service");
    }
    MmsUiTargetRefV1 Resolve(const char* id) const {
        auto target = OutputMarker<MmsUiTargetRefV1>();
        Check(api.resolve(api.context, S(id), &target) == MMS_OK && target.element && target.instanceGeneration && target.projectEpoch,
            "geometry resolves a materialized stable ID");
        return target;
    }
    MmsUiGeometrySnapshotV1 Acquire(const MmsUiTargetRefV1& target, uint64_t revision = 0) const {
        auto view = OutputMarker<MmsUiGeometrySnapshotV1>();
        Check(api.acquire(api.context, &target, revision, &view) == MMS_OK && view.handle && view.geometryRevision &&
            SameRef(view.target, target), "geometry lease preserves presentation identity and supplies a nonzero revision");
        return view;
    }
    void Reject(const MmsUiTargetRefV1& target, MmsResult expected, uint64_t revision = 0) const {
        auto out = OutputMarker<MmsUiGeometrySnapshotV1>(); const auto before = out;
        Check(api.acquire(api.context, &target, revision, &out) == expected && SameBytes(out, before),
            "failed geometry acquisition preserves every output byte");
    }
    void Stale(const MmsUiGeometrySnapshotV1& view) const {
        MmsUiGeometryPointV1 point{5, -3}; const auto before = point;
        Check(api.mapPoints(api.context, view.handle, MMS_UI_GEOMETRY_LOCAL_DIP, MMS_UI_GEOMETRY_CLIENT_PX,
            &point, 1, &point) == MMS_E_STALE && SameBytes(point, before), "stale geometry cannot map points");
    }
    void Release(const MmsUiGeometrySnapshotV1& view) const {
        Check(api.releaseSnapshot(api.context, view.handle) == MMS_OK, "owner releases its geometry lease");
    }
};

void NativeGeometryMapping() {
    Fixture f;
    GeometryChecks geometry(f);
    auto publication = Publication();
    publication.coordinateDpi = 120;
    publication.entries[0].bounds = {-8, 24, 160, 80};
    auto unbound = Native("mms.catalog.floating.local", 744);
    unbound.localSpaceOnly = true;
    publication.entries.push_back(unbound);
    const auto publish = [&] { Check(f.registry.Catalog().Publish(publication) == MMS_OK, "publish native geometry"); };
    publish();
    const auto& api = geometry.api;
    auto missing = OutputMarker<MmsUiTargetRefV1>(); const auto untouched = missing;
    Check(api.resolve(api.context, S("mms.catalog.missing"), &missing) == MMS_E_NOT_FOUND && SameBytes(missing, untouched),
        "unknown component cannot resolve to a nearby control");
    const auto target = geometry.Resolve("mms.catalog.control");
    const auto snapshot = f.Acquire();
    const auto* control = Find(snapshot, "mms.catalog.control");
    const auto* menu = Find(snapshot, "mms.catalog.menu");
    const auto* local = Find(snapshot, "mms.catalog.floating.local");
    Check(control && menu && local && SameRef(control->target, target), "native geometry uses the exact catalog identity");
    geometry.Reject(menu->target, MMS_E_UNSUPPORTED);
    geometry.Reject(local->target, MMS_E_UNSUPPORTED);
    f.Release(snapshot);
    const auto view = geometry.Acquire(target);
    Check(view.clientDpi == 120 && view.targetDpi == 120 && view.originPx.x == -10 && view.originPx.y == 30 &&
        view.widthDip == 160 && view.heightDip == 80, "native bounds retain negative origin and local DIP size");
    const MmsUiGeometryPointV1 points[]{{0, 0}, {-8, 4}, {160, 80}};
    MmsUiGeometryPointV1 mapped[3]{};
    Check(api.mapPoints(api.context, view.handle, MMS_UI_GEOMETRY_LOCAL_DIP, MMS_UI_GEOMETRY_CLIENT_PX,
        points, 3, mapped) == MMS_OK && mapped[0].x == -10 && mapped[0].y == 30 && mapped[1].x == -20 &&
        mapped[1].y == 35 && mapped[2].x == 190 && mapped[2].y == 130,
        "negative and out-of-bounds capture points map without clipping");
    Check(api.mapPoints(api.context, view.handle, MMS_UI_GEOMETRY_CLIENT_PX, MMS_UI_GEOMETRY_LOCAL_DIP,
        mapped, 3, mapped) == MMS_OK && SameBytes(mapped, points), "in-place inverse mapping restores local coordinates");

    publication.entries[0].label = "New display text";
    publish();
    const auto relabeled = geometry.Acquire(target, view.geometryRevision);
    Check(relabeled.geometryRevision == view.geometryRevision, "a label-only update leaves geometry current");
    geometry.Release(relabeled);
    publication.entries[0].bounds.x += 4;
    publish();
    geometry.Stale(view);
    geometry.Reject(target, MMS_E_STALE, view.geometryRevision);
    publication.entries[0].bounds.x -= 4;
    publish();
    const auto restored = geometry.Acquire(target);
    Check(SameRef(target, geometry.Resolve("mms.catalog.control")) && restored.geometryRevision != view.geometryRevision &&
        restored.originPx.x == view.originPx.x, "moving back to the original bounds cannot revive an earlier revision");
    geometry.Stale(view);
    geometry.Release(view);
    publication.coordinateDpi = 192;
    publish();
    geometry.Stale(restored);
    geometry.Release(restored);
    const auto scaled = geometry.Acquire(target);
    Check(scaled.originPx.x == -16 && scaled.originPx.y == 48 && scaled.clientDpi == 192 && scaled.targetDpi == 192,
        "a DPI-only publication remaps the same logical rectangle");
    publication.entries[0].state &= ~MMS_UI_CATALOG_STATE_VISIBLE;
    publish();
    Check(SameRef(target, geometry.Resolve("mms.catalog.control")), "hidden native target keeps its stable identity");
    geometry.Reject(target, MMS_E_NOT_READY);
    geometry.Stale(scaled);
    geometry.Release(scaled);
    publication.entries[0].state |= MMS_UI_CATALOG_STATE_VISIBLE;
    publication.entries[0].bounds.width = 0;
    publish();
    geometry.Reject(target, MMS_E_NOT_READY);
    publication.entries[0].bounds.width = 160;
    publish();
    const auto current = geometry.Acquire(target);
    f.registry.Catalog().RetireInstance(target.instanceGeneration);
    geometry.Stale(current);
    geometry.Reject(target, MMS_E_STALE);
    geometry.Release(current);
    f.NoCallbacks();
}

void RegisteredGeometryReflow() {
    Fixture f; f.Materialize();
    GeometryChecks geometry(f);
    const auto& api = geometry.api;
    auto& button = f.presentations[1];
    button.coordinateWindow = f.window;
    button.coordinateDpi = 120;
    button.dpi = 144;
    button.x = -8; button.y = 24;
    button.pixelOrigin = true; button.pixelX = -10; button.pixelY = 30;
    f.refresh.SyncTargets(f.presentations);
    const auto live = f.Target(f.button);
    const auto target = geometry.Resolve("example.catalog.button");
    Check(SameRef(target, live.target), "foreign read-only geometry reuses the registration's own refresh identity");
    const auto view = geometry.Acquire(target, live.geometryRevision);
    Check(view.geometryRevision == live.geometryRevision && view.clientDpi == 120 && view.targetDpi == 144 &&
        view.originPx.x == -10 && view.originPx.y == 30 && view.widthDip == 100 && view.heightDip == 25,
        "registered client and target DPIs come from one refresh publication");
    MmsUiGeometryPointV1 point{10, -5};
    Check(api.mapPoints(api.context, view.handle, MMS_UI_GEOMETRY_LOCAL_DIP, MMS_UI_GEOMETRY_CLIENT_DIP,
        &point, 1, &point) == MMS_OK && point.x == 4 && point.y == 18, "local to client DIP uses both DPI scales");
    Check(api.mapPoints(api.context, view.handle, MMS_UI_GEOMETRY_CLIENT_DIP, MMS_UI_GEOMETRY_CLIENT_PX,
        &point, 1, &point) == MMS_OK && point.x == 5 && point.y == 22.5, "client DIP to pixel uses client scale");
    Check(api.mapPoints(api.context, view.handle, MMS_UI_GEOMETRY_CLIENT_PX, MMS_UI_GEOMETRY_LOCAL_DIP,
        &point, 1, &point) == MMS_OK && point.x == 10 && point.y == -5, "client pixels invert to local DIP");

    button.x = 8; button.pixelX = 10;
    f.refresh.SyncTargets(f.presentations);
    const auto moved = f.Target(f.button);
    Check(SameRef(target, moved.target) && moved.geometryRevision != view.geometryRevision, "reflow keeps identity and advances geometry");
    geometry.Stale(view);
    geometry.Reject(target, MMS_E_STALE, view.geometryRevision);
    geometry.Release(view);
    const auto updated = geometry.Acquire(target, moved.geometryRevision);
    Check(updated.originPx.x == 10 && updated.geometryRevision == moved.geometryRevision, "cache-only reflow publishes exact refresh revision");
    f.refresh.SuspendTargets();
    geometry.Reject(target, MMS_E_NOT_READY);
    geometry.Stale(updated);
    f.refresh.SyncTargets(f.presentations);
    geometry.Stale(updated);
    geometry.Release(updated);
    ++button.instance;
    f.refresh.SyncTargets(f.presentations);
    geometry.Reject(target, MMS_E_STALE);
    const auto rebuilt = geometry.Resolve("example.catalog.button");
    Check(target.element == rebuilt.element && target.instanceGeneration != rebuilt.instanceGeneration,
        "rebuilding the registered control changes its presentation token");
    const auto held = geometry.Acquire(rebuilt);
    f.refresh.AdvanceProjectEpoch();
    geometry.Reject(rebuilt, MMS_E_STALE);
    geometry.Stale(held);
    geometry.Release(held);
    Check(geometry.Resolve("example.catalog.button").projectEpoch != rebuilt.projectEpoch,
        "geometry resolves the new project epoch from refresh");
    f.NoCallbacks();
}

void GeometryBatchesAndLifecycle() {
    Fixture f;
    GeometryChecks geometry(f);
    const auto& api = geometry.api;
    auto publication = Publication();
    publication.coordinateDpi = 144;
    auto& native = publication.entries.front();
    native.pixelBounds = true;
    native.leftPx = -101; native.topPx = 37; native.rightPx = 203; native.bottomPx = 66;
    native.bounds = {-101 * 96.f / 144, 37 * 96.f / 144, 304 * 96.f / 144, 29 * 96.f / 144};
    Check(f.registry.Catalog().Publish(publication) == MMS_OK, "publish exact native pixel bounds");
    const auto target = geometry.Resolve("mms.catalog.control");
    const auto view = geometry.Acquire(target);
    Check(view.originPx.x == -101 && view.originPx.y == 37 && std::abs(view.widthDip - 304 / 1.5) < 1e-10 &&
        std::abs(view.heightDip - 29 / 1.5) < 1e-10, "exact native pixel bounds avoid a floating DIP round trip");
    Check(f.registry.HasLeases(f.reader) && !f.registry.HasLeases(f.sameNameReader), "geometry lease protects the precise client from unloading");
    auto invalidPublication = publication;
    invalidPublication.coordinateDpi = 0;
    Check(f.registry.Catalog().Publish(invalidPublication) == MMS_E_ARGUMENT, "reject invalid client DPI");
    invalidPublication = publication;
    invalidPublication.entries.front().rightPx = -102;
    Check(f.registry.Catalog().Publish(invalidPublication) == MMS_E_ARGUMENT, "reject reversed native pixel range");
    geometry.Release(geometry.Acquire(target, view.geometryRevision));
    auto wrongVersion = target;
    wrongVersion.h.minor = 1;
    geometry.Reject(wrongVersion, MMS_E_ARGUMENT);
    constexpr auto local = MMS_UI_GEOMETRY_LOCAL_DIP, pixels = MMS_UI_GEOMETRY_CLIENT_PX;
    using Point = MmsUiGeometryPointV1;
    Point points[]{{1, 2}, {3, 4}, {-2, 9}};
    const Point original[]{{1, 2}, {3, 4}, {-2, 9}};
    Point pixel{};
    allocationFaults = 0; allocationCountdown = 0;
    const auto mapped = api.mapPoints(api.context, view.handle, local, pixels, points, 1, &pixel);
    allocationCountdown = -1;
    Check(mapped == MMS_OK && !allocationFaults && pixel.x == -99.5 && pixel.y == 40,
        "one-point motion mapping requires no heap allocation or geometry rebuild");
    for (bool reverse : {false, true}) {
        Check(api.mapPoints(api.context, view.handle, local, pixels, points + reverse, 2, points + !reverse) == MMS_E_ARGUMENT &&
            SameBytes(points, original), "partially overlapping batches fail before the first write");
    }
    Check(api.mapPoints(api.context, view.handle, local, pixels, points, 0, points) == MMS_E_ARGUMENT &&
        api.mapPoints(api.context, view.handle, 0, pixels, points, 3, points) == MMS_E_ARGUMENT &&
        api.mapPoints(api.context, view.handle, local, UINT32_MAX, points, 3, points) == MMS_E_ARGUMENT &&
        api.mapPoints(api.context, view.handle, local, pixels, nullptr, 3, points) == MMS_E_ARGUMENT &&
        api.mapPoints(api.context, view.handle, local, pixels, points, 3, nullptr) == MMS_E_ARGUMENT &&
        SameBytes(points, original), "invalid coordinate spaces and missing buffers leave the batch unchanged");
    for (double bad : {std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity(),
                       (std::numeric_limits<double>::max)()}) {
        std::array<Point, 3> invalid{{{0, 1}, {2, 3}, {4, bad}}};
        const auto before = invalid;
        Check(api.mapPoints(api.context, view.handle, local, pixels, invalid.data(), 3, points) == MMS_E_ARGUMENT &&
            SameBytes(points, original) && api.mapPoints(api.context, view.handle, local, pixels,
            invalid.data(), 3, invalid.data()) == MMS_E_ARGUMENT && SameBytes(invalid, before),
            "nonfinite input or conversion overflow in the last point rejects the entire batch");
    }
    std::vector<Point> large(MMS_UI_GEOMETRY_MAX_POINTS + 1, Point{2, 4});
    const auto copy = large;
    Check(api.mapPoints(api.context, view.handle, local, pixels, large.data(), MMS_UI_GEOMETRY_MAX_POINTS + 1, large.data()) == MMS_E_ARGUMENT &&
        !std::memcmp(large.data(), copy.data(), copy.size() * sizeof(Point)), "oversize batch rejected atomically");
    large[MMS_UI_GEOMETRY_MAX_POINTS - 1].x = std::numeric_limits<double>::infinity();
    const auto invalidLarge = large;
    Check(api.mapPoints(api.context, view.handle, local, pixels, large.data(), MMS_UI_GEOMETRY_MAX_POINTS, large.data()) == MMS_E_ARGUMENT &&
        !std::memcmp(large.data(), invalidLarge.data(), large.size() * sizeof(Point)), "late nonfinite value preserves a large in-place batch");
    large = copy;
    Check(api.mapPoints(api.context, view.handle, local, pixels, large.data(), MMS_UI_GEOMETRY_MAX_POINTS, large.data()) == MMS_OK &&
        large.front().x == -98 && large[MMS_UI_GEOMETRY_MAX_POINTS - 1].y == 43 && SameBytes(large.back(), copy.back()),
        "exact limit accepted without clobbering the following point");

    for (auto* other : {&f.foreign, &f.sameNameReader}) {
        const auto foreign = f.registry.Catalog().GeometryApi(*other);
        Check(foreign.mapPoints(foreign.context, view.handle, local, pixels, points, 3, points) == MMS_E_ARGUMENT &&
            SameBytes(points, original) && foreign.releaseSnapshot(foreign.context, view.handle) == MMS_E_ARGUMENT,
            "another client cannot use or release the geometry lease, including a client with the same ID");
    }
    auto held = f.Acquire();
    Check(api.mapPoints(api.context, held.handle, local, pixels, points, 3, points) == MMS_E_NOT_FOUND &&
        api.releaseSnapshot(api.context, held.handle) == MMS_E_NOT_FOUND &&
        f.api.releaseSnapshot(f.api.context, view.handle) == MMS_E_NOT_FOUND, "catalog and geometry lease kinds cannot be interchanged");
    std::array<MmsUiGeometrySnapshotV1, 14> additional{};
    for (auto& lease : additional) lease = geometry.Acquire(target);
    geometry.Reject(target, MMS_E_MEMORY);
    for (const auto& lease : additional) geometry.Release(lease);
    f.Release(held);
    auto resolved = OutputMarker<MmsUiTargetRefV1>(); const auto originalTarget = resolved;
    auto acquired = OutputMarker<MmsUiGeometrySnapshotV1>(); const auto originalView = acquired;
    std::array<MmsResult, 4> results{};
    std::thread worker([&] {
        results[0] = api.resolve(api.context, S("mms.catalog.control"), &resolved);
        results[1] = api.acquire(api.context, &target, 0, &acquired);
        results[2] = api.mapPoints(api.context, view.handle, local, pixels, points, 3, points);
        results[3] = api.releaseSnapshot(api.context, view.handle);
    });
    worker.join();
    for (const auto result : results) Check(result == MMS_E_THREAD, "all geometry API entry points are UI-thread only");
    Check(SameBytes(resolved, originalTarget) && SameBytes(acquired, originalView) && SameBytes(points, original),
        "wrong-thread calls have no output effects");
    f.reader.stopping = true;
    Check(api.resolve(api.context, S("mms.catalog.control"), &resolved) == MMS_E_NOT_READY && SameBytes(resolved, originalTarget) &&
        api.mapPoints(api.context, view.handle, local, pixels, points, 3, points) == MMS_E_NOT_READY && SameBytes(points, original),
        "stopping client cannot resolve or map");
    geometry.Reject(target, MMS_E_NOT_READY);
    geometry.Release(view);
    Check(!f.registry.HasLeases(f.reader) && api.releaseSnapshot(api.context, view.handle) == MMS_E_NOT_FOUND,
        "release survives stop and a duplicate cannot consume a different lease");
    f.NoCallbacks();
}

void InputRegionPermissions() {
    Fixture f;
    GeometryChecks geometry(f);
    auto p = Publication();
    auto& item = p.entries.front();
    item.state |= MMS_UI_CATALOG_STATE_ENABLED;
    const auto publish = [&] { Check(f.registry.Catalog().Publish(p) == MMS_OK, "input target metadata"); };
    publish();
    const auto target = geometry.Resolve("mms.catalog.control");
    const auto input = f.registry.Input().Api(f.reader);
    const auto other = f.registry.Input().Api(f.sameNameReader);
    Check(SameBytes(input.h, Header<MmsUiInputApiV1>()) && input.registerRegion && input.updateRegion &&
          input.unregisterRegion && input.capturePointer && input.releasePointer && input.requestFocus &&
          input.invalidatePanelMapping,
          "complete primary pointer 1.0 service");
    auto view = geometry.Acquire(target);
    MmsUiInputRegionV1 region{Header<MmsUiInputRegionV1>(), target, view.geometryRevision, 0, 0, 1, 1, nullptr,
        [](void*, const MmsUiPointerEventV1*, uint32_t*) -> MmsResult { return MMS_OK; }};
    const auto reject = [&](const MmsUiInputRegionV1& value, MmsResult expected) {
        MmsHandle output = 991;
        Check(input.registerRegion(input.context, &value, &output) == expected && output == 991,
              "input registration refusal leaves output untouched");
    };
    reject(region, MMS_E_UNSUPPORTED);
    item.pointerInput = true;
    publish();
    reject(region, MMS_E_STALE);
    geometry.Stale(view);
    geometry.Release(view);
    view = geometry.Acquire(target);
    region.geometryRevision = view.geometryRevision;
    geometry.Release(view);
    auto bad = region;
    bad.width = std::numeric_limits<double>::quiet_NaN();
    reject(bad, MMS_E_ARGUMENT);
    bad = region; bad.x = -1;
    reject(bad, MMS_E_ARGUMENT);
    bad = region; bad.height = item.bounds.height + 1;
    reject(bad, MMS_E_ARGUMENT);
    bad = region; bad.target.h.minor = 1;
    reject(bad, MMS_E_ARGUMENT);
    bad = region; bad.onPointer = nullptr;
    reject(bad, MMS_E_ARGUMENT);
    item.state &= ~MMS_UI_CATALOG_STATE_ENABLED;
    publish();
    reject(region, MMS_E_NOT_READY);
    item.state |= MMS_UI_CATALOG_STATE_ENABLED;
    publish();
    MmsHandle h = 0;
    Check(input.registerRegion(input.context, &region, &h) == MMS_OK && h, "register explicitly enabled target");
    Check(other.updateRegion(other.context, h, &region) == MMS_E_ARGUMENT &&
          other.unregisterRegion(other.context, h) == MMS_E_ARGUMENT &&
          other.capturePointer(other.context, h) == MMS_E_ARGUMENT &&
          other.releasePointer(other.context, h) == MMS_E_ARGUMENT &&
          other.requestFocus(other.context, h) == MMS_E_ARGUMENT, "same plugin ID cannot impersonate a region owner");
    Check(input.updateRegion(input.context, h, &region) == MMS_OK &&
          input.capturePointer(input.context, h) == MMS_E_NOT_READY &&
          input.requestFocus(input.context, h) == MMS_E_NOT_READY &&
          input.releasePointer(input.context, h) == MMS_E_NOT_READY, "only an actual DOWN can arm a gesture");
    std::array<MmsResult, 7> results{};
    MmsHandle returned = 0;
    std::thread worker([&] {
        results = {input.registerRegion(input.context, &region, &returned), input.updateRegion(input.context, h, &region),
                   input.unregisterRegion(input.context, h), input.capturePointer(input.context, h),
                   input.releasePointer(input.context, h), input.requestFocus(input.context, h),
                   input.invalidatePanelMapping(input.context, &region.target, region.geometryRevision)};
    });
    worker.join();
    for (auto r : results) Check(r == MMS_E_THREAD, "worker cannot change input registration or capture state");
    Check(!returned, "worker registration returned no handle");
    f.registry.Catalog().InvalidateEditorGeometry();
    geometry.Reject(target, MMS_E_NOT_READY);
    reject(region, MMS_E_NOT_READY);
    auto invalid = p;
    invalid.coordinateDpi = 0;
    Check(f.registry.Catalog().Publish(invalid) == MMS_E_ARGUMENT, "a failed publication cannot re-enable input");
    reject(region, MMS_E_NOT_READY);
    publish();
    reject(region, MMS_E_STALE);
    view = geometry.Acquire(target);
    region.geometryRevision = view.geometryRevision;
    geometry.Release(view);
    Check(input.updateRegion(input.context, h, &region) == MMS_OK, "resume only with a fresh published geometry");
    Check(f.registry.WithReadOnlyCallback([&] {return input.releasePointer(input.context, h);}) == MMS_E_BUSY,
          "a separate read callback cannot reenter input cancellation");
    for (unsigned n = 1; n < 64; ++n)
        Check(input.registerRegion(input.context, &region, &returned) == MMS_OK, "per-client region budget");
    reject(region, MMS_E_MEMORY);
    Check(input.unregisterRegion(input.context, h) == MMS_OK &&
          input.unregisterRegion(input.context, h) == MMS_E_NOT_FOUND, "unregister consumes only one handle");
    f.refresh.AdvanceProjectEpoch();
    reject(region, MMS_E_STALE);
    f.reader.stopping = true;
    reject(region, MMS_E_NOT_READY);
    f.registry.Input().Retire(f.reader);
    f.registry.Input().Retire(f.reader);
    Check(!f.registry.Input().Active() && !f.registry.Input().HasRegions() &&
          input.unregisterRegion(input.context, returned) == MMS_E_NOT_FOUND, "retirement revokes every region exactly once");
    f.NoCallbacks();
}

struct PaintFixture : Fixture {
    HostUiCatalogPublication publication = Publication();
    HostUiCatalogEntry& item = publication.entries.front();
    GeometryChecks geometry{*this};
    MmsUiPaintApiV1 paint = registry.Paint().Api(reader);

    PaintFixture() {
        Check(SameBytes(paint.h, Header<MmsUiPaintApiV1>()) && paint.context && paint.createLayer &&
              paint.submit && paint.destroyLayer && paint.preview, "complete paint 1.0 service");
        publication.coordinateDpi = 144;
        item.pixelBounds = true;
        item.leftPx = -12; item.topPx = 24; item.rightPx = 228; item.bottomPx = 144;
        item.bounds = {-8, 16, 160, 80};
        item.paintLayer = true;
    }
    MmsUiPaintListV1 Publish() {
        Check(registry.Catalog().Publish(publication) == MMS_OK, "publish precise native paint geometry");
        const auto view = geometry.Acquire(geometry.Resolve(item.id.c_str()));
        MmsUiPaintListV1 list{Header<MmsUiPaintListV1>(), view.target, view.geometryRevision};
        geometry.Release(view);
        return list;
    }
    MmsHandle Create(const MmsUiPaintListV1& list) const {
        MmsHandle layer = 0;
        Check(paint.createLayer(paint.context, &list.target, list.geometryRevision, &layer) == MMS_OK && layer,
              "create retained layer from a released geometry lease's identity");
        return layer;
    }
    void Reject(const MmsUiPaintListV1& list, MmsResult expected) const {
        MmsHandle layer = 991;
        Check(paint.createLayer(paint.context, &list.target, list.geometryRevision, &layer) == expected &&
              layer == 991, "paint refusal preserves the caller's output handle");
    }
};

void TimelineCells() {
    PaintFixture f;
    auto& catalog = f.registry.Catalog();
    const auto api = catalog.TimelineApi(f.reader);
    Check(SameBytes(api.h, Header<MmsUiTimelineApiV1>()) && api.context &&
        api.readView && api.hitTest && api.locate && api.bindPointer && api.applyScroll &&
        api.seekFrame && api.setEditMode && api.selectActiveModel, "complete timeline table");
    auto axes = std::make_shared<HostTimelinePart>();
    axes->part = MMS_UI_TIMELINE_GRID;
    axes->rightPx = 157;
    axes->bottomPx = 103;
    axes->columns = {-4, 15, 32};
    axes->rows = {43, 80};
    f.item.timeline = axes;
    f.item.pointerInput = true;
    f.item.state |= MMS_UI_CATALOG_STATE_ENABLED;
    auto id = f.Publish();
    MmsUiTimelineViewV1 view{Header<MmsUiTimelineViewV1>()};
    const auto read = [&] { return api.readView(api.context, &id.target, id.geometryRevision, &view); };
    const auto original = view;
    Check(read() == MMS_E_UNSUPPORTED && SameBytes(view, original), "no fabricated rows without a host source");
    int32_t first = -1;
    uint64_t version = 12;
    bool busy = false;
    catalog.SetTimelineSource([&](MmsUiTimelineViewV1& v, MmsUiTimelineCellV1* cell) {
        v.modelSlot = 9;
        v.firstFrame = first;
        v.scrollRevision = 21;
        v.rowsRevision = version;
        if (cell) {
            cell->kind = cell->row == 1 ? MMS_UI_TIMELINE_GROUP : MMS_TIMELINE_MORPH;
            cell->index = cell->row == 1 ? 260 : 998;
            cell->flags = cell->row == 1 ? MMS_UI_TIMELINE_COLLAPSED : 0;
            cell->ownerSlot = 9;
        }
        return busy ? MMS_E_BUSY : MMS_OK;
    });
    Check(read() == MMS_OK && view.columnCount == 4 && view.rowCount == 3 &&
        view.firstFrame == -1 && view.part == MMS_UI_TIMELINE_GRID, "signed and clipped synthetic timeline");
    const auto live = view;
    MmsUiTimelineCellV1 cell{Header<MmsUiTimelineCellV1>()};
    const auto hit = [&](double x, double y) {
        const MmsUiGeometryPointV1 point{x, y};
        return api.hitTest(api.context, &view, &point, &cell);
    };
    const auto locate = [&](int32_t frame, uint32_t row) {
        return api.locate(api.context, &view, frame, row, &cell);
    };
    const double x = 8 / 1.5, y = 19 / 1.5;
    Check(hit(std::nextafter(x, 0.), std::nextafter(y, 0.)) == MMS_OK &&
        cell.frame == -1 && cell.row == 0 && cell.index == 998 && cell.right == x && cell.bottom == y,
        "fractional DPI: half-open cell at a negative client origin");
    Check(hit(x, y) == MMS_OK && cell.frame == 0 && cell.row == 1 && cell.kind == MMS_UI_TIMELINE_GROUP &&
        cell.index == 260 && cell.ownerSlot == 9 && cell.flags == MMS_UI_TIMELINE_COLLAPSED &&
        cell.left == x && cell.top == y, "exact shared corner belongs to the next column and group");
    const auto corner = cell;
    allocationCountdown = 0;
    const auto result = locate(0, 1);
    allocationCountdown = -1;
    Check(result == MMS_OK && SameBytes(cell, corner), "heap-free inverse mapping at fractional DPI");
    Check(locate(2, 2) == MMS_OK && cell.right == 169 / 1.5 && cell.bottom == 79 / 1.5 &&
        cell.kind == MMS_TIMELINE_MORPH && cell.index == 998, "clip the last occurrence to the client");
    const auto saved = cell;
    Check(hit(saved.right, 0) == MMS_E_NOT_FOUND && hit(0, saved.bottom) == MMS_E_NOT_FOUND &&
        hit(NAN, 0) == MMS_E_ARGUMENT && locate(INT32_MIN, 1) == MMS_E_NOT_FOUND &&
        locate(0, UINT32_MAX) == MMS_E_NOT_FOUND && SameBytes(cell, saved), "no edge snapping or partial output");
    Check(api.bindPointer(api.context, &view, 1) == MMS_E_NOT_READY, "a view never grants capture authority");
    busy = true;
    Check(read() == MMS_E_BUSY && SameBytes(view, live) && locate(0, 0) == MMS_E_BUSY && SameBytes(cell, saved),
          "provider cannot leak partially filled values");
    busy = false;
    ++view.modelSlot;
    Check(locate(0, 0) == MMS_E_STALE && SameBytes(cell, saved), "changed model metadata cannot retarget a view");
    view = live;
    ++version;
    Check(hit(x, y) == MMS_E_STALE && SameBytes(cell, saved), "same bounds and scroll, different row generation");
    first = INT32_MAX;
    Check(read() == MMS_E_NOT_READY && SameBytes(view, live), "invalid host frame rejected");
    first = INT32_MAX - 1;
    Check(read() == MMS_OK && view.columnCount == 1 && locate(first, 1) == MMS_OK && cell.right == x &&
        hit(x, y) == MMS_E_NOT_FOUND && locate(INT32_MAX, 1) == MMS_E_NOT_FOUND, "last legal frame is not stretched");
    first = -INT32_MAX + 1;
    Check(read() == MMS_OK && locate(first, 1) == MMS_OK && locate(INT32_MAX, 1) == MMS_E_NOT_FOUND,
          "full signed range cannot wrap into the first column");
    axes->columns[0] = 15;
    Check(catalog.Publish(f.publication) == MMS_E_ARGUMENT && hit(x, y) == MMS_OK && cell.column == 1,
          "duplicate divider rejection leaves immutable published coordinates intact");
    axes->columns[0] = 2;
    const auto priorRevision = id.geometryRevision;
    id = f.Publish();
    Check(id.geometryRevision != priorRevision && hit(x, y) == MMS_E_STALE && read() == MMS_OK &&
        hit(x, y) == MMS_OK && cell.column == 0, "moving a divider alone invalidates the old layout");
    f.item.state &= ~MMS_UI_CATALOG_STATE_ENABLED;
    id = f.Publish();
    Check(read() == MMS_OK && api.bindPointer(api.context, &view, 1) == MMS_E_NOT_READY,
          "disabled parts retain read access only");
    f.refresh.AdvanceProjectEpoch();
    Check(hit(x, y) == MMS_E_STALE, "project replacement retires a timeline view");
    f.reader.stopping = true;
    Check(read() == MMS_E_NOT_READY, "no reads after stop");
    f.NoCallbacks();
}

struct CurveFixture : PaintFixture {
    MmsUiCurveApiV1 curve = registry.Catalog().CurveApi(reader);
    mikumikustudio::interpolation_ui::Mapping map{};
    MmsResult sourceResult = MMS_OK;
    MmsUiPaintListV1 id{};
    MmsUiCurveViewV1 view{Header<MmsUiCurveViewV1>()};
    MmsUiCurveHitV1 hit{Header<MmsUiCurveHitV1>()};
    MmsUiGeometryPointV1 local{};

    CurveFixture() {
        Check(SameBytes(curve.h, Header<MmsUiCurveApiV1>()) && curve.context &&
            curve.readView && curve.hitTest && curve.locate && curve.bindPointer && curve.readRateState,
            "complete curve 1.0 service");
        // The inclusive span of the 255-pixel plot is 254, exactly two
        // pixels per design unit. Its left edge is negative at 144 DPI.
        item.rightPx = item.leftPx + 255;
        item.bottomPx = item.topPx + 255;
        item.bounds.width = item.bounds.height = 170;
        item.pointerInput = true;
        item.state |= MMS_UI_CATALOG_STATE_ENABLED;
        item.curve = HostCurveClip{item.rightPx, item.bottomPx};
        id = Publish();
        map.revision = 17;
        map.channel = 6;
        map.selectedCount = 2;
        map.controls[0] = {20, 20, {20, 107}};
        map.controls[1] = {24, 20, {24, 107}};
    }
    void Connect() {
        registry.Catalog().SetCurveSource([this](mikumikustudio::interpolation_ui::Mapping& out) {
            out = map;
            return sourceResult;
        });
    }
    static MmsUiGeometryPointV1 Dip(int x, int y) { return {2 * x / 1.5, 2 * y / 1.5}; }
    MmsResult Read() { return curve.readView(curve.context, &id.target, id.geometryRevision, &view); }
    MmsResult Hit(MmsUiGeometryPointV1 p) { return curve.hitTest(curve.context, &view, &p, &hit); }
    MmsResult Locate(MmsUiGeometryPointV1 p) { return curve.locate(curve.context, &view, &p, &local); }
    MmsResult Bind() { return curve.bindPointer(curve.context, &view, 1); }
    void CheckGrip(int x, int y, uint32_t grip) {
        Check(Hit(Dip(x, y)) == MMS_OK && hit.handle == grip && !hit.reserved &&
              SameBytes(hit.h, Header<MmsUiCurveHitV1>()), "curve grip hit in design coordinates");
    }
    void RejectMapping(MmsResult expected) {
        const auto beforeHit = hit;
        const auto beforePoint = local;
        Check(Hit(Dip(20, 107)) == expected && SameBytes(beforeHit, hit) &&
              Locate({20, 20}) == expected && SameBytes(beforePoint, local),
              "failed curve queries preserve both output records");
    }
};

void PointerState() {
    Fixture f(false);
    auto& catalog = f.registry.Catalog();
    const auto api = catalog.PointerApi(f.reader);
    Check(!f.reader.inputActive && SameBytes(api.h, Header<MmsUiPointerApiV1>()) && api.context && api.readState,
          "reading retained samples requires no input grant");
    auto out = OutputMarker<MmsUiPointerStateV1>();
    const auto read = [&] { return api.readState(api.context, &out); };
    const auto reject = [&](MmsResult expected) {
        const auto before = out;
        Check(read() == expected && SameBytes(out, before), "failed pointer read preserves both pairs");
    };
    reject(MMS_E_UNSUPPORTED);
    MmsUiPointerStateV1 sample{Header<MmsUiPointerStateV1>(), -70000, 80001, INT32_MIN, INT32_MAX};
    unsigned calls = 0;
    MmsResult status = MMS_OK;
    catalog.SetPointerSource([&](MmsUiPointerStateV1& state) {
        ++calls;
        state = sample;
        return status;
    });
    Check(api.readState(nullptr, &out) == MMS_E_ARGUMENT && api.readState(api.context, nullptr) == MMS_E_ARGUMENT,
          "pointer read needs a valid context and destination");
    --out.h.size;
    reject(MMS_E_ARGUMENT);
    out.h = Header<MmsUiPointerStateV1>();
    ++out.h.minor;
    reject(MMS_E_ARGUMENT);
    out.h = Header<MmsUiPointerStateV1>();
    const auto before = out;
    MmsResult workerResult = MMS_OK;
    std::thread worker([&] { workerResult = read(); });
    worker.join();
    Check(workerResult == MMS_E_THREAD && SameBytes(out, before) && !calls, "worker cannot sample the editor");
    const auto faults = allocationFaults;
    allocationCountdown = 0;
    const auto result = read();
    allocationCountdown = -1;
    Check(result == MMS_OK && calls == 1 && faults == allocationFaults && SameBytes(out, sample),
          "both signed samples copy without allocation");
    sample.xPx = 17;
    status = MMS_E_NOT_READY;
    reject(MMS_E_NOT_READY);
    status = MMS_OK;
    ++sample.h.major;
    reject(MMS_E_FAILED);
    --sample.h.major;
    Check(out.xPx == -70000 && read() == MMS_OK && SameBytes(out, sample), "a fresh read updates the sample");
    const auto called = calls;
    f.reader.stopping = true;
    reject(MMS_E_NOT_READY);
    Check(calls == called, "stopped reader cannot sample later events");
    f.NoCallbacks();
}

void CurveRateState() {
    Fixture f(false);
    auto& catalog = f.registry.Catalog();
    const auto api = catalog.CurveApi(f.reader);
    Check(!f.reader.inputActive && !f.reader.curveEditAllowed && api.readRateState,
          "a reader with no input or edit grant can inspect the rate state");
    auto out = OutputMarker<MmsUiCurveRateStateV1>();
    const auto read = [&] { return api.readRateState(api.context, &out); };
    const auto reject = [&](MmsResult error) {
        const auto before = out;
        Check(read() == error && SameBytes(out, before), "a rejected rate read preserves the entire output");
    };
    reject(MMS_E_UNSUPPORTED);
    unsigned calls = 0;
    MmsResult result = MMS_OK;
    MmsUiCurveRateStateV1 source{Header<MmsUiCurveRateStateV1>()};
    source.controls = {14, 35, 97, 116};
    source.clipboard[0].x1 = 255;
    source.clipboard[5].y2 = 109;
    catalog.SetCurveRateSource([&](MmsUiCurveRateStateV1& state) {
        ++calls;
        state = source;
        return result;
    });
    Check(api.readRateState(api.context, nullptr) == MMS_E_ARGUMENT &&
          api.readRateState(nullptr, &out) == MMS_E_ARGUMENT, "rate reads require both a reader and a destination");
    --out.h.size;
    reject(MMS_E_ARGUMENT);
    out.h = Header<MmsUiCurveRateStateV1>();
    ++out.h.minor;
    reject(MMS_E_ARGUMENT);
    out.h = Header<MmsUiCurveRateStateV1>();
    const auto before = out;
    MmsResult offThread = MMS_OK;
    std::thread worker([&] { offThread = read(); });
    worker.join();
    Check(offThread == MMS_E_THREAD && SameBytes(out, before) && !calls,
          "invalid and worker reads cannot call the rate provider");
    Check(read() == MMS_OK && SameBytes(source, out) && calls == 1,
          "a missing plot preserves cached controls and inactive clipboard bytes");
    source.flags = MMS_UI_RATE_UNIFORM | MMS_UI_RATE_HAS_COPY;
    source.dragHandle = MMS_UI_CURVE_SECOND;
    source.controls = {32, 41, 42, 118};
    for (uint8_t lane = 0; lane < 6; ++lane)
        source.clipboard[lane] = {lane, uint8_t(20 + lane), uint8_t(68 + lane), uint8_t(97 + lane)};
    for (auto error : {MMS_E_BUSY, MMS_E_NOT_READY}) {
        result = error;
        reject(error);
    }
    result = MMS_OK;
    const auto valid = source;
    source.flags |= 0x80000000u;
    reject(MMS_E_FAILED);
    source = valid;
    source.reserved = 1;
    reject(MMS_E_FAILED);
    source = valid;
    source.dragHandle = 3;
    reject(MMS_E_FAILED);
    source = valid;
    ++source.h.minor;
    reject(MMS_E_FAILED);
    source = valid;
    const auto faults = allocationFaults;
    allocationCountdown = 0;
    const auto status = read();
    allocationCountdown = -1;
    Check(status == MMS_OK && allocationFaults == faults && SameBytes(out, source),
          "a live rate read copies all six lanes and the active handle without allocation");
    const auto published = out;
    source.dragHandle = MMS_UI_CURVE_NONE;
    source.flags = MMS_UI_RATE_HAS_COPY;
    Check(SameBytes(out, published) && read() == MMS_OK && SameBytes(out, source),
          "the snapshot is by value and a later read reflects the cleared selection");
    const auto called = calls;
    f.reader.stopping = true;
    reject(MMS_E_NOT_READY);
    Check(calls == called, "a retiring reader cannot sample a later frame");
    f.NoCallbacks();
}

void CurveCoordinates() {
    CurveFixture f;
    f.Connect();
    const auto& v = f.view;
    Check(f.Read() == MMS_OK && SameRef(v.target, f.id.target) && v.geometryRevision == f.id.geometryRevision &&
          v.curveRevision == 17 && v.mode == MMS_UI_CURVE_RATE &&
          v.flags == (MMS_UI_CURVE_CONTROLS | MMS_UI_CURVE_EDITABLE) &&
          v.kind == MMS_TIMELINE_CAMERA && v.ownerSlot == UINT32_MAX && v.channel == 6 &&
          v.axis == UINT32_MAX && v.boneIndex == UINT32_MAX && v.selectedCount == 2 &&
          v.xMin == 0 && v.xMax == 127 && v.yMin == 0 && v.yMax == 127,
          "rate exposes the uniform camera selection without inventing a concrete axis");
    const auto g = f.geometry.Acquire(v.target, v.geometryRevision);
    MmsUiGeometryPointV1 client{};
    Check(f.geometry.api.mapPoints(f.geometry.api.context, g.handle, MMS_UI_GEOMETRY_LOCAL_DIP,
          MMS_UI_GEOMETRY_CLIENT_PX, &v.controls[0].localDip, 1, &client) == MMS_OK &&
          client.x == 28 && client.y == 238 && v.controls[0].value.x == 20 && v.controls[0].value.y == 20,
          "rate controls share the negative-origin geometry and invert Y exactly once");
    f.geometry.Release(g);
    f.CheckGrip(23, 107, MMS_UI_CURVE_FIRST); // first square wins even nearer the second
    f.CheckGrip(24, 111, MMS_UI_CURVE_FIRST);
    Check(f.hit.value.x == 24 && f.hit.value.y == 16, "return the pointer coordinate, not the nearest handle");
    f.CheckGrip(25, 107, MMS_UI_CURVE_SECOND);
    f.CheckGrip(28, 103, MMS_UI_CURVE_SECOND);
    f.CheckGrip(29, 107, MMS_UI_CURVE_NONE);
    f.CheckGrip(20, 112, MMS_UI_CURVE_NONE);
    Check(f.Locate({0, 127}) == MMS_OK && SameBytes(f.local, f.Dip(0, 0)) &&
          f.Locate({127, 0}) == MMS_OK && SameBytes(f.local, f.Dip(127, 127)),
          "rate domain includes the nearest pixel of both opposite corners");
    const auto faults = allocationFaults;
    allocationCountdown = 0;
    const bool mapped = f.Read() == MMS_OK && f.Hit(f.Dip(20, 107)) == MMS_OK &&
        f.Locate(v.controls[1].value) == MMS_OK && SameBytes(f.local, v.controls[1].localDip);
    allocationCountdown = -1;
    Check(mapped && allocationFaults == faults, "reading and mapping a live curve allocates no heap storage");

    auto& m = f.map;
    ++m.revision;
    m.camera = false;
    m.valueMode = true;
    m.channel = 4;
    m.axis = 7;
    m.ownerSlot = 3;
    m.boneIndex = 8;
    m.selectedCount = 1;
    // A span of 111 frames and 95 value units makes the expected design
    // pixels independent of the implementation's projection helpers.
    m.xMin = 10; m.xMax = 121; m.yMin = -85; m.yMax = 10;
    m.controls[0] = {38.25, -24.25, {36, 55}};
    m.controls[1] = {46.25, -24.25, {44, 55}};
    f.RejectMapping(MMS_E_STALE);
    Check(f.Read() == MMS_OK && v.mode == MMS_UI_CURVE_VALUE &&
          v.flags == (MMS_UI_CURVE_CONTROLS | MMS_UI_CURVE_EDITABLE) &&
          v.kind == MMS_TIMELINE_BONE && v.ownerSlot == 3 && v.boneIndex == 8 &&
          v.channel == 4 && v.axis == 7 && v.selectedCount == 1 &&
          v.xMin == 10 && v.xMax == 121 && v.yMin == -85 && v.yMax == 10,
          "value plot preserves the concrete bone scale axis and padded value range");
    for (unsigned i = 0; i < 2; ++i) {
        const auto& control = v.controls[i];
        Check(control.value.x == 38.25 + 8 * i && control.value.y == -24.25 &&
              SameBytes(control.localDip, f.Dip(36 + 8 * i, 55)) &&
              f.Locate(control.value) == MMS_OK && SameBytes(f.local, control.localDip),
              "fractional frame and value remain distinct from the rounded painted centre");
    }
    f.CheckGrip(40, 55, MMS_UI_CURVE_FIRST);
    Check(std::abs(f.hit.value.x - 42) < 1e-9 && std::abs(f.hit.value.y + 24) < 1e-9,
          "value pointer uses the visible interval and upward data axis");
    f.CheckGrip(41, 55, MMS_UI_CURVE_SECOND);
    f.CheckGrip(28, 55, MMS_UI_CURVE_FIRST);
    f.CheckGrip(28, 56, MMS_UI_CURVE_NONE);
    f.CheckGrip(44, 63, MMS_UI_CURVE_SECOND);
    f.CheckGrip(45, 63, MMS_UI_CURVE_NONE);
    f.CheckGrip(0, 0, MMS_UI_CURVE_NONE);
    Check(f.hit.value.x < v.xMin && f.hit.value.y > v.yMax, "value margins extrapolate without clamping");
    Check(f.Locate({10, -85}) == MMS_OK && SameBytes(f.local, f.Dip(8, 116)) &&
          f.Locate({121, 10}) == MMS_OK && SameBytes(f.local, f.Dip(119, 21)) &&
          f.Locate({56, -42}) == MMS_OK && SameBytes(f.local, f.Dip(54, 73)),
          "value inverse uses the inset plot for arbitrary in-range data");
    const auto saved = f.local;
    Check(f.Locate({9, 0}) == MMS_E_NOT_FOUND && f.Locate({10, 11}) == MMS_E_NOT_FOUND &&
          SameBytes(f.local, saved), "value inverse rejects data outside the supported domain");
    ++m.revision;
    m.linear = true;
    Check(f.Read() == MMS_OK && v.flags == (MMS_UI_CURVE_LINEAR | MMS_UI_CURVE_CONTROLS | MMS_UI_CURVE_EDITABLE),
          "linear intervals expose handles for conversion to Bezier");
    ++m.revision;
    m.linear = false;
    m.preview = true;
    m.controls[0] = {38.25, 45, {36, -14}};
    Check(f.Read() == MMS_OK && v.flags == (MMS_UI_CURVE_PREVIEW | MMS_UI_CURVE_CONTROLS) &&
          v.controls[0].localDip.y < 0 && v.controls[0].value.y == 45 && v.yMax == 10 &&
          f.Bind() == MMS_E_NOT_READY, "native preview retains its frozen range without exposing a second edit");
    ++m.revision;
    m.preview = false;
    m.step = true;
    Check(f.Read() == MMS_OK && v.flags == MMS_UI_CURVE_STEP && f.Bind() == MMS_E_NOT_READY,
          "step intervals have no editable handles");
    f.CheckGrip(36, 55, MMS_UI_CURVE_NONE);
    f.NoCallbacks();
}

void CurveLifetimes() {
    CurveFixture f;
    const auto& api = f.curve;
    const auto initial = f.view;
    Check(f.Read() == MMS_E_UNSUPPORTED && SameBytes(f.view, initial), "missing source cannot fabricate a curve");
    f.Connect();
    f.item.curve.reset();
    f.id = f.Publish();
    Check(f.Read() == MMS_E_UNSUPPORTED && SameBytes(f.view, initial), "paint permission alone never grants a plot");
    f.item.curve = HostCurveClip{f.item.rightPx, f.item.bottomPx};
    f.id = f.Publish();
    Check(f.Read() == MMS_OK && f.Bind() == MMS_E_NOT_READY, "binding requires a real pointer callback");
    const auto live = f.view;
    auto bad = live;
    bad.h.minor = 1;
    const auto marker = bad;
    Check(api.readView(api.context, &live.target, live.geometryRevision, &bad) == MMS_E_ARGUMENT &&
          SameBytes(bad, marker), "read rejects an unknown curve ABI without modifying the caller's storage");
    Check(api.readView(api.context, &live.target, 0, &f.view) == MMS_E_ARGUMENT &&
          api.readView(api.context, &live.target, live.geometryRevision + 1, &f.view) == MMS_E_STALE &&
          SameBytes(f.view, live), "curve queries require the exact nonzero geometry revision");
    f.hit = OutputMarker<MmsUiCurveHitV1>();
    f.hit.reserved = 0;
    f.local = {222, 333};
    const auto hitMarker = f.hit;
    const auto pointMarker = f.local;
    Check(f.Hit({-0.5, 2}) == MMS_E_NOT_FOUND && f.Hit({0, 170}) == MMS_E_NOT_FOUND &&
          f.Hit({170, 0}) == MMS_E_NOT_FOUND && f.Hit({0, NAN}) == MMS_E_ARGUMENT &&
          f.Locate({-1, 20}) == MMS_E_NOT_FOUND && f.Locate({20, 128}) == MMS_E_NOT_FOUND &&
          f.Locate({std::numeric_limits<double>::infinity(), 0}) == MMS_E_ARGUMENT &&
          SameBytes(f.hit, hitMarker) && SameBytes(f.local, pointMarker),
          "out-of-plot and nonfinite coordinates never leak partial data");
    auto workerView = OutputMarker<MmsUiCurveViewV1>();
    const auto workerMarker = workerView;
    std::array<MmsResult, 4> results{};
    std::thread worker([&] {
        results = {api.readView(api.context, &live.target, live.geometryRevision, &workerView),
                   f.Hit({0, 0}), f.Locate({20, 20}), f.Bind()};
    });
    worker.join();
    for (auto r : results) Check(r == MMS_E_THREAD, "curve access stays on the UI thread");
    Check(SameBytes(workerView, workerMarker) && SameBytes(f.hit, hitMarker) && SameBytes(f.local, pointMarker),
          "worker refusals leave caller storage untouched");
    for (auto failure : {MMS_E_BUSY, MMS_E_NOT_READY}) {
        f.sourceResult = failure;
        Check(f.Read() == failure && SameBytes(f.view, live), "do not publish a busy or incomplete mapping");
        f.RejectMapping(failure);
    }
    f.sourceResult = MMS_OK;
    f.view.controls[0].localDip.x += 1;
    f.RejectMapping(MMS_E_STALE);
    f.view = live;
    f.map.controls[1].y = NAN;
    Check(f.Read() == MMS_E_NOT_READY && SameBytes(f.view, live), "a nonfinite second grip cannot leak the first");
    f.map.controls[1].y = 20;
    ++f.map.revision; // selection has changed but the two points coincide with the old ones
    f.RejectMapping(MMS_E_STALE);
    Check(f.Read() == MMS_OK && f.view.curveRevision != live.curveRevision &&
          f.view.geometryRevision == live.geometryRevision, "semantic retirement is independent of reflow");
    f.item.curve->rightPx = f.item.rightPx + 1;
    Check(f.registry.Catalog().Publish(f.publication) == MMS_E_ARGUMENT && f.Read() == MMS_OK,
          "invalid curve clip leaves the last publication intact");
    f.item.curve->rightPx = f.item.leftPx + 128;
    f.id = f.Publish();
    f.RejectMapping(MMS_E_STALE);
    Check(f.Read() == MMS_OK && f.Hit({128 / 1.5, 0}) == MMS_E_NOT_FOUND &&
          f.Hit(f.Dip(20, 107)) == MMS_OK && f.hit.handle == MMS_UI_CURVE_FIRST,
          "client clipping shortens the hit surface without rescaling handles");
    Check(f.Locate({64, 127}) == MMS_E_NOT_FOUND, "inverse rejects a hidden point exactly on the clip edge");
    f.item.state &= ~MMS_UI_CATALOG_STATE_ENABLED;
    f.id = f.Publish();
    Check(f.Read() == MMS_OK && !(f.view.flags & MMS_UI_CURVE_EDITABLE) && f.Bind() == MMS_E_NOT_READY,
          "disabled plots remain readable without acquiring input authority");
    f.item.state |= MMS_UI_CATALOG_STATE_ENABLED;
    ++f.item.instance;
    f.id = f.Publish();
    f.RejectMapping(MMS_E_STALE);
    Check(f.Read() == MMS_OK && !SameRef(f.view.target, live.target), "rebuilt plot acquires a new instance");
    f.registry.Catalog().InvalidateEditorGeometry();
    f.RejectMapping(MMS_E_NOT_READY);
    f.id = f.Publish();
    f.RejectMapping(MMS_E_STALE);
    Check(f.Read() == MMS_OK, "reacquire after deferred layout publication");
    f.refresh.AdvanceProjectEpoch();
    f.RejectMapping(MMS_E_STALE);
    f.reader.stopping = true;
    Check(f.Read() == MMS_E_NOT_READY, "no curve access during shutdown");
    f.NoCallbacks();
}

// The test dispatches directly into the router. Only its capture checks
// need a real window with WS_VISIBLE. Keep it transparent and off desktop.
HWND CaptureWindow() {
    auto window = CreateWindowExW(WS_EX_LAYERED | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT,
        L"STATIC", L"Draft contract", WS_POPUP, GetSystemMetrics(SM_XVIRTUALSCREEN) - 400,
        GetSystemMetrics(SM_YVIRTUALSCREEN) - 400, 320, 320, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    Check(window && SetLayeredWindowAttributes(window, 0, 0, LWA_ALPHA), "create invisible capture window");
    ShowWindow(window, SW_SHOWNOACTIVATE);
    return window;
}

// Hold both permissions and try a live handle in the other service while
// still inside the authorized callback, after staging the final update.
template<class Api, class Value>
void RejectOtherDraft(const Api& api, MmsHandle token, Value marker) {
    auto original = marker;
    MmsResult outcome = 61;
    Check(api.readDraft(api.context, token, &marker) != MMS_OK && SameBytes(marker, original) &&
          api.readResult(api.context, token, &outcome) != MMS_OK && outcome == 61 &&
          api.commitDraft(api.context, token) != MMS_OK && api.cancelDraft(api.context, token) != MMS_OK,
          "draft handles do not cross service boundaries");
}

struct TimelineEditFixture : PaintFixture {
    UiInputRouter& router = registry.Input();
    MmsUiInputApiV1 pointer = router.Api(reader);
    MmsUiTimelineApiV1 timeline = registry.Catalog().TimelineApi(reader);
    MmsUiTimelineEditApiV1 edit = router.TimelineEditApi(reader);
    MmsUiTimelineViewV1 view{Header<MmsUiTimelineViewV1>()};
    MmsUiPaintListV1 grid{};
    MmsHandle region = 0, draft = 0;
    uint64_t scroll = 2, rows = 4;
    uint32_t cancelled = 0;
    unsigned created = 0, destroyed = 0, updated = 0, painted = 0, commits = 0, writes = 0;
    int32_t applied = 0, published = 0, target = 5;
    bool current = true;
    MmsResult lookup = MMS_OK, factory = MMS_OK, update = MMS_OK, commit = MMS_OK, rejected = MMS_OK;
    enum Action { Pass, Save, MissingFinal, Omit, Cancel, Fail, Invalidate } action = Pass;
    static constexpr int32_t origin = -2;

    struct Draft final : UiTimelineDraft {
        TimelineEditFixture& f;
        explicit Draft(TimelineEditFixture& fixture) : f(fixture) { ++f.created; }
        ~Draft() override { ++f.destroyed; }
        bool Current() const noexcept override { return f.current; }
        MmsResult Update(int32_t frame, int32_t& effective) override {
            Check(!f.registry.InCallback(), "timeline planner runs after the pointer callback");
            ++f.updated;
            if (f.update) return f.update;
            // A stand-in for the native collision planner. The effective
            // frame must reach the client even when it differs from the request.
            f.applied = effective = std::clamp(frame, -8, 7);
            return MMS_OK;
        }
        void Paint() const noexcept override {
            Check(!f.registry.InCallback() && GetCapture() == f.window, "draw the captured preview outside callbacks");
            ++f.painted;
        }
        MmsResult Commit() override {
            Check(!f.registry.InCallback() && !GetCapture(), "timeline publication follows capture release");
            ++f.commits;
            if (!f.commit && f.applied != origin) { ++f.writes; f.published = f.applied; }
            return f.commit;
        }
    };
    TimelineEditFixture() {
        reader.inputActive = sameNameReader.inputActive = true;
        reader.timelineEditAllowed = sameNameReader.timelineEditAllowed = reader.curveEditAllowed = true;
        Check(SameBytes(edit.h, Header<MmsUiTimelineEditApiV1>()) && edit.context && edit.readKey &&
              edit.beginDraft && edit.updateDraft && edit.commitDraft && edit.cancelDraft &&
              edit.readDraft && edit.readResult && edit.readCommittedFrame, "complete timeline editing table");
        window = CaptureWindow();
        auto axes = std::make_shared<HostTimelinePart>();
        axes->part = MMS_UI_TIMELINE_GRID;
        axes->columns = {16, 46, 76, 106};
        axes->rows = {60, 100};
        axes->rightPx = 157; axes->bottomPx = 121;
        item.timeline = axes;
        item.pointerInput = true;
        item.state |= MMS_UI_CATALOG_STATE_ENABLED;
        grid = Publish();
        registry.Catalog().SetTimelineSource([this](MmsUiTimelineViewV1& v, MmsUiTimelineCellV1* cell) {
            v.firstFrame = origin; v.modelSlot = 9; v.scrollRevision = scroll; v.rowsRevision = rows;
            if (cell && cell->row < 2) {
                cell->kind = cell->row == 0 ? MMS_TIMELINE_BONE : MMS_UI_TIMELINE_GROUP;
                cell->flags = cell->row == 0 ? 0 : MMS_UI_TIMELINE_COLLAPSED;
                cell->ownerSlot = 9; cell->index = 42;
            }
            return MMS_OK;
        });
        RefreshView();
        MmsUiInputRegionV1 desc{Header<MmsUiInputRegionV1>(), view.target, view.geometryRevision,
                               0, 0, 160, 80, this, Pointer};
        Check(pointer.registerRegion(pointer.context, &desc, &region) == MMS_OK, "register the timeline grid");
    }
    ~TimelineEditFixture() { router.Retire(reader); }
    void RefreshView() {
        Check(timeline.readView(timeline.context, &grid.target, grid.geometryRevision, &view) == MMS_OK &&
              view.firstFrame == origin && view.columnCount == 5 && view.rowCount == 3, "read signed timeline grid");
    }
    void Install() {
        router.SetTimelineDraftFactory([this](const MmsUiTimelineCellV1& cell, uint32_t& flags) -> MmsResult {
            Check(cell.kind == MMS_TIMELINE_BONE && cell.ownerSlot == 9 && cell.row == 0 && cell.index == 42,
                  "only an unambiguous published track reaches the key reader");
            flags = cell.frame == -1 ? 0 : MMS_TIMELINE_SELECTED;
            if (cell.frame > 0) return MMS_E_NOT_FOUND;
            return lookup;
        }, [this](const MmsUiTimelineCellV1& cell, std::unique_ptr<UiTimelineDraft>& out) -> MmsResult {
            Check(!registry.InCallback() && GetCapture() == window && cell.frame == origin &&
                  cell.row == 0 && cell.kind == MMS_TIMELINE_BONE && cell.ownerSlot == 9 && cell.index == 42,
                  "host opens only on the actual selected anchor after capture");
            if (factory) return factory;
            out = std::make_unique<Draft>(*this);
            return MMS_OK;
        });
    }
    void RejectBegin(MmsResult expected) {
        MmsHandle marker = 901;
        Check(edit.beginDraft(edit.context, region, &marker) == expected && marker == 901,
              "rejected timeline start preserves the output handle");
    }
    static MmsResult MMS_CALL Pointer(void* user, const MmsUiPointerEventV1* e, uint32_t* disposition) {
        auto& f = *static_cast<TimelineEditFixture*>(user);
        *disposition = f.action == Pass ? MMS_UI_INPUT_PASS : MMS_UI_INPUT_HANDLED;
        return f.OnPointer(*e);
    }
    MmsResult OnPointer(const MmsUiPointerEventV1& e) {
        Check(registry.DirectCallback() && e.region == region, "only the registered timeline callback receives input");
        if (e.kind == MMS_UI_POINTER_CANCEL) { cancelled = e.cancelReason; return MMS_OK; }
        if (e.kind == MMS_UI_POINTER_DOWN) {
            RejectBegin(MMS_E_NOT_READY);
            Check(registry.WithReadOnlyCallback([&] {
                return pointer.capturePointer(pointer.context, region);
            }) != MMS_OK && registry.WithReadOnlyCallback([&] {
                return pointer.requestFocus(pointer.context, region);
            }) != MMS_OK, "nested readers cannot request capture or focus on the outer press");
            Check(pointer.capturePointer(pointer.context, region) == MMS_OK, "request timeline capture");
            RejectBegin(MMS_E_NOT_READY);
            Check(timeline.bindPointer(timeline.context, &view, region) == MMS_OK, "bind the exact grid mapping");
            if (rejected) {
                RejectBegin(rejected);
                rejected = MMS_OK;
                return MMS_OK;
            }
            Check(edit.beginDraft(edit.context, region, &draft) == MMS_OK && draft && draft != region,
                  "one distinct handle for the pressed key");
            RejectBegin(MMS_E_CONFLICT);
            return MMS_OK;
        }
        if (action == Cancel) return edit.cancelDraft(edit.context, draft);
        const auto before = updated;
        if (e.kind == MMS_UI_POINTER_MOVE) {
            Check(registry.WithReadOnlyCallback([&] {
                return pointer.releasePointer(pointer.context, region);
            }) != MMS_OK && GetCapture() == window, "a nested reader cannot cancel the outer movement");
            for (int32_t value : {INT32_MIN, -INT32_MAX, INT32_MAX})
                Check(edit.updateDraft(edit.context, draft, value) == MMS_E_ARGUMENT, "reject reserved signed frames");
            Check(edit.updateDraft(edit.context, draft, INT32_MAX - 1) == MMS_E_ARGUMENT &&
                  edit.updateDraft(edit.context, draft, INT32_MAX - 1 + origin) == MMS_OK &&
                  edit.updateDraft(edit.context, draft, 1 - INT32_MAX) == MMS_OK &&
                  edit.updateDraft(edit.context, draft, -10) == MMS_OK && updated == before &&
                  edit.updateDraft(edit.context, draft, INT32_MAX + origin) == MMS_E_ARGUMENT &&
                  edit.commitDraft(edit.context, draft) != MMS_OK, "check signed frame and offset before replacing the queued update");
            return MMS_OK;
        }
        Check(e.kind == MMS_UI_POINTER_UP && GetCapture() == window &&
              edit.commitDraft(edit.context, draft) != MMS_OK, "a previous MOVE cannot stand in for an UP request");
        if (action == MissingFinal) return MMS_OK;
        Check(edit.updateDraft(edit.context, draft, target) == MMS_OK && updated == before, "stage an absolute UP frame");
        if (action == Omit) return MMS_OK;
        const auto curve = router.CurveEditApi(reader);
        const MmsUiGeometryPointV1 point{17, 81};
        Check(curve.updateDraft(curve.context, draft, &point) != MMS_OK, "timeline handles cannot move a curve grip");
        RejectOtherDraft(curve, draft, point);
        const auto attempts = commits;
        Check(edit.commitDraft(edit.context, draft) == MMS_OK && edit.commitDraft(edit.context, draft) != MMS_OK &&
              commits == attempts, "one deferred timeline commit request per release");
        if (action == Invalidate) ++rows;
        return action == Fail ? MMS_E_FAILED : MMS_OK;
    }
    bool Send(UINT message, int x = 4, int y = 32) {
        return router.Dispatch(window, message, message == WM_LBUTTONUP ? 0 : MK_LBUTTON, MAKELPARAM(x, y), true);
    }
    void Start(Action what = Save) {
        RefreshView();
        action = what; cancelled = 0;
        const auto previous = draft;
        Check(Send(WM_LBUTTONDOWN) && GetCapture() == window && router.Active() && created == destroyed + 1 &&
              draft != previous, "capture a fresh signed timeline draft");
        MmsResult marker = 991;
        if (previous) Check(edit.readResult(edit.context, previous, &marker) == MMS_E_STALE && marker == 991,
                            "a new draft retires the old timeline outcome");
        int32_t frame = 99;
        Check(edit.readResult(edit.context, draft, &marker) == MMS_E_BUSY && marker == 991 &&
              edit.readDraft(edit.context, draft, &frame) == MMS_OK && frame == origin,
              "the live draft exposes its signed origin and no provisional result");
    }
    MmsResult Outcome() const {
        MmsResult result = 99;
        Check(!GetCapture() && !router.Active() && created == destroyed &&
              edit.readResult(edit.context, draft, &result) == MMS_OK && result != 99,
              "timeline result survives exactly one provider retirement");
        return result;
    }
};

void TimelineDraftContracts() {
    using F = TimelineEditFixture;
    F f;
    const auto& api = f.edit;
    const auto key = [&](int32_t frame, uint32_t row, MmsResult status, uint32_t flags = 0) {
        uint32_t out = 93;
        Check(api.readKey(api.context, &f.view, frame, row, &out) == status && out == (status ? 93u : flags),
              "timeline reads distinguish actual keys and preserve failed outputs");
    };
    key(-2, 0, MMS_E_UNSUPPORTED);
    f.Install();
    key(-2, 0, MMS_OK, MMS_TIMELINE_SELECTED);
    key(-1, 0, MMS_OK);
    key(0, 0, MMS_OK, MMS_TIMELINE_SELECTED | MMS_UI_TIMELINE_KEY_FIXED);
    key(1, 0, MMS_E_NOT_FOUND);
    key(-2, 1, MMS_E_UNSUPPORTED);
    key(-2, 2, MMS_E_NOT_FOUND);
    key(INT32_MIN, 0, MMS_E_NOT_FOUND);
    key(INT32_MAX, 0, MMS_E_NOT_FOUND);
    key(0, UINT32_MAX, MMS_E_NOT_FOUND);
    f.lookup = MMS_E_BUSY;
    key(-2, 0, MMS_E_BUSY);
    f.lookup = MMS_OK;
    ++f.rows;
    key(-2, 0, MMS_E_STALE);
    f.RefreshView();
    const auto reject = [&](int x, int y, MmsResult status) {
        f.rejected = status;
        Check(!f.Send(WM_LBUTTONDOWN, x, y) && !f.rejected && !GetCapture() && !f.created && !f.draft,
              "an ineligible timeline cell never captures or starts a provider");
    };
    reject(32, 32, MMS_E_CONFLICT);    // unselected
    reject(52, 32, MMS_E_CONFLICT);    // frame zero
    reject(88, 32, MMS_E_NOT_FOUND);   // visible track with no key
    reject(4, 80, MMS_E_UNSUPPORTED);  // group
    reject(4, 115, MMS_E_NOT_FOUND);   // empty row
    Check(!f.Send(WM_LBUTTONDOWN) && !f.created && f.Outcome() == MMS_E_CANCELLED,
          "passing the press discards an authorized draft without opening the provider");

    f.Start();
    MmsHandle handle = 991;
    uint32_t flags = 92;
    int32_t frame = 93;
    MmsResult outcome = 94;
    const auto endpoints = [&](const MmsUiTimelineEditApiV1& a) -> std::array<MmsResult, 8> {
        return {a.readKey(a.context, &f.view, -2, 0, &flags), a.beginDraft(a.context, f.region, &handle),
                a.updateDraft(a.context, f.draft, 4), a.commitDraft(a.context, f.draft),
                a.cancelDraft(a.context, f.draft), a.readDraft(a.context, f.draft, &frame),
                a.readResult(a.context, f.draft, &outcome), a.readCommittedFrame(a.context, f.draft, &frame)};
    };
    for (auto r : endpoints(f.router.TimelineEditApi(f.foreign)))
        Check(r == MMS_E_UNSUPPORTED, "no timeline operation without the manifest capability");
    std::array<MmsResult, 8> results{};
    std::thread worker([&] { results = endpoints(api); });
    worker.join();
    for (auto r : results) Check(r == MMS_E_THREAD, "timeline draft operations are UI thread only");
    Check(flags == 92 && handle == 991 && frame == 93 && outcome == 94, "denied operations cannot overwrite outputs");
    const auto other = f.router.TimelineEditApi(f.sameNameReader);
    Check(api.readCommittedFrame(api.context, f.draft, &frame) == MMS_E_BUSY &&
          other.readCommittedFrame(other.context, f.draft, &frame) == MMS_E_STALE && frame == 93,
          "the final frame is unavailable during a move and private to the client");
    Check(other.readDraft(other.context, f.draft, &frame) == MMS_E_STALE && frame == 93 &&
          other.readResult(other.context, f.draft, &outcome) == MMS_E_STALE && outcome == 94 &&
          other.updateDraft(other.context, f.draft, 6) != MMS_OK &&
          other.commitDraft(other.context, f.draft) != MMS_OK && other.cancelDraft(other.context, f.draft) != MMS_OK,
          "a same-name client cannot use or read another client's timeline draft");
    Check(api.updateDraft(api.context, f.draft, 6) != MMS_OK && api.commitDraft(api.context, f.draft) != MMS_OK &&
          api.cancelDraft(api.context, f.draft) != MMS_OK && !f.updated,
          "the owner's handle alone cannot authorize between-callback writes");
    Check(f.Send(WM_MOUSEMOVE) && f.updated == 1 && f.painted == 1 && !f.commits &&
          api.readDraft(api.context, f.draft, &frame) == MMS_OK && frame == -8,
          "coalesce requests before previewing the constrained signed destination");
    key(-2, 0, MMS_OK, MMS_TIMELINE_SELECTED);
    Check(f.Send(WM_LBUTTONUP) && f.Outcome() == MMS_OK && f.updated == 2 && f.commits == 1 &&
          f.writes == 1 && f.published == f.target, "cross zero to the final destination in a single publication");
    Check(api.readDraft(api.context, f.draft, &frame) == MMS_E_STALE && frame == -8 &&
          api.commitDraft(api.context, f.draft) != MMS_OK, "a completed timeline draft cannot be replayed");

    const auto previous = f.draft;
    Check(api.readCommittedFrame(api.context, previous, &frame) == MMS_OK && frame == f.target,
          "the terminal frame uses the final UP sample rather than the preview");
    f.Start();
    frame = 993;
    Check(api.readCommittedFrame(api.context, previous, &frame) == MMS_E_STALE && frame == 993,
          "beginning a second move retires the previous receipt");
    f.target = F::origin;
    f.Send(WM_MOUSEMOVE);
    f.Send(WM_LBUTTONUP);
    Check(f.Outcome() == MMS_OK && f.writes == 1, "drag back to the original frame without an edit");
    Check(api.readCommittedFrame(api.context, f.draft, &frame) == MMS_OK && frame == F::origin,
          "a successful no-op reports the original signed frame");
    f.target = 4;
    const auto before = f.commits;
    for (const auto action : {F::MissingFinal, F::Omit, F::Cancel, F::Fail, F::Invalidate}) {
        f.Start(action);
        f.Send(WM_MOUSEMOVE);
        f.Send(WM_LBUTTONUP);
        const auto status = f.Outcome();
        frame = 994;
        Check(api.readCommittedFrame(api.context, f.draft, &frame) == status && frame == 994,
              "cancelled and rejected moves never publish a destination");
        Check(f.commits == before && (status == MMS_E_CANCELLED || (action == F::Invalidate && status == MMS_E_STALE)),
              "missing final update, omission, cancel, callback error and stale rows cannot publish");
    }
    f.Start();
    Check(!f.router.Dispatch(f.window, WM_COMMAND, 0xD9, 0, true) && f.cancelled == MMS_UI_CANCEL_HOST &&
          f.Outcome() == MMS_E_CANCELLED && f.Send(WM_LBUTTONUP) && f.commits == before,
          "let a native selection command proceed only after retiring the timeline gesture");
    f.Start();
    ++f.scroll;
    f.router.Validate();
    Check(f.cancelled == MMS_UI_CANCEL_STALE && f.Outcome() != MMS_OK && f.Send(WM_LBUTTONUP),
          "a new scroll revision cancels capture without forwarding the late release");
    f.Start();
    f.current = false;
    f.router.Validate();
    Check(f.cancelled == MMS_UI_CANCEL_STALE && f.Outcome() != MMS_OK && f.Send(WM_LBUTTONUP),
          "business invalidation cancels even with a stable grid");
    f.current = true;
    f.factory = MMS_E_MEMORY;
    Check(f.Send(WM_LBUTTONDOWN) && f.Outcome() == MMS_E_MEMORY && f.Send(WM_LBUTTONUP),
          "a refused provider returns the error and releases capture");
    f.factory = MMS_OK;
    f.Start();
    f.update = MMS_E_STALE;
    f.Send(WM_MOUSEMOVE);
    Check(f.Outcome() == MMS_E_STALE && f.Send(WM_LBUTTONUP) && f.commits == before,
          "a rejected movement discards the entire draft");
    f.update = MMS_OK;
    f.Start();
    f.commit = MMS_E_BUSY;
    f.Send(WM_LBUTTONUP);
    Check(f.Outcome() == MMS_E_BUSY && f.commits == before + 1 && f.writes == 1,
          "a rejected publication returns the backend status without retries");
    frame = 995;
    Check(api.readCommittedFrame(api.context, f.draft, &frame) == MMS_E_BUSY && frame == 995,
          "a terminal busy result is a rejection and has no committed frame");
    f.Start();
    f.router.Retire(f.reader);
    Check(!f.router.Active() && !GetCapture() && f.created == f.destroyed && f.writes == 1,
          "retirement drops every held timeline resource");
    f.NoCallbacks();
}

// Drive the production router with a host-owned draft. No real plugin, scene,
// desktop event or window procedure is needed to test the dispatch boundary.
struct CurveEditFixture : CurveFixture {
    UiInputRouter& router = registry.Input();
    MmsUiInputApiV1 pointer = router.Api(reader);
    MmsUiCurveEditApiV1 edit = router.CurveEditApi(reader);
    MmsUiCurveEditApiV1 other = router.CurveEditApi(sameNameReader);
    MmsHandle region = 0, draft = 0;
    MmsUiGeometryPointV1 applied{}, published{};
    unsigned created = 0, destroyed = 0, updated = 0, painted = 0, attempts = 0;
    bool current = true;
    MmsResult factoryResult = MMS_OK, updateResult = MMS_OK, commitResult = MMS_OK;
    uint32_t cancelled = 0;
    enum Action { NoProvider, Pass, Save, Omit, Cancel, Fail, Invalidate } action = NoProvider;

    struct Draft final : UiCurveDraft {
        CurveEditFixture& f;
        explicit Draft(CurveEditFixture& fixture) : f(fixture) { ++f.created; }
        ~Draft() override { ++f.destroyed; }
        bool Current() const noexcept override { return f.current; }
        MmsResult Update(MmsUiGeometryPointV1 value, MmsUiGeometryPointV1& effective) override {
            Check(!f.registry.InCallback(), "preview provider runs after callback exit");
            ++f.updated;
            if (f.updateResult) return f.updateResult;
            // Deliberately constrain the value so a raw request cannot pass
            // for the effective position produced by the provider.
            f.applied = effective = {value.x - 1, value.y + 1};
            return MMS_OK;
        }
        void Paint() const noexcept override {
            Check(!f.registry.InCallback(), "preview painting never reenters a plugin");
            ++f.painted;
        }
        MmsResult Commit() override {
            Check(!f.registry.InCallback() && !GetCapture(), "publish only after callback exit and capture release");
            ++f.attempts;
            if (!f.commitResult) f.published = f.applied;
            return f.commitResult;
        }
    };
    CurveEditFixture() {
        Connect();
        reader.inputActive = sameNameReader.inputActive = true;
        reader.curveEditAllowed = sameNameReader.curveEditAllowed = true;
        reader.timelineEditAllowed = true;
        Check(SameBytes(edit.h, Header<MmsUiCurveEditApiV1>()) && edit.context && edit.beginDraft &&
              edit.updateDraft && edit.commitDraft && edit.cancelDraft && edit.readDraft && edit.readResult &&
              edit.readParameters && edit.previewParameter && edit.applyParameter && edit.readSettings && edit.applySettings,
              "complete curve edit 1.0 service");
        window = CaptureWindow();
        Check(IsWindowVisible(window) && !GetCapture() && Read() == MMS_OK, "prepare curve gesture");
        MmsUiInputRegionV1 desc{Header<MmsUiInputRegionV1>(), view.target, view.geometryRevision,
                               0, 0, 170, 170, this, Pointer};
        Check(pointer.registerRegion(pointer.context, &desc, &region) == MMS_OK, "register complete curve plot");
    }
    ~CurveEditFixture() { router.Retire(reader); }
    void InstallProvider() {
        router.SetCurveDraftFactory([this](const MmsUiCurveViewV1& frozen, unsigned grip,
                                         std::unique_ptr<UiCurveDraft>& out) -> MmsResult {
            Check(!registry.InCallback() && !GetCapture() && grip == MMS_UI_CURVE_FIRST && SameBytes(frozen, view),
                  "accepted press sends the exact bound view to the provider before capture");
            if (factoryResult) return factoryResult;
            out = std::make_unique<Draft>(*this);
            return MMS_OK;
        });
    }
    void RejectBegin(uint32_t grip, MmsResult expected) {
        MmsHandle marker = 991;
        Check(edit.beginDraft(edit.context, region, grip, &marker) == expected && marker == 991,
              "rejected start preserves the caller's handle");
    }
    static MmsResult MMS_CALL Pointer(void* user, const MmsUiPointerEventV1* e, uint32_t* disposition) {
        auto& f = *static_cast<CurveEditFixture*>(user);
        *disposition = f.action == Pass || f.action == NoProvider ? MMS_UI_INPUT_PASS : MMS_UI_INPUT_HANDLED;
        return f.OnPointer(*e);
    }
    MmsResult OnPointer(const MmsUiPointerEventV1& e) {
        Check(registry.DirectCallback() && e.region == region, "draft has one direct owning callback");
        if (e.kind == MMS_UI_POINTER_CANCEL) { cancelled = e.cancelReason; return MMS_OK; }
        if (e.kind == MMS_UI_POINTER_DOWN) {
            if (action != NoProvider) RejectBegin(1, MMS_E_NOT_READY);
            Check(curve.bindPointer(curve.context, &view, region) == MMS_OK, "bind the exact view");
            if (action != NoProvider) RejectBegin(1, MMS_E_NOT_READY);
            Check(pointer.capturePointer(pointer.context, region) == MMS_OK, "request capture on DOWN");
            if (action == NoProvider) { RejectBegin(1, MMS_E_UNSUPPORTED); return MMS_OK; }
            RejectBegin(3, MMS_E_ARGUMENT);
            RejectBegin(2, MMS_E_NOT_FOUND);
            if (view.flags & MMS_UI_CURVE_FIRST_BLOCKED) {
                RejectBegin(1, MMS_E_UNSUPPORTED);
                return MMS_OK;
            }
            Check(edit.beginDraft(edit.context, region, 1, &draft) == MMS_OK && draft && draft != region,
                  "hit grip receives an independent draft handle");
            RejectBegin(1, MMS_E_CONFLICT);
            return MMS_OK;
        }
        if (action == Cancel) return edit.cancelDraft(edit.context, draft);
        const auto before = updated;
        if (e.kind == MMS_UI_POINTER_MOVE) {
            const MmsUiGeometryPointV1 invalidPoints[]{{NAN, 20}, {5, 128}, {-1, 32}, {20.5, 30}};
            for (const auto& invalid : invalidPoints)
                Check(edit.updateDraft(edit.context, draft, &invalid) == MMS_E_ARGUMENT, "refuse invalid Rate values");
            MmsUiGeometryPointV1 early{32, 71}, final{41, 63};
            Check(edit.updateDraft(edit.context, draft, &early) == MMS_OK &&
                  edit.updateDraft(edit.context, draft, &final) == MMS_OK && updated == before,
                  "MOVE stages only the last value without invoking the provider");
            return MMS_OK;
        }
        Check(e.kind == MMS_UI_POINTER_UP && GetCapture() == window, "UP callback still owns capture");
        Check(edit.commitDraft(edit.context, draft) != MMS_OK, "a prior MOVE cannot authorize UP");
        const MmsUiGeometryPointV1 final{54, 82};
        Check(edit.updateDraft(edit.context, draft, &final) == MMS_OK && updated == before,
              "UP stages the newest value");
        if (action == Omit) return MMS_OK;
        const auto timeline = router.TimelineEditApi(reader);
        Check(timeline.updateDraft(timeline.context, draft, 7) != MMS_OK, "curve handles cannot move timeline keys");
        RejectOtherDraft(timeline, draft, int32_t{14});
        const auto committed = attempts;
        Check(edit.commitDraft(edit.context, draft) == MMS_OK && committed == attempts, "queue one commit");
        if (action == Invalidate) ++map.revision;
        return action == Fail ? MMS_E_FAILED : MMS_OK;
    }
    bool Send(UINT message) {
        return router.Dispatch(window, message, message == WM_LBUTTONUP ? 0 : MK_LBUTTON, MAKELPARAM(28,238), true);
    }
    void Start(Action what) {
        action = what; cancelled = 0;
        const auto previous = draft;
        Check(Read() == MMS_OK && Send(WM_LBUTTONDOWN) && draft != previous, "press gets fresh draft identity");
        Check(router.Active() && GetCapture() == window && created == destroyed + 1, "one provider owns capture");
        MmsResult marker = 991;
        if (previous) Check(edit.readResult(edit.context, previous, &marker) == MMS_E_STALE && marker == 991,
                            "new gesture supersedes only this client's previous result");
        Check(edit.readResult(edit.context, draft, &marker) == MMS_E_BUSY && marker == 991,
              "live result cannot expose a provisional success");
        MmsUiGeometryPointV1 first{};
        Check(edit.readDraft(edit.context, draft, &first) == MMS_OK && SameBytes(first, view.controls[0].value),
              "gesture starts at the actual control");
    }
    MmsResult Outcome() const {
        MmsResult outcome = 991;
        Check(!GetCapture() && !router.Active() && created == destroyed &&
              edit.readResult(edit.context, draft, &outcome) == MMS_OK && outcome != 991,
              "terminal result outlives the released provider and capture");
        return outcome;
    }
};

void CurveDraftContracts() {
    using F = CurveEditFixture;
    F f;
    const auto& api = f.edit;
    const auto denied = f.router.CurveEditApi(f.foreign);
    const auto endpoints = [&](const MmsUiCurveEditApiV1& a, MmsHandle& handle, MmsUiGeometryPointV1& point,
                               MmsResult& result) -> std::array<MmsResult, 6> {
        return {a.beginDraft(a.context, f.region, 1, &handle), a.updateDraft(a.context, f.draft, &point),
                a.commitDraft(a.context, f.draft), a.cancelDraft(a.context, f.draft),
                a.readDraft(a.context, f.draft, &point), a.readResult(a.context, f.draft, &result)};
    };
    Check(!f.Send(WM_LBUTTONDOWN) && !GetCapture(), "read and input services need a separate edit provider");
    f.InstallProvider();
    f.RejectBegin(1, MMS_E_NOT_READY);
    f.action = F::Pass;
    f.map.linked = true;
    f.map.blockedLinks = 1;
    Check(f.Read() == MMS_OK && (f.view.flags & MMS_UI_CURVE_FIRST_BLOCKED) &&
          !(f.view.flags & MMS_UI_CURVE_SECOND_BLOCKED) && !f.Send(WM_LBUTTONDOWN) &&
          !f.created && !GetCapture(), "blocked linked grip remains hittable without starting a draft");
    f.map.linked = false;
    Check(f.Read() == MMS_OK && !(f.view.flags & MMS_UI_CURVE_FIRST_BLOCKED),
          "unlinking makes the same handle editable");
    Check(!f.Send(WM_LBUTTONDOWN) && !f.created && f.Outcome() == MMS_E_CANCELLED,
          "passing a press discards the queued draft without creating a provider");

    f.Start(F::Save);
    MmsHandle handle = 991;
    MmsUiGeometryPointV1 point{76, 21};
    MmsResult result = 993;
    for (auto r : endpoints(denied, handle, point, result))
        Check(r == MMS_E_UNSUPPORTED, "without manifest authorization every draft operation is denied");
    std::array<MmsResult, 6> results{};
    std::thread worker([&] { results = endpoints(api, handle, point, result); });
    worker.join();
    for (auto r : results) Check(r == MMS_E_THREAD, "all draft operations stay on the UI thread");
    for (auto r : endpoints(f.other, handle, point, result))
        Check(r != MMS_OK, "same-ID client cannot read, change or terminate another owner's draft");
    Check(f.other.readResult(f.other.context, f.draft, &result) == MMS_E_STALE &&
          handle == 991 && point.x == 76 && point.y == 21 && result == 993, "failed accesses preserve outputs");
    Check(api.updateDraft(api.context, f.draft, &point) != MMS_OK &&
          api.commitDraft(api.context, f.draft) != MMS_OK && !f.updated && !f.attempts,
          "holding a draft does not authorize writes between callbacks");
    const auto original = f.view;
    Check(f.Send(WM_MOUSEMOVE) && f.updated == 1 && f.painted && !f.attempts &&
          api.readDraft(api.context, f.draft, &point) == MMS_OK && point.x == 40 && point.y == 64 &&
          f.Read() == MMS_OK && SameBytes(f.view, original), "read the applied preview without changing the bound plot");
    Check(f.Send(WM_LBUTTONUP) && f.Outcome() == MMS_OK && f.updated == 2 && f.attempts == 1 &&
          f.published.x == 53 && f.published.y == 83, "final UP value publishes once after the last MOVE");
    const auto committed = f.published;
    Check(api.readDraft(api.context, f.draft, &point) != MMS_OK && point.x == 40 && point.y == 64 &&
          api.commitDraft(api.context, f.draft) != MMS_OK, "terminal draft is neither readable nor reusable");

    for (const auto action : {F::Omit, F::Cancel, F::Fail, F::Invalidate}) {
        f.Start(action);
        f.Send(WM_LBUTTONUP);
        const auto outcome = f.Outcome();
        Check(f.attempts == 1 && (outcome == MMS_E_CANCELLED || (action == F::Invalidate && outcome == MMS_E_STALE)),
              "omission, explicit cancel, failed callback and stale UP all discard the gesture");
    }
    f.Start(F::Save);
    f.Send(WM_MOUSEMOVE);
    f.router.Dispatch(f.window, WM_KEYDOWN, VK_ESCAPE, 0, true);
    Check(f.cancelled == MMS_UI_CANCEL_ESCAPE && f.Outcome() == MMS_E_CANCELLED && f.Send(WM_LBUTTONUP),
          "Escape cancels and consumes the trailing release");
    f.Start(F::Save);
    f.current = false;
    f.router.Validate();
    Check(f.cancelled == MMS_UI_CANCEL_STALE && f.Outcome() != MMS_OK && f.Send(WM_LBUTTONUP),
          "a changed business source cancels even when geometry and controls are unchanged");
    f.current = true;
    f.factoryResult = MMS_E_MEMORY;
    Check(f.Send(WM_LBUTTONDOWN) && f.Outcome() == MMS_E_MEMORY, "report a refused provider without taking capture");
    f.Send(WM_LBUTTONUP);
    f.factoryResult = MMS_OK;
    f.Start(F::Save);
    f.updateResult = MMS_E_STALE;
    f.Send(WM_MOUSEMOVE);
    Check(f.Outcome() == MMS_E_STALE && f.attempts == 1, "an invalidated preview never commits");
    f.Send(WM_LBUTTONUP);
    f.updateResult = MMS_OK;
    f.Start(F::Save);
    f.commitResult = MMS_E_BUSY;
    f.Send(WM_LBUTTONUP);
    Check(f.Outcome() == MMS_E_BUSY && f.attempts == 2 && SameBytes(committed, f.published),
          "queued commit propagates the backend failure without publishing or retrying");
    f.Start(F::Save);
    f.router.Retire(f.reader);
    Check(!f.router.Active() && !GetCapture() && f.created == f.destroyed && f.attempts == 2,
          "retiring the draft owner releases both capture and provider without committing");
    f.NoCallbacks();
}

#include "ui_curve_parameter_contracts.inc"
#include "ui_curve_settings_contracts.inc"
#include "ui_workspace_contract_checks.inc"
#include "ui_selection_contracts.inc"
#include "ui_marquee_contracts.inc"

void PaintOwnershipAndLifetime() {
    PaintFixture f;
    const auto& paint = f.paint;
    const auto other = f.registry.Paint().Api(f.sameNameReader);
    auto invalid = f.publication;
    invalid.entries.front().pixelBounds = false;
    Check(f.registry.Catalog().Publish(invalid) == MMS_E_ARGUMENT, "paint requires exact native pixels");
    invalid = f.publication;
    invalid.entries.front().localSpaceOnly = true;
    Check(f.registry.Catalog().Publish(invalid) == MMS_E_ARGUMENT, "floating local coordinates cannot paint a main client");
    f.item.paintLayer = false;
    f.item.pointerInput = true;
    f.item.state |= MMS_UI_CATALOG_STATE_ENABLED;
    const auto inputOnly = f.Publish();
    f.Reject(inputOnly, MMS_E_UNSUPPORTED);
    f.item.paintLayer = true;
    f.item.pointerInput = false;
    f.item.state &= ~MMS_UI_CATALOG_STATE_ENABLED;
    auto list = f.Publish();
    f.Reject(inputOnly, MMS_E_STALE);
    const auto changes = f.changes;
    const auto revision = f.registry.Revision();
    const auto layer = f.Create(list);
    const MmsUiPaintCommandV1 fill{MMS_UI_PAINT_FILL_RECT, 0xff302010u, 1, 2, 6, 7};
    list.commands = &fill; list.count = 1;
    Check(paint.submit(paint.context, layer, &list) == MMS_OK, "visible non-interactive decoration can paint");
    Check(other.submit(other.context, layer, &list) == MMS_E_ARGUMENT &&
          other.destroyLayer(other.context, layer) == MMS_E_ARGUMENT, "a second client with the same ID cannot change a layer");
    Check(f.registry.WithReadOnlyCallback([&] { return paint.submit(paint.context, layer, &list); }) == MMS_E_BUSY &&
          f.registry.WithReadOnlyCallback([&] { return paint.destroyLayer(paint.context, layer); }) == MMS_E_BUSY,
          "read callbacks cannot mutate retained paint");
    std::array<MmsResult, 4> results{};
    MmsHandle output = 37;
    std::thread worker([&] {
        results = {paint.createLayer(paint.context, &list.target, list.geometryRevision, &output),
                   paint.submit(paint.context, layer, &list), paint.destroyLayer(paint.context, layer),
                   paint.preview(paint.context, layer, &list)};
    });
    worker.join();
    for (auto r : results) Check(r == MMS_E_THREAD, "paint methods require the owning UI thread");
    Check(output == 37 && f.registry.Revision() == revision && f.changes == changes,
          "paint never requests registry layout and refused workers cannot return a layer");

    f.item.leftPx += 3; f.item.rightPx += 3; f.item.bounds.x += 2;
    auto moved = f.Publish();
    f.registry.Paint().Validate();
    Check(SameRef(list.target, moved.target) && list.geometryRevision != moved.geometryRevision &&
          paint.submit(paint.context, layer, &list) == MMS_E_STALE, "reflow rejects the old list even on the same layer");
    list.geometryRevision = moved.geometryRevision;
    Check(paint.submit(paint.context, layer, &list) == MMS_OK, "reflow accepts resubmission with fresh geometry");
    f.registry.Catalog().InvalidateEditorGeometry();
    f.Reject(list, MMS_E_NOT_READY);
    Check(paint.submit(paint.context, layer, &list) == MMS_E_NOT_READY, "unpublished geometry stops painting");
    moved = f.Publish();
    f.Reject(list, MMS_E_STALE);
    f.item.state &= ~MMS_UI_CATALOG_STATE_VISIBLE;
    Check(f.registry.Catalog().Publish(f.publication) == MMS_OK, "hide the paint target");
    f.Reject(moved, MMS_E_NOT_READY);
    f.item.state |= MMS_UI_CATALOG_STATE_VISIBLE | MMS_UI_CATALOG_STATE_ENABLED;
    f.item.pointerInput = true;
    auto live = f.Publish();
    const auto input = f.registry.Input().Api(f.reader);
    MmsUiInputRegionV1 region{Header<MmsUiInputRegionV1>(), live.target, live.geometryRevision, 0, 0, 5, 5, nullptr,
        [](void*, const MmsUiPointerEventV1*, uint32_t*) -> MmsResult { return MMS_OK; }};
    MmsHandle area = 0;
    live.commands = &fill; live.count = 1;
    Check(input.registerRegion(input.context, &region, &area) == MMS_OK && area && area != layer &&
          paint.preview(paint.context, area, &live) == MMS_E_NOT_READY &&
          input.unregisterRegion(input.context, area) == MMS_OK, "holding a real region cannot manufacture a pointer gesture");
    ++f.item.instance;
    const auto replaced = f.Publish();
    f.Reject(live, MMS_E_STALE);
    Check(paint.submit(paint.context, layer, &live) == MMS_E_STALE, "rebuilt target retires the original instance");
    f.refresh.AdvanceProjectEpoch();
    f.Reject(replaced, MMS_E_STALE);
    f.NoCallbacks();
}

void PaintDisplayListContracts() {
    PaintFixture f;
    const auto& paint = f.paint;
    auto list = f.Publish();
    const auto layer = f.Create(list);
    const auto submit = [&](const MmsUiPaintListV1& candidate) {
        return paint.submit(paint.context, layer, &candidate);
    };
    const MmsUiPaintCommandV1 push{MMS_UI_PAINT_PUSH_CLIP, 0, 2, 1, 20, 30};
    const MmsUiPaintCommandV1 pop{MMS_UI_PAINT_POP_CLIP};
    const MmsUiPaintCommandV1 fill{MMS_UI_PAINT_FILL_RECT, 0xff12ab34u, -4, 0, 14, 16};
    const MmsUiPaintCommandV1 line{MMS_UI_PAINT_LINE, 0x804080f0u, 48, 40, -2, -1};
    const MmsUiPaintCommandV1 commands[]{push, fill, line, pop};
    list.commands = commands; list.count = 4;
    Check(submit(list) == MMS_OK, "balanced local clipping allows partially outside fills and reversed lines");
    auto bad = list;
    bad.h.minor = 1;
    Check(submit(bad) == MMS_E_ARGUMENT, "paint list rejects an unsupported header");
    bad = list; bad.reserved = 1;
    Check(submit(bad) == MMS_E_ARGUMENT, "paint list reserved bits must be zero");
    bad = list; bad.commands = nullptr;
    Check(submit(bad) == MMS_E_ARGUMENT, "nonempty paint list requires storage");
    const auto malformed = [&](MmsUiPaintCommandV1 last) {
        const MmsUiPaintCommandV1 pair[]{fill, last};
        auto candidate = list;
        candidate.commands = pair; candidate.count = 2;
        Check(submit(candidate) == MMS_E_ARGUMENT, "invalid trailing command rejects the entire list");
    };
    malformed({999});
    malformed(push);
    malformed(pop);
    auto wrong = fill; wrong.x1 = wrong.x0 - 1; malformed(wrong);
    wrong = line; wrong.y1 = std::numeric_limits<double>::infinity(); malformed(wrong);
    wrong = line; wrong.x0 = std::numeric_limits<double>::quiet_NaN(); malformed(wrong);
    wrong = line; wrong.y0 = std::numeric_limits<double>::max(); malformed(wrong);
    wrong = pop; wrong.x0 = 1; malformed(wrong);
    wrong = push; wrong.rgba = 1; malformed(wrong);
    auto retry = list;
    const MmsUiPaintCommandV1 narrow{MMS_UI_PAINT_FILL_RECT, 0xff123456u, 0, 0, 2, 3};
    retry.count = 1; retry.commands = &narrow;
    allocationFaults = 0; allocationCountdown = 0;
    const auto fault = submit(retry);
    allocationCountdown = -1;
    Check(fault == MMS_E_MEMORY && allocationFaults == 1 && submit(retry) == MMS_OK,
          "failed staging allocation leaves the layer usable for a smaller replacement");
    std::vector<MmsUiPaintCommandV1> deep(MMS_UI_PAINT_MAX_CLIPS, push);
    deep.push_back(fill);
    deep.insert(deep.end(), MMS_UI_PAINT_MAX_CLIPS, pop);
    auto batch = list;
    batch.commands = deep.data(); batch.count = uint32_t(deep.size());
    Check(submit(batch) == MMS_OK, "maximum balanced clip depth");
    deep.insert(deep.begin(), push); deep.push_back(pop);
    batch.commands = deep.data(); batch.count = uint32_t(deep.size());
    Check(submit(batch) != MMS_OK, "an additional balanced clip exceeds the stack limit");
    std::vector<MmsUiPaintCommandV1> many(MMS_UI_PAINT_MAX_COMMANDS + 1, fill);
    batch.commands = many.data(); batch.count = MMS_UI_PAINT_MAX_COMMANDS;
    Check(submit(batch) == MMS_OK, "maximum command count fits on one layer");
    ++batch.count;
    Check(submit(batch) != MMS_OK, "a list cannot exceed the command budget");
    const MmsUiPaintCommandV1 full{MMS_UI_PAINT_FILL_RECT, 0x7f231221u, -100, -100, 200, 200};
    std::fill(many.begin(), many.end(), full);
    batch.count = MMS_UI_PAINT_MAX_COMMANDS;
    Check(submit(batch) == MMS_E_MEMORY, "overdraw budget rejects extreme work on a small target");
    const MmsUiPaintCommandV1 distant{MMS_UI_PAINT_LINE, 0x7f231221u, -1000000, 12, 1000000, 15};
    retry.commands = &distant;
    Check(submit(retry) == MMS_OK, "distant line endpoints only step across visible pixels");
    list.commands = nullptr; list.count = 0;
    Check(submit(list) == MMS_OK, "a zero-command submission clears the layer");
    for (unsigned n = 1; n < 16; ++n) f.Create(list);
    f.Reject(list, MMS_E_MEMORY);
    Check(paint.destroyLayer(paint.context, layer) == MMS_OK &&
          paint.destroyLayer(paint.context, layer) == MMS_E_NOT_FOUND, "destroy consumes its layer handle exactly once");
    const auto last = f.Create(list);
    Check(last != layer, "reclaimed quota does not revive the old handle");
    f.registry.Paint().Retire(f.reader);
    f.registry.Paint().Retire(f.reader);
    Check(paint.destroyLayer(paint.context, last) == MMS_E_NOT_FOUND, "idempotent retirement revokes every live layer");
    f.reader.stopping = true;
    f.Reject(list, MMS_E_NOT_READY);
    f.NoCallbacks();
}

void CapabilitiesAnchorsAndOriginalHandles() {
    Fixture empty(false); auto caps = OutputMarker<MmsUiCatalogCapabilitiesV1>(); caps.reserved = 0;
    Check(empty.api.getCapabilities(empty.api.context, &caps) == MMS_OK && caps.h.size == sizeof(caps) &&
        caps.supportedScopes == kAllScopes && caps.maxEntries == 16384 && caps.maxLeasesPerPlugin == 16 && caps.maxLeasesGlobal == 128 &&
        caps.maxSnapshotBytes == 8ull * 1024 * 1024 && caps.maxRetainedBytesPerPlugin == 16ull * 1024 * 1024 &&
        caps.maxRetainedBytesGlobal == 64ull * 1024 * 1024 && !caps.reserved, "public catalog capabilities expose the frozen finite count/byte budgets");
    auto initial = empty.Acquire(MMS_UI_CATALOG_REGISTRY); auto old = empty.Legacy();
    Check(initial.elements.count == 6 && !initial.registrations.count && old.elements.count == 6 && !old.commands.count && !old.properties.count,
        "fresh catalog and unchanged legacy snapshot contain exactly the original six anchors");
    Check(initial.registryRevision == empty.registry.Revision() && initial.projectEpoch == empty.refresh.ProjectEpoch() &&
        (initial.coverageFlags & MMS_UI_CATALOG_REGISTRY_COMPLETE), "registry and project identities come from their original stores");
    for (const char* id : kAnchors) {
        const auto* e = Find(initial, id); Check(e && e->origin == MMS_UI_CATALOG_HOST_ANCHOR && e->scope == MMS_UI_CATALOG_REGISTRY &&
            e->element == empty.registry.elements.at(id).handle && e->descriptionGeneration == empty.registry.elements.at(id).desc.generation &&
            e->target.element == e->element && e->target.projectEpoch == initial.projectEpoch && !e->target.instanceGeneration &&
            e->knownFields == MMS_UI_CATALOG_LABEL && !e->state && !e->reserved,
            "each host anchor reuses the original registration handle and is honestly unmaterialized");
    }
    empty.ui.releaseSnapshot(empty.ui.context, old.handle); empty.Release(initial); empty.NoCallbacks();

    Fixture f; auto snapshot = f.Acquire(MMS_UI_CATALOG_REGISTRY); auto legacy = f.Legacy();
    Check(snapshot.elements.count == 10 && snapshot.registrations.count == 2 && legacy.elements.count == 10,
        "catalog includes all registered elements and both registration descriptions, without replacing V1 schemas");
    const auto* button = Find(snapshot, "example.catalog.button"); const auto* input = Find(snapshot, "example.catalog.input");
    Check(button && input && button->element == f.button && input->element == f.input && button->origin == MMS_UI_CATALOG_REGISTERED &&
        input->origin == MMS_UI_CATALOG_REGISTERED && Str(button->commandId) == "example.catalog.command" &&
        Str(input->propertyId) == "example.catalog.property" && button->descriptionGeneration == f.registry.elements.at("example.catalog.button").desc.generation,
        "catalog elements retain the exact original command/property associations and description generations");
    const auto* command = Registration(snapshot, f.command); const auto* property = Registration(snapshot, f.property);
    Check(command && property && command->kind == MMS_UI_CATALOG_COMMAND && property->kind == MMS_UI_CATALOG_PROPERTY &&
        command->flags == MMS_COMMAND_INVOKE_ONLY && property->flags == MMS_PROPERTY_READ_ONLY &&
        Str(command->id) == "example.catalog.command" && Str(property->id) == "example.catalog.property" &&
        Str(command->label) == "Original command" && Str(property->label) == "Original property",
        "registration catalog uses original handles, labels and flags rather than exporting callback descriptors");
    Check(button->knownFields == MMS_UI_CATALOG_LABEL && input->knownFields == MMS_UI_CATALOG_LABEL &&
        !button->state && !input->state && !button->target.instanceGeneration && button->role == MMS_UI_CATALOG_ROLE_BUTTON && input->role == MMS_UI_CATALOG_ROLE_INPUT,
        "unqueried provider/command state and unmaterialized geometry stay unknown");
    auto emptyLabel = f.registry.elements.at("example.catalog.input").desc; emptyLabel.label = {};
    Check(f.ui.updateElement(f.ui.context, f.input, &emptyLabel) == MMS_OK, "update the original description to an intentionally empty label");
    auto emptySnapshot = f.Acquire(MMS_UI_CATALOG_REGISTRY); const auto* emptyInput = Find(emptySnapshot, "example.catalog.input");
    Check(emptyInput && emptyInput->knownFields == MMS_UI_CATALOG_LABEL && !emptyInput->label.bytes && Str(input->label) == "Original input",
        "known empty registered labels differ from unknown native labels while an old leased label stays immutable"); f.Release(emptySnapshot);
    f.ui.releaseSnapshot(f.ui.context, legacy.handle); f.Release(snapshot); f.NoCallbacks();
}

void NativeMetadataScopesAndAliasing() {
    Fixture f;
    std::map<std::string, UiRegistry::Geometry> originalGeometry;
    for (const auto& [id, element] : f.registry.elements) if (element.desc.capabilities & MMS_UI_LAYOUT)
        originalGeometry.emplace(id, UiRegistry::Geometry{0, float(originalGeometry.size()) * 24, 180, 20, true, false});
    Check(!originalGeometry.empty() && f.registry.PublishGeometry(originalGeometry, f.registry.Revision()),
        "publish every original layout-capable registration's geometry before testing catalog isolation");
    auto layoutApi = f.registry.LayoutApi(f.owner); MmsUiLayoutSnapshotV1 baselineLayout{}; baselineLayout.h = Header<MmsUiLayoutSnapshotV1>();
    Check(layoutApi.acquireSnapshot(layoutApi.context, &baselineLayout) == MMS_OK && baselineLayout.items.count == originalGeometry.size(),
        "original layout snapshot is ready with its complete real published geometry before catalog publication");
    const auto baselineGeometryRevision = baselineLayout.geometryRevision;
    layoutApi.releaseSnapshot(layoutApi.context, baselineLayout.handle);
    const auto beforeRevision = f.registry.Revision(), beforePreferences = f.registry.PreferencesRevision();
    const auto preferences = f.registry.ExportPreferences(); const auto changes = f.changes;
    const auto original = f.registry.elements.at("example.catalog.button").desc;
    auto publication = Publication();
    HostUiCatalogEntry alias = Native("example.catalog.button", 0); alias.reuseElement = f.button; alias.ordinal = 23;
    alias.knownFields &= ~(MMS_UI_CATALOG_PRESENTATION | MMS_UI_CATALOG_BOUNDS); alias.bounds = {};
    alias.label = "Published alias caption"; publication.entries.push_back(alias);
    auto unknown = Native("mms.catalog.unknown", 0); unknown.label.clear(); unknown.knownFields = 0; unknown.state = 0; unknown.bounds = {};
    unknown.role = MMS_UI_CATALOG_ROLE_UNKNOWN; unknown.ordinal = 99; publication.entries.push_back(unknown);
    Check(f.registry.Catalog().Publish(publication) == MMS_OK, "publish a complete native metadata candidate with an original-element alias");
    auto snapshot = f.Acquire(); auto onlyRegistry = f.Acquire(MMS_UI_CATALOG_REGISTRY);
    auto onlyMenu = f.Acquire(MMS_UI_CATALOG_MAIN_MENU); auto onlyControls = f.Acquire(MMS_UI_CATALOG_MAIN_CONTROLS);
    const auto* control = Find(snapshot, "mms.catalog.control"); const auto* menu = Find(snapshot, "mms.catalog.menu.item");
    const auto* aliasEntry = Find(snapshot, "example.catalog.button"); const auto* unknownEntry = Find(snapshot, "mms.catalog.unknown");
    Check(control && control->origin == MMS_UI_CATALOG_NATIVE_OBSERVATION && control->kind == MMS_UI_BUTTON &&
        control->role == MMS_UI_CATALOG_ROLE_BUTTON && control->scope == MMS_UI_CATALOG_MAIN_CONTROLS && control->knownFields == kAllKnown &&
        control->state == (MMS_UI_CATALOG_STATE_VISIBLE | MMS_UI_CATALOG_STATE_CHECKED) && control->ordinal == 17 &&
        SameBytes(control->bounds, publication.entries[0].bounds) && control->target.element == control->element &&
        control->target.instanceGeneration == 701 && control->target.projectEpoch == snapshot.projectEpoch,
        "native observation preserves explicit false enabled state, checked/visible bits, DIP bounds, role, ordinal and instance");
    Check(menu && menu->role == MMS_UI_CATALOG_ROLE_MENU_ITEM && Str(menu->parentId) == "mms.catalog.menu" && menu->ordinal == 4 &&
        !(menu->knownFields & MMS_UI_CATALOG_BOUNDS), "native menu hierarchy and ordering do not invent HWND client bounds");
    Check(unknownEntry && !unknownEntry->knownFields && !unknownEntry->state && !unknownEntry->target.instanceGeneration &&
        !unknownEntry->label.bytes, "unknown label/state/presentation fields remain distinguishable from known empty/false values");
    Check(aliasEntry && aliasEntry->element == f.button && aliasEntry->origin == MMS_UI_CATALOG_REGISTERED &&
        !aliasEntry->target.instanceGeneration && aliasEntry->target.projectEpoch == snapshot.projectEpoch && aliasEntry->ordinal == 23 && aliasEntry->scope ==
        (MMS_UI_CATALOG_REGISTRY | MMS_UI_CATALOG_MAIN_CONTROLS) && Str(aliasEntry->label) == "Published alias caption" &&
        aliasEntry->knownFields == alias.knownFields && aliasEntry->state == alias.state,
        "host alias contributes published metadata to exactly the original registered element");
    Check(snapshot.elements.count == 14 && onlyRegistry.elements.count == 10 && onlyMenu.elements.count == 2 && onlyControls.elements.count == 3 &&
        !onlyMenu.registrations.count && !onlyControls.registrations.count,
        "scope filtering includes each matching element once and registry descriptions only when requested");
    Check(Find(onlyRegistry, "example.catalog.button") && !Find(onlyRegistry, "mms.catalog.control") &&
        Find(onlyControls, "example.catalog.button") && !Find(onlyControls, "example.catalog.input") && !Find(onlyMenu, "mms.catalog.control"),
        "an alias belongs to registry and its declared observed scope without exposing unrelated entries");
    Check(snapshot.availableScopes == kAllScopes && snapshot.coverageFlags == publication.coverageFlags,
        "native available scopes and explicit incomplete coverage are published without claiming unseen UI");
    const auto& after = f.registry.elements.at("example.catalog.button").desc;
    Check(SameBytes(original, after) && Str(after.label) == "Original button" && f.registry.Revision() == beforeRevision &&
        f.registry.PreferencesRevision() == beforePreferences && f.registry.ExportPreferences() == preferences && f.changes == changes,
        "aliasing neither replaces registered descriptions nor edits preferences, revision or Changed notifications");
    auto legacy = f.Legacy(); Check(legacy.elements.count == 10, "legacy V1 snapshot excludes every nativeObserved record");
    for (uint64_t i = 0; i < legacy.elements.count; ++i) Check(Str(Record<MmsUiElementV1>(legacy.elements, i).id).rfind("mms.catalog.", 0) != 0,
        "native directory-only observations never become legacy plugin UI entries");
    MmsUiLayoutSnapshotV1 layout{}; layout.h = Header<MmsUiLayoutSnapshotV1>();
    Check(layoutApi.acquireSnapshot(layoutApi.context, &layout) == MMS_OK && layout.items.count == originalGeometry.size() &&
        layout.uiRevision == beforeRevision && layout.geometryRevision == baselineGeometryRevision,
        "original layout geometry remains ready, complete and unchanged after metadata publication");
    for (uint64_t i = 0; i < layout.items.count; ++i) Check(Str(Record<MmsUiLayoutItemV1>(layout.items, i).elementId).rfind("mms.catalog.", 0) != 0,
        "native observations never enter the plugin layout snapshot");
    layoutApi.releaseSnapshot(layoutApi.context, layout.handle); f.ui.releaseSnapshot(f.ui.context, legacy.handle);
    f.Release(snapshot); f.Release(onlyRegistry); f.Release(onlyMenu); f.Release(onlyControls); f.NoCallbacks();

    auto emptyLabelPublication = publication;
    auto& emptyAlias = emptyLabelPublication.entries[3];
    Check(emptyAlias.reuseElement == f.button, "label boundary operates on the original registered button alias");
    emptyAlias.knownFields |= MMS_UI_CATALOG_LABEL; emptyAlias.label.clear();
    Check(f.registry.Catalog().Publish(emptyLabelPublication) == MMS_OK, "publish an explicitly known empty alias label");
    auto emptyLabelSnapshot = f.Acquire(); const auto* emptyAliasEntry = Find(emptyLabelSnapshot, "example.catalog.button");
    Check(emptyAliasEntry && (emptyAliasEntry->knownFields & MMS_UI_CATALOG_LABEL) && !emptyAliasEntry->label.bytes &&
        emptyAliasEntry->element == f.button && Str(f.registry.elements.at("example.catalog.button").desc.label) == "Original button",
        "the LABEL bit makes an empty alias caption override the catalog while preserving the original registered label");
    const auto emptyDigest = Digest(emptyLabelSnapshot);
    auto unknownLabelPublication = emptyLabelPublication;
    unknownLabelPublication.entries[3].knownFields &= ~MMS_UI_CATALOG_LABEL;
    Check(f.registry.Catalog().Publish(unknownLabelPublication) == MMS_OK, "publish the same empty alias bytes with LABEL explicitly unknown");
    auto fallbackSnapshot = f.Acquire(); const auto* fallbackEntry = Find(fallbackSnapshot, "example.catalog.button");
    Check(fallbackEntry && fallbackEntry->element == f.button && Str(fallbackEntry->label) == "Original button" &&
        Digest(emptyLabelSnapshot) == emptyDigest && !emptyAliasEntry->label.bytes &&
        SameBytes(f.registry.elements.at("example.catalog.button").desc, original) && f.registry.Revision() == beforeRevision &&
        f.registry.PreferencesRevision() == beforePreferences && f.changes == changes,
        "unknown alias LABEL falls back to the original description; publication distinguishes unknown from known empty without changing old leases or registry state");
    f.Release(fallbackSnapshot); f.Release(emptyLabelSnapshot); f.NoCallbacks();
}

void CachedTargetsAndUnrelatedSubtree() {
    Fixture f; f.Materialize(); const auto target = f.Target(f.button); const auto ticket = f.Subtree(); const auto pending = f.Ticket(ticket);
    const auto revision = f.registry.Revision(), preferences = f.registry.PreferencesRevision(); const auto changes = f.changes;
    auto before = f.Acquire(MMS_UI_CATALOG_REGISTRY); const auto* entry = Find(before, "example.catalog.button");
    Check(entry && SameRef(entry->target, target.target) && (entry->knownFields & (MMS_UI_CATALOG_PRESENTATION | MMS_UI_CATALOG_BOUNDS)) ==
        (MMS_UI_CATALOG_PRESENTATION | MMS_UI_CATALOG_BOUNDS) && entry->bounds.x == 20 && entry->bounds.y == 30 &&
        entry->bounds.width == 100 && entry->bounds.height == 25 && Str(entry->label) == "Original button",
        "registered target uses the original cached refresh reference/coordinates and does not read native window text");
    auto publication = Publication();
    auto alias = Native("example.catalog.button", 0); alias.reuseElement = f.button; alias.knownFields = MMS_UI_CATALOG_LABEL;
    alias.label = "Observed materialized alias"; alias.state = 0; alias.bounds = {}; publication.entries.push_back(alias);
    Check(f.registry.Catalog().Publish(publication) == MMS_OK, "publish observations while unrelated subtree ticket is accepted");
    Check(SameBytes(f.Ticket(ticket), pending) && f.registry.Revision() == revision && f.registry.PreferencesRevision() == preferences && f.changes == changes,
        "catalog-only publication neither invalidates accepted subtree work nor publishes a different refresh topology");
    auto resolved = EntryMarker(); MmsHandle lease = 0;
    Check(f.api.resolveElement(f.api.context, &target.target, &resolved, &lease) == MMS_OK && lease &&
        resolved.element == f.button && SameRef(resolved.target, target.target) && Str(resolved.label) == "Observed materialized alias" &&
        (resolved.knownFields & (MMS_UI_CATALOG_PRESENTATION | MMS_UI_CATALOG_BOUNDS)) == (MMS_UI_CATALOG_PRESENTATION | MMS_UI_CATALOG_BOUNDS) &&
        resolved.bounds.x == 20 && resolved.bounds.y == 30 && resolved.bounds.width == 100 && resolved.bounds.height == 25,
        "alias resolve keeps the exact original cached target/geometry instead of inventing a second presentation identity");
    Check(f.api.releaseSnapshot(f.api.context, lease) == MMS_OK, "resolve lease shares the ordinary snapshot release path");
    f.NoCallbacks(); f.refresh.Drain(); const auto done = f.Ticket(ticket);
    Check(done.status == MMS_UI_REFRESH_COMPLETED && done.result == MMS_OK && done.completedKinds == MMS_UI_REFRESH_REPAINT,
        "unrelated previously accepted subtree still completes through its original queue after catalog publication");
    f.NoCallbacks(); f.Release(before);
    // The two catalog revisions describe the registry and native observation
    // publications, not a complete change token for the separately published
    // refresh cache. Do not call Catalog.Publish or edit a description here.
    auto oldCache = f.Acquire(MMS_UI_CATALOG_REGISTRY); const auto cacheDigest = Digest(oldCache);
    const auto* oldCachedEntry = Find(oldCache, "example.catalog.button"); Check(oldCachedEntry, "registered target is present before a refresh-cache-only publication");
    const auto oldCachedRef = oldCachedEntry->target;
    f.presentations[1].instance += 1000;
    f.presentations[1].x = 27.5f; f.presentations[1].y = 38.25f; f.presentations[1].width = 123.5f; f.presentations[1].height = 29.75f;
    f.refresh.SyncTargets(f.presentations);
    const auto refreshedTarget = f.Target(f.button);
    auto newCache = f.Acquire(MMS_UI_CATALOG_REGISTRY); const auto* newCachedEntry = Find(newCache, "example.catalog.button");
    Check(newCachedEntry && newCache.revision == oldCache.revision && newCache.registryRevision == oldCache.registryRevision &&
        newCache.projectEpoch == oldCache.projectEpoch && SameRef(newCachedEntry->target, refreshedTarget.target) &&
        !SameRef(newCachedEntry->target, oldCachedRef) && newCachedEntry->bounds.x == 27.5f && newCachedEntry->bounds.y == 38.25f &&
        newCachedEntry->bounds.width == 123.5f && newCachedEntry->bounds.height == 29.75f &&
        oldCachedEntry->bounds.x == 20 && oldCachedEntry->bounds.y == 30 && Digest(oldCache) == cacheDigest &&
        f.registry.Revision() == revision && f.registry.PreferencesRevision() == preferences && f.changes == changes,
        "pure catalog reads reflect new cached presentation/geometry with both publication revisions unchanged and old lease bytes intact");
    auto staleCacheEntry = EntryMarker(); const auto staleCacheBefore = staleCacheEntry; MmsHandle cacheLease = 876543;
    Check(f.api.resolveElement(f.api.context, &oldCachedRef, &staleCacheEntry, &cacheLease) == MMS_E_STALE &&
        SameBytes(staleCacheEntry, staleCacheBefore) && cacheLease == 876543,
        "cache-only instance replacement invalidates the exact old ref even when neither catalog revision advances");
    Check(f.api.resolveElement(f.api.context, &refreshedTarget.target, &staleCacheEntry, &cacheLease) == MMS_OK &&
        SameRef(staleCacheEntry.target, refreshedTarget.target) && staleCacheEntry.bounds.x == 27.5f && staleCacheEntry.bounds.width == 123.5f,
        "resolve reads the new original cache identity and geometry without requiring a native metadata publication");
    Check(f.api.releaseSnapshot(f.api.context, cacheLease) == MMS_OK, "release cache-only resolve lease");
    auto repeatedCache = f.Acquire(MMS_UI_CATALOG_REGISTRY);
    Check(repeatedCache.revision == newCache.revision && repeatedCache.registryRevision == newCache.registryRevision && Digest(repeatedCache) == Digest(newCache),
        "repeated acquire and resolve do not manufacture metadata revisions as a side effect of observing changed cache state");
    f.Release(repeatedCache); f.Release(newCache); f.Release(oldCache); f.NoCallbacks();
    f.refresh.SuspendTargets(); auto suspended = f.Acquire(MMS_UI_CATALOG_REGISTRY); const auto* s = Find(suspended, "example.catalog.button");
    Check(s && !s->target.instanceGeneration && !(s->knownFields & (MMS_UI_CATALOG_PRESENTATION | MMS_UI_CATALOG_BOUNDS)),
        "suspended cached registry target reports no live presentation instead of retaining obsolete geometry");
    auto untouched = EntryMarker(); const auto copy = untouched; MmsHandle out = 0x12345678;
    Check(f.api.resolveElement(f.api.context, &refreshedTarget.target, &untouched, &out) == MMS_E_STALE && SameBytes(untouched, copy) && out == 0x12345678,
        "an old presentation reference cannot resolve after suspension and leaves both outputs untouched");
    f.Release(suspended); f.NoCallbacks();
}

void LeaseThreadStoppingAndRetirement() {
    Fixture f; auto publication = Publication(); Check(f.registry.Catalog().Publish(publication) == MMS_OK, "publish retained native snapshot baseline");
    auto held = f.Acquire(); const auto digest = Digest(held); const auto* current = Find(held, "mms.catalog.control"); Check(current, "find current native target");
    const auto reference = current->target;
    Check(f.registry.Catalog().HasLeases(f.reader) && f.registry.HasLeases(f.reader) && !f.registry.Catalog().HasLeases(f.sameNameReader),
        "catalog leases participate in unload protection with exact UiClient pointer ownership");
    auto foreign = f.registry.Catalog().Api(f.foreign); auto alias = f.registry.Catalog().Api(f.sameNameReader);
    Check(foreign.releaseSnapshot(foreign.context, held.handle) != MMS_OK && alias.releaseSnapshot(alias.context, held.handle) != MMS_OK && Digest(held) == digest,
        "foreign clients and a different client with the same textual ID cannot release another owner's immutable memory");
    MmsResult workerCaps = MMS_OK, workerAcquire = MMS_OK, workerResolve = MMS_OK, workerRelease = MMS_OK;
    auto caps = OutputMarker<MmsUiCatalogCapabilitiesV1>(); caps.reserved = 0; const auto capsBefore = caps;
    auto acquired = SnapshotMarker(); const auto acquiredBefore = acquired; auto resolved = EntryMarker(); const auto resolvedBefore = resolved;
    MmsHandle resolvedLease = 999; uint64_t workerDigest = 0;
    std::thread worker([&] {
        workerDigest = Digest(held);
        workerCaps = f.api.getCapabilities(f.api.context, &caps);
        workerAcquire = f.api.acquireSnapshot(f.api.context, kAllScopes, &acquired);
        workerResolve = f.api.resolveElement(f.api.context, &reference, &resolved, &resolvedLease);
        workerRelease = f.api.releaseSnapshot(f.api.context, held.handle);
    }); worker.join();
    Check(workerDigest == digest && workerCaps == MMS_E_THREAD && workerAcquire == MMS_E_THREAD && workerResolve == MMS_E_THREAD && workerRelease == MMS_E_THREAD &&
        SameBytes(caps, capsBefore) && SameBytes(acquired, acquiredBefore) && SameBytes(resolved, resolvedBefore) && resolvedLease == 999,
        "workers can read leased memory but cannot call any catalog method or consume a lease");
    publication.entries[0].label = "New publication"; publication.entries[0].instance = 711;
    Check(f.registry.Catalog().Publish(publication) == MMS_OK && Digest(held) == digest, "new publication never overwrites a previous snapshot arena");
    f.registry.Catalog().RetireInstance(711);
    auto stale = EntryMarker(); const auto staleBefore = stale; MmsHandle lease = 987;
    Check(f.api.resolveElement(f.api.context, &reference, &stale, &lease) == MMS_E_STALE && SameBytes(stale, staleBefore) && lease == 987,
        "retired/replaced native presentation references resolve STALE without acquiring a hidden lease");
    publication.entries[0].instance = 721; Check(f.registry.Catalog().Publish(publication) == MMS_OK, "rebuild native presentation after retirement");
    auto rebuilt = f.Acquire(); const auto* rebuiltEntry = Find(rebuilt, "mms.catalog.control");
    Check(rebuiltEntry && rebuiltEntry->target.instanceGeneration == 721 && !SameRef(rebuiltEntry->target, reference),
        "rebuilt observed target has the new exact presentation identity"); f.Release(rebuilt);
    f.registry.Catalog().Suspend(); Check(Digest(held) == digest, "suspending the catalog does not destroy leased metadata");
    Check(f.api.resolveElement(f.api.context, &reference, &stale, &lease) == MMS_E_STALE && SameBytes(stale, staleBefore) && lease == 987,
        "old reference remains stale while native publication is suspended");
    Check(f.registry.Catalog().Publish(publication) == MMS_OK, "republish after suspension");
    auto epochSnapshot = f.Acquire(); const auto* epochEntry = Find(epochSnapshot, "mms.catalog.control");
    Check(epochEntry, "republished native entry is present before advancing the actual project epoch"); const auto epochRef = epochEntry->target; f.Release(epochSnapshot);
    const auto epoch = f.refresh.ProjectEpoch(); f.refresh.AdvanceProjectEpoch();
    Check(f.refresh.ProjectEpoch() != epoch && f.api.resolveElement(f.api.context, &epochRef, &stale, &lease) == MMS_E_STALE &&
        SameBytes(stale, staleBefore) && lease == 987 && Digest(held) == digest, "original project epoch advance invalidates resolves while old memory remains readable");
    f.registry.Retire(f.owner); Check(Digest(held) == digest, "unregistering all provider elements does not release another plugin's catalog snapshot");
    f.reader.stopping = true;
    Check(f.api.acquireSnapshot(f.api.context, kAllScopes, &acquired) == MMS_E_NOT_READY && SameBytes(acquired, acquiredBefore) &&
        f.api.resolveElement(f.api.context, &epochRef, &stale, &lease) == MMS_E_NOT_READY && SameBytes(stale, staleBefore) && lease == 987,
        "stopping client cannot acquire a snapshot or resolve another new lease");
    workerDigest = 0; std::thread after([&] { workerDigest = Digest(held); }); after.join(); Check(workerDigest == digest, "held memory remains worker-readable after publish/retire/suspend/epoch/unregister/stop");
    f.Release(held); Check(!f.registry.Catalog().HasLeases(f.reader) && !f.registry.HasLeases(f.reader), "UI-thread release remains available during stop and clears unload protection");
    Check(f.api.releaseSnapshot(f.api.context, held.handle) != MMS_OK, "double release cannot consume another lease"); f.NoCallbacks();
}

void RegisteredAncestorLifecycle() {
    for (bool layoutGroup : {false, true}) {
        Fixture f(false);
        const char* parentId = layoutGroup ? "example.catalog.layout.parent" : "example.catalog.menu.parent";
        const char* branchId = layoutGroup ? "mms.catalog.layout.branch" : "mms.catalog.menu.branch";
        const char* leafId = layoutGroup ? "mms.catalog.layout.branch.leaf" : "mms.catalog.menu.branch.leaf";
        const char* realChildId = layoutGroup ? "example.catalog.layout.child" : "example.catalog.menu.child";
        const auto createParent = [&]() -> MmsHandle {
            if (!layoutGroup) {
                auto parent = f.Element(parentId, "mms.menu.plugins", MMS_UI_MENU);
                parent.capabilities = MMS_UI_CONTAINER | MMS_UI_HIDE; parent.label = S("Registered menu ancestor");
                MmsHandle handle = 0;
                Check(f.ui.registerElement(f.ui.context, &parent, &handle) == MMS_OK && handle,
                    "create original registered plugin-menu ancestor through the public UI registration path");
                return handle;
            }
            MmsHandle transaction = 0;
            Check(f.ui.beginLayout(f.ui.context, f.registry.Revision(), &transaction) == MMS_OK,
                "begin actual layout-group creation transaction");
            MmsLayoutOpV1 op{}; op.h = Header<MmsLayoutOpV1>(); op.operation = MMS_LAYOUT_CREATE_GROUP;
            op.elementId = S(parentId); op.parentId = S("mms.toolbar.main.extensions"); op.value.groupLabel = S("Created layout ancestor");
            Check(f.ui.applyLayout(f.ui.context, transaction, &op) == MMS_OK && f.ui.commitLayout(f.ui.context, transaction) == MMS_OK,
                "create a real preference-backed layout group instead of substituting a registered group");
            const auto& record = f.registry.elements.at(parentId);
            Check(record.layoutGroup && !record.nativeObserved && record.handle, "created ancestor has an original layout-group identity");
            return record.handle;
        };
        const auto removeParent = [&](MmsHandle handle) -> MmsResult {
            if (!layoutGroup) return f.ui.unregisterItem(f.ui.context, handle);
            MmsHandle transaction = 0;
            Check(f.ui.beginLayout(f.ui.context, f.registry.Revision(), &transaction) == MMS_OK,
                "begin real layout REMOVE_GROUP transaction");
            MmsLayoutOpV1 op{}; op.h = Header<MmsLayoutOpV1>(); op.operation = MMS_LAYOUT_REMOVE_GROUP;
            op.elementId = S(parentId); op.expectedGeneration = f.registry.elements.at(parentId).desc.generation;
            Check(f.ui.applyLayout(f.ui.context, transaction, &op) == MMS_OK, "stage REMOVE_GROUP with the current original description generation");
            return f.ui.commitLayout(f.ui.context, transaction);
        };

        const auto parentHandle = createParent();
        auto command = f.Command("example.catalog.lifecycle.command"); MmsHandle commandHandle = 0;
        Check(f.ui.registerCommand(f.ui.context, &command, &commandHandle) == MMS_OK && commandHandle,
            "register actual command for the real-child BUSY control");
        auto realChild = f.Element(realChildId, parentId, layoutGroup ? MMS_UI_BUTTON : MMS_UI_MENU_ITEM);
        if (!layoutGroup) realChild.capabilities = MMS_UI_HIDE;
        realChild.commandId = command.info.id; realChild.label = S("Actual registered child"); MmsHandle realChildHandle = 0;
        Check(f.ui.registerElement(f.ui.context, &realChild, &realChildHandle) == MMS_OK && realChildHandle,
            "register real child under the original ancestor before adding directory-only observations");

        HostUiCatalogPublication publication; const auto scope = layoutGroup ? MMS_UI_CATALOG_MAIN_CONTROLS : MMS_UI_CATALOG_MAIN_MENU;
        publication.availableScopes = MMS_UI_CATALOG_REGISTRY | scope;
        publication.coverageFlags = MMS_UI_CATALOG_REGISTRY_COMPLETE | MMS_UI_CATALOG_INCOMPLETE_NATIVE |
            (layoutGroup ? MMS_UI_CATALOG_DECLARED_CONTROLS : MMS_UI_CATALOG_MATERIALIZED_MENU);
        auto branch = Native(branchId, layoutGroup ? 881 : 871, scope); branch.parentId = parentId;
        branch.kind = layoutGroup ? MMS_UI_GROUP : MMS_UI_MENU;
        branch.role = layoutGroup ? MMS_UI_CATALOG_ROLE_UNKNOWN : MMS_UI_CATALOG_ROLE_MENU;
        auto leaf = Native(leafId, layoutGroup ? 882 : 872, scope); leaf.parentId = branchId;
        if (!layoutGroup) {
            branch.knownFields &= ~MMS_UI_CATALOG_BOUNDS; branch.bounds = {};
            leaf.kind = MMS_UI_MENU_ITEM; leaf.role = MMS_UI_CATALOG_ROLE_MENU_ITEM;
            leaf.knownFields &= ~MMS_UI_CATALOG_BOUNDS; leaf.bounds = {};
        }
        publication.entries = {branch, leaf};
        Check(f.registry.Catalog().Publish(publication) == MMS_OK, "publish a two-level native observation branch rooted in the exact original registered ancestor");
        auto held = f.Acquire(); const auto digest = Digest(held);
        const auto* observedBranch = Find(held, branchId); const auto* observedLeaf = Find(held, leafId);
        Check(observedBranch && observedLeaf && Str(observedBranch->parentId) == parentId && Str(observedLeaf->parentId) == branchId,
            "directory initially contains both native levels and their declared ancestor chain");
        const std::array<MmsUiTargetRefV1, 2> oldRefs{observedBranch->target, observedLeaf->target};
        const auto beforeBlocked = f.registry.Revision(), beforePreferences = f.registry.PreferencesRevision();
        const auto preferences = f.registry.ExportPreferences();
        Check(removeParent(parentHandle) == MMS_E_BUSY && f.registry.elements.at(parentId).handle == parentHandle &&
            f.registry.Revision() == beforeBlocked && f.registry.PreferencesRevision() == beforePreferences &&
            f.registry.ExportPreferences() == preferences && Digest(held) == digest,
            "a genuine registered child still prevents parent removal atomically; native observations do not weaken that ownership guard");
        Check(f.ui.unregisterItem(f.ui.context, realChildHandle) == MMS_OK, "remove only the genuine registered child before testing observation-only ancestry");
        auto stillAttached = f.Acquire();
        Check(Find(stillAttached, branchId) && Find(stillAttached, leafId),
            "removing an unrelated real sibling does not invalidate a native branch whose original parent handle still exists"); f.Release(stillAttached);
        Check(removeParent(parentHandle) == MMS_OK && !f.registry.elements.count(parentId),
            "ordinary Remove and layout REMOVE_GROUP both succeed when remaining children are directory-only observations");
        const auto checkOrphaned = [&]() {
            auto fresh = f.Acquire();
            Check(!Find(fresh, branchId) && !Find(fresh, leafId) && Digest(held) == digest,
                "new snapshots omit the entire native branch after losing its original ancestor identity while old leased records remain readable");
            f.Release(fresh);
            for (const auto& ref : oldRefs) {
                auto out = EntryMarker(); const auto untouched = out; MmsHandle lease = 456789;
                Check(f.api.resolveElement(f.api.context, &ref, &out, &lease) == MMS_E_STALE && SameBytes(out, untouched) && lease == 456789,
                    "every old target in a multi-level orphaned native chain is STALE with unchanged outputs");
            }
        };
        checkOrphaned();
        const auto rebuiltHandle = createParent();
        Check(rebuiltHandle != parentHandle && f.registry.elements.at(parentId).handle == rebuiltHandle,
            "same textual parent ID is recreated with a distinct original identity");
        checkOrphaned();
        // Only a fresh trusted host observation can bind to the new ancestor.
        // An ordinary registry mutation or matching ID is never that signal.
        publication.entries[0].instance += 100; publication.entries[1].instance += 100;
        Check(f.registry.Catalog().Publish(publication) == MMS_OK, "explicit fresh host publication may observe the recreated ancestor's new instance chain");
        auto republished = f.Acquire(); const auto* newBranch = Find(republished, branchId); const auto* newLeaf = Find(republished, leafId);
        Check(newBranch && newLeaf && newBranch->target.instanceGeneration == publication.entries[0].instance &&
            newLeaf->target.instanceGeneration == publication.entries[1].instance && Digest(held) == digest,
            "fresh publication restores the whole new branch without changing the retired snapshot's original identity bytes");
        for (const auto& ref : oldRefs) {
            auto out = EntryMarker(); const auto untouched = out; MmsHandle lease = 123789;
            Check(f.api.resolveElement(f.api.context, &ref, &out, &lease) == MMS_E_STALE && SameBytes(out, untouched) && lease == 123789,
                "old presentation references cannot resolve even after the same IDs are explicitly observed again");
        }
        f.Release(republished); f.Release(held); f.NoCallbacks();
    }
}

void EffectiveAliasParentCycle() {
    Fixture f;
    // A's real registered description remains A -> toolbar. The valid control
    // candidate publishes B -> A and aliases A -> toolbar. Changing only the
    // alias parent to B creates an effective metadata cycle invisible in the
    // original registration graph: A -> B -> A.
    auto publication = Publication();
    auto branch = Native("mms.catalog.cycle.branch", 1981); branch.parentId = "example.catalog.group";
    branch.kind = MMS_UI_GROUP; branch.role = MMS_UI_CATALOG_ROLE_UNKNOWN;
    auto alias = Native("example.catalog.group", 0); alias.reuseElement = f.group;
    alias.parentId = "mms.toolbar.main.extensions"; alias.kind = MMS_UI_GROUP; alias.role = MMS_UI_CATALOG_ROLE_UNKNOWN;
    alias.knownFields = MMS_UI_CATALOG_LABEL; alias.label = "Observed registered ancestor"; alias.bounds = {}; alias.state = 0;
    publication.entries.push_back(branch); publication.entries.push_back(alias);
    Check(f.registry.Catalog().Publish(publication) == MMS_OK, "publish an acyclic alias/native graph whose registered ancestor retains its original description");
    auto held = f.Acquire(); const auto digest = Digest(held);
    const auto revision = f.registry.Revision(), preferences = f.registry.PreferencesRevision(); const auto changes = f.changes;
    const auto original = f.registry.elements.at("example.catalog.group").desc; const auto count = f.registry.elements.size();
    Check(Find(held, "mms.catalog.cycle.branch") && Find(held, "example.catalog.group") &&
        Str(original.parentId) == "mms.toolbar.main.extensions", "valid control establishes both actual metadata edges before testing the cycle");
    publication.entries.back().parentId = "mms.catalog.cycle.branch";
    Check(f.registry.Catalog().Publish(publication) == MMS_E_ARGUMENT, "effective alias A to native B to A cycle is rejected even though registered A still points at a normal anchor");
    auto current = f.Acquire();
    Check(current.revision == held.revision && current.registryRevision == held.registryRevision && Digest(current) == digest && Digest(held) == digest &&
        f.registry.Revision() == revision && f.registry.PreferencesRevision() == preferences && f.changes == changes &&
        f.registry.elements.size() == count && SameBytes(f.registry.elements.at("example.catalog.group").desc, original),
        "cycle rejection preserves the complete old directory, leased strings, registered descriptions, preferences and both source revisions");
    f.Release(current); f.Release(held); f.NoCallbacks();
}

void ProtocolValidationAndNativeReadOnlyBoundary() {
    Fixture f; auto publication = Publication(); Check(f.registry.Catalog().Publish(publication) == MMS_OK, "publish native read-only identities");
    auto snapshot = f.Acquire(); const auto digest = Digest(snapshot); const auto* observed = Find(snapshot, "mms.catalog.control"); Check(observed, "native entry exists for permission checks");
    const auto ref = observed->target;
    for (uint32_t scopes : {0u, 8u, kAllScopes | 0x80000000u}) {
        auto output = SnapshotMarker(); const auto before = output;
        Check(f.api.acquireSnapshot(f.api.context, scopes, &output) == MMS_E_ARGUMENT && SameBytes(output, before), "scope zero and unknown bits are rejected before allocating or changing output");
    }
    for (unsigned bad = 0; bad < 4; ++bad) {
        auto output = SnapshotMarker(); if (bad == 0) --output.h.size; else if (bad == 1) output.h.major = 2; else if (bad == 2) output.h.minor = 1; else output.reserved = 1;
        const auto before = output; Check(f.api.acquireSnapshot(f.api.context, kAllScopes, &output) != MMS_OK && SameBytes(output, before), "bad snapshot headers and reserved fields are rejected atomically");
        auto caps = OutputMarker<MmsUiCatalogCapabilitiesV1>(); caps.reserved = 0;
        if (bad == 0) --caps.h.size; else if (bad == 1) caps.h.major = 2; else if (bad == 2) caps.h.minor = 1; else caps.reserved = 1;
        const auto oldCaps = caps; Check(f.api.getCapabilities(f.api.context, &caps) != MMS_OK && SameBytes(caps, oldCaps), "bad capability headers and reserved fields leave every output byte unchanged");
    }
    Check(f.api.getCapabilities(f.api.context, nullptr) == MMS_E_ARGUMENT && f.api.acquireSnapshot(f.api.context, kAllScopes, nullptr) == MMS_E_ARGUMENT,
        "null output pointers are refused");
    for (unsigned change = 0; change < 7; ++change) {
        auto expected = ref;
        if (change == 0) --expected.h.size; else if (change == 1) expected.h.major = 2; else if (change == 2) expected.h.minor = 1;
        else if (change == 3) ++expected.element; else if (change == 4) ++expected.instanceGeneration; else if (change == 5) ++expected.projectEpoch; else expected.element = 0;
        auto out = EntryMarker(); const auto before = out; MmsHandle lease = 765;
        Check(f.api.resolveElement(f.api.context, &expected, &out, &lease) != MMS_OK && SameBytes(out, before) && lease == 765,
            "resolve checks the complete header and exact original element/instance/project identity without partial output");
    }
    auto out = EntryMarker(); const auto outBefore = out; MmsHandle lease = 765;
    Check(f.api.resolveElement(f.api.context, nullptr, &out, &lease) == MMS_E_ARGUMENT && SameBytes(out, outBefore) && lease == 765 &&
        f.api.resolveElement(f.api.context, &ref, nullptr, &lease) == MMS_E_ARGUMENT && lease == 765 &&
        f.api.resolveElement(f.api.context, &ref, &out, nullptr) == MMS_E_ARGUMENT && SameBytes(out, outBefore), "resolve validates all pointer arguments before acquiring anything");
    // Even a UiClient carrying the textual host ID gains no mutation authority
    // over observed controls. This exercises record-level protection, not just
    // the ordinary plugin namespace check.
    UiClient host{&f.registry, "mms"}, namespaceOwner{&f.registry, "mms.catalog"}; auto hostApi = f.registry.Api(host); auto namespaceApi = f.registry.Api(namespaceOwner);
    const auto revision = f.registry.Revision(), preferences = f.registry.PreferencesRevision(); const auto savedPreferences = f.registry.ExportPreferences();
    const auto native = f.registry.elements.at("mms.catalog.control").desc;
    auto replacement = native; replacement.label = S("Must not change");
    Check(hostApi.updateElement(hostApi.context, observed->element, &replacement) != MMS_OK && hostApi.unregisterItem(hostApi.context, observed->element) != MMS_OK,
        "read-only observed element cannot be replaced or unregistered through the ordinary UI API");
    auto child = f.Element("example.catalog.forbidden", "mms.catalog.menu", MMS_UI_GROUP); child.capabilities |= MMS_UI_CONTAINER;
    MmsHandle untouched = 98765; Check(f.ui.registerElement(f.ui.context, &child, &untouched) != MMS_OK && untouched == 98765,
        "an observed native menu is not a plugin mount even when its visible role is a container");
    child.id = S("mms.catalog.injected"); child.ownerPlugin = Text(namespaceOwner.id); child.parentId = S("mms.toolbar.main.extensions");
    Check(namespaceApi.registerElement(namespaceApi.context, &child, &untouched) != MMS_OK && untouched == 98765, "plugins cannot claim the trusted native observation namespace");
    auto layout = f.registry.LayoutApi(host); MmsUiLayoutHintsV1 hints{}; hints.h = Header<MmsUiLayoutHintsV1>(); hints.flow = MMS_FLOW_ROW;
    Check(layout.setDefaultHints(layout.context, native.id, &hints) != MMS_OK, "layout hints cannot mutate an observed native control");
    for (uint32_t operation : {MMS_LAYOUT_VISIBLE, MMS_LAYOUT_MOVE, MMS_LAYOUT_RESTORE, MMS_LAYOUT_SIZE}) {
        MmsHandle transaction = 0; Check(hostApi.beginLayout(hostApi.context, f.registry.Revision(), &transaction) == MMS_OK, "begin a real UI layout transaction to verify read-only rejection");
        MmsLayoutOpV1 op{}; op.h = Header<MmsLayoutOpV1>(); op.operation = operation; op.elementId = native.id;
        op.expectedGeneration = native.generation; op.parentId = S("mms.toolbar.main.extensions");
        if (operation == MMS_LAYOUT_VISIBLE) op.value.visible = 0;
        if (operation == MMS_LAYOUT_SIZE) { op.value.size.width = 90; op.value.size.height = 20; }
        const auto staged = hostApi.applyLayout(hostApi.context, transaction, &op);
        if (staged == MMS_OK) Check(hostApi.commitLayout(hostApi.context, transaction) != MMS_OK, "observed native targets cannot commit hide/move/restore/resize operations");
        else hostApi.cancelLayout(hostApi.context, transaction);
    }
    Check(f.registry.Revision() == revision && f.registry.PreferencesRevision() == preferences && f.registry.ExportPreferences() == savedPreferences &&
        SameBytes(f.registry.elements.at("mms.catalog.control").desc, native) && Digest(snapshot) == digest,
        "all rejected native mutations preserve original registry, preferences and prior snapshot memory");
    f.Release(snapshot); f.NoCallbacks();
}

void InvalidPublicationsAreAtomic() {
    Fixture f; auto publication = Publication(); Check(f.registry.Catalog().Publish(publication) == MMS_OK, "publish original candidate for failure atomicity");
    auto old = f.Acquire(); const auto oldDigest = Digest(old); const auto revision = f.registry.Revision(), preferences = f.registry.PreferencesRevision();
    const auto elements = f.registry.elements.size(); const auto changes = f.changes;
    for (unsigned bad = 0; bad < 15; ++bad) {
        auto next = publication; auto& entry = next.entries[0];
        switch (bad) {
        case 0: entry.id = "outside.native.namespace"; break;
        case 1: entry.id = "mms.catalog.invalid id"; break;
        case 2: entry.label = std::string("bad\0label", 9); break;
        case 3: entry.label = std::string("\xc0\xaf", 2); break;
        case 4: entry.label.assign(65537, 'x'); break;
        case 5: entry.knownFields |= 0x80000000u; break;
        case 6: entry.state |= 0x80000000u; break;
        case 7: entry.scope = 0; break;
        case 8: entry.scope = 0x80000000u; break;
        case 9: next.availableScopes |= 0x80000000u; break;
        case 10: next.coverageFlags |= 0x80000000u; break;
        case 11: next.entries.push_back(entry); break;
        case 12: entry.reuseElement = f.command; break;
        case 13: { auto alias = Native("example.catalog.button", 901); alias.reuseElement = f.button;
            alias.knownFields = MMS_UI_CATALOG_LABEL; alias.state = 0; alias.bounds = {}; next.entries.push_back(alias); break; }
        case 14: { auto alias = Native("example.catalog.button", 0); alias.reuseElement = f.button;
            alias.knownFields = MMS_UI_CATALOG_LABEL | MMS_UI_CATALOG_PRESENTATION; alias.state = 0; alias.bounds = {}; next.entries.push_back(alias); break; }
        }
        Check(f.registry.Catalog().Publish(next) != MMS_OK, "malformed trusted publication is rejected as a whole");
        auto now = f.Acquire(); Check(now.revision == old.revision && Digest(now) == oldDigest && Digest(old) == oldDigest &&
            f.registry.Revision() == revision && f.registry.PreferencesRevision() == preferences && f.registry.elements.size() == elements && f.changes == changes,
            "invalid publication never changes metadata revision, observed records, preferences, callback count or earlier immutable memory"); f.Release(now);
    }
    auto valid = publication; valid.entries[0].label.assign(65536, 'z');
    Check(f.registry.Catalog().Publish(valid) == MMS_OK, "a native metadata label of exactly 65536 valid non-NUL UTF-8 bytes is legal");
    std::fill(valid.entries[0].label.begin(), valid.entries[0].label.end(), 'q'); auto copied = f.Acquire();
    const auto* entry = Find(copied, "mms.catalog.control"); Check(entry && entry->label.bytes == 65536 && entry->label.data[0] == 'z' && entry->label.data[65535] == 'z',
        "publication owns its text independently of later changes in the adapter's input vector");
    f.Release(copied); f.Release(old); f.NoCallbacks();
}

void RecoverableAllocationFaults() {
    Fixture f; auto publication = Publication(); Check(f.registry.Catalog().Publish(publication) == MMS_OK, "publish baseline before actual global-new failure injection");
    auto old = f.Acquire(); const auto baseline = Digest(old), revision = f.registry.Revision(), preferences = f.registry.PreferencesRevision();
    unsigned acquisitionFailures = 0; bool acquiredCompletely = false;
    for (long fail = 0; fail < 1024; ++fail) {
        auto out = SnapshotMarker(); const auto untouched = out; allocationFaults = 0; allocationCountdown = fail;
        const auto result = f.api.acquireSnapshot(f.api.context, kAllScopes, &out); allocationCountdown = -1;
        if (result == MMS_OK) { Check(!allocationFaults && Digest(out) == baseline, "uninjected acquisition reaches the complete old metadata image"); f.Release(out); acquiredCompletely = true; break; }
        Check(result == MMS_E_MEMORY && allocationFaults == 1 && SameBytes(out, untouched) && Digest(old) == baseline,
            "every real acquisition allocation failure returns MEMORY with untouched output and live old lease");
        Check(f.registry.Revision() == revision && f.registry.PreferencesRevision() == preferences, "failed snapshot preparation cannot edit registry or user layout state"); ++acquisitionFailures;
    }
    Check(acquiredCompletely && acquisitionFailures > 2, "allocation sweep covers actual snapshot arena/record/lease preparation and eventually succeeds");
    auto next = publication; next.entries[0].id = "mms.catalog.replacement"; next.entries[0].label = "Candidate text"; next.entries[0].instance = 811;
    unsigned publicationFailures = 0; bool publishedCompletely = false;
    for (long fail = 0; fail < 2048; ++fail) {
        allocationFaults = 0; allocationCountdown = fail; const auto result = f.registry.Catalog().Publish(next); allocationCountdown = -1;
        if (result == MMS_OK) { Check(!allocationFaults, "complete publication succeeds only after the selected allocation fault lies beyond actual preparation"); publishedCompletely = true; break; }
        Check(result == MMS_E_MEMORY && allocationFaults == 1 && Digest(old) == baseline, "every real publication allocation refusal preserves old immutable memory");
        auto current = f.Acquire(); Check(current.revision == old.revision && Digest(current) == baseline &&
            f.registry.elements.count("mms.catalog.control") == 1 && !f.registry.elements.count("mms.catalog.replacement") &&
            f.registry.Revision() == revision && f.registry.PreferencesRevision() == preferences,
            "failed whole-candidate preparation never installs partial observations or advances either source revision"); f.Release(current); ++publicationFailures;
    }
    Check(publishedCompletely && publicationFailures > 2, "publication allocation sweep covers real candidate preparation before an atomic successful swap");
    auto updated = f.Acquire(); Check(updated.revision != old.revision && Find(updated, "mms.catalog.replacement") && !Find(updated, "mms.catalog.control") &&
        Digest(old) == baseline, "successful publication installs the entire replacement while the prior snapshot remains valid"); f.Release(updated); f.Release(old);
    std::array<MmsUiCatalogSnapshotV1, 16> all{};
    for (auto& lease : all) lease = f.Acquire();
    auto refused = SnapshotMarker(); const auto unchanged = refused;
    Check(f.api.acquireSnapshot(f.api.context, kAllScopes, &refused) != MMS_OK && SameBytes(refused, unchanged),
        "failed acquisition/publication sweeps did not leak any of the sixteen allowed lease slots");
    for (const auto& lease : all) f.Release(lease); Check(!f.registry.Catalog().HasLeases(f.reader), "all failed candidate reservations and successful leases are reclaimable"); f.NoCallbacks();
}

void CountAndLeaseQuotas() {
    Fixture f(false); std::array<UiClient, 9> owners{}; std::array<MmsUiCatalogApiV1, 9> apis{};
    std::array<std::array<MmsUiCatalogSnapshotV1, 16>, 8> held{};
    for (unsigned i = 0; i < owners.size(); ++i) { owners[i].registry = &f.registry; owners[i].id = "example.quota." + std::to_string(i); apis[i] = f.registry.Catalog().Api(owners[i]); }
    for (unsigned owner = 0; owner < held.size(); ++owner) {
        for (auto& snapshot : held[owner]) { snapshot.h = Header<MmsUiCatalogSnapshotV1>(); Check(apis[owner].acquireSnapshot(apis[owner].context, MMS_UI_CATALOG_REGISTRY, &snapshot) == MMS_OK,
            "every owner can retain sixteen small snapshots up to the global count limit"); }
        auto extra = SnapshotMarker(); const auto before = extra;
        Check(apis[owner].acquireSnapshot(apis[owner].context, MMS_UI_CATALOG_REGISTRY, &extra) != MMS_OK && SameBytes(extra, before), "seventeenth same-owner lease refuses without consuming another global slot");
    }
    auto extra = SnapshotMarker(); const auto untouched = extra;
    Check(apis[8].acquireSnapshot(apis[8].context, MMS_UI_CATALOG_REGISTRY, &extra) != MMS_OK && SameBytes(extra, untouched), "global 129th lease is rejected even for a fresh owner");
    Check(apis[0].releaseSnapshot(apis[0].context, held[0][0].handle) == MMS_OK, "release exactly one global lease reservation"); held[0][0].handle = 0;
    Check(apis[8].acquireSnapshot(apis[8].context, MMS_UI_CATALOG_REGISTRY, &extra) == MMS_OK && extra.handle, "released count capacity is immediately reusable by another owner");
    Check(apis[8].releaseSnapshot(apis[8].context, extra.handle) == MMS_OK, "release recovered global capacity");
    for (unsigned owner = 0; owner < held.size(); ++owner) for (auto& lease : held[owner]) if (lease.handle)
        Check(apis[owner].releaseSnapshot(apis[owner].context, lease.handle) == MMS_OK, "release each real global lease exactly once");

    // Exercise the shared entry count through real registrations, not direct
    // map injection: six anchors + command registrations consume the same cap.
    std::vector<MmsHandle> commands; commands.reserve(16379);
    for (unsigned i = 0; i < 16378; ++i) {
        const auto id = "example.catalog.command." + std::to_string(i); auto command = f.Command(id.c_str()); MmsHandle handle = 0;
        Check(f.ui.registerCommand(f.ui.context, &command, &handle) == MMS_OK && handle, "register real command toward the joint catalog entry budget"); commands.push_back(handle);
    }
    auto maximum = f.Acquire(MMS_UI_CATALOG_REGISTRY); Check(maximum.elements.count + maximum.registrations.count == 16384,
        "maximum snapshot counts elements and command/property registration descriptions together"); const auto digest = Digest(maximum);
    const auto id = std::string("example.catalog.one_too_many"); auto command = f.Command(id.c_str()); MmsHandle handle = 0;
    Check(f.ui.registerCommand(f.ui.context, &command, &handle) == MMS_OK, "old registration API is independent of catalog capacity");
    auto rejected = SnapshotMarker(); const auto before = rejected;
    Check(f.api.acquireSnapshot(f.api.context, MMS_UI_CATALOG_REGISTRY, &rejected) != MMS_OK && SameBytes(rejected, before) && Digest(maximum) == digest,
        "catalog cannot silently truncate the 16385th combined entry and keeps the original snapshot valid");
    Check(f.ui.unregisterItem(f.ui.context, handle) == MMS_OK, "remove the extra real registration");
    auto recovered = f.Acquire(MMS_UI_CATALOG_REGISTRY); Check(recovered.elements.count + recovered.registrations.count == 16384,
        "entry budget refusal leaves no permanent reservation after the real cause is removed"); f.Release(recovered); f.Release(maximum); f.NoCallbacks();
}

void ActualSnapshotByteBudgets() {
    Fixture f(false); HostUiCatalogPublication large; large.availableScopes = MMS_UI_CATALOG_MAIN_CONTROLS;
    large.entries.reserve(120);
    for (unsigned i = 0; i < 120; ++i) {
        auto entry = Native("mms.catalog.large", 1000 + i); entry.id += "." + std::to_string(i); entry.label.assign(65536, char('a' + i % 26));
        entry.label.replace(0, std::to_string(i).size(), std::to_string(i));
        large.entries.push_back(std::move(entry));
    }
    Check(f.registry.Catalog().Publish(large) == MMS_OK, "120 maximum-length labels fit a complete snapshot including records and storage capacity");
    auto old = f.Acquire(MMS_UI_CATALOG_MAIN_CONTROLS); const auto digest = Digest(old); Check(old.elements.count == 120, "large catalog never truncates native metadata");
    // Unlike the 1500-node work-limit case, this input has only 7140 ancestor
    // links in total. Its already admitted text leaves insufficient room for
    // the retained parent-proof vectors, reaching storage admission before the
    // approximately 103k-step global parent-walk bound. Input creation is O(N).
    constexpr uint64_t chainRows = 120, chainLinks = chainRows * (chainRows - 1) / 2;
    static_assert(chainLinks == 7140 && chainLinks * 2 < 100000, "both complete parent walks stay below the independent work quota");
    const auto* oldFirst = Find(old, large.entries.front().id); Check(oldFirst, "large baseline has a resolvable original native target");
    const auto oldTarget = oldFirst->target;
    const auto originalRegistryRevision = f.registry.Revision(), originalPreferencesRevision = f.registry.PreferencesRevision();
    const auto originalPreferences = f.registry.ExportPreferences(); const auto originalChanges = f.changes; const auto originalElements = f.registry.elements.size();
    auto storageHeavy = large;
    for (std::size_t i = 1; i < storageHeavy.entries.size(); ++i) storageHeavy.entries[i].parentId = storageHeavy.entries[i - 1].id;
    Check(f.registry.Catalog().Publish(storageHeavy) == MMS_E_MEMORY,
        "120-node valid chain with already admitted maximum labels exceeds text-plus-ancestor storage before the independent parent-work quota");
    auto afterStorageRefusal = f.Acquire(MMS_UI_CATALOG_MAIN_CONTROLS);
    Check(afterStorageRefusal.revision == old.revision && afterStorageRefusal.registryRevision == old.registryRevision &&
        Digest(afterStorageRefusal) == digest && Digest(old) == digest && f.registry.Revision() == originalRegistryRevision &&
        f.registry.PreferencesRevision() == originalPreferencesRevision && f.registry.ExportPreferences() == originalPreferences &&
        f.changes == originalChanges && f.registry.elements.size() == originalElements,
        "ancestor storage refusal preserves both source revisions, every old entry and label, registry identity, preferences and the held snapshot");
    f.Release(afterStorageRefusal);
    auto resolved = EntryMarker(); MmsHandle resolvedLease = 0;
    Check(f.api.resolveElement(f.api.context, &oldTarget, &resolved, &resolvedLease) == MMS_OK && resolvedLease &&
        SameRef(resolved.target, oldTarget) && Str(resolved.id) == large.entries.front().id && Str(resolved.label) == large.entries.front().label,
        "storage-only admission refusal leaves the original exact target resolvable with its complete maximum-length label");
    Check(f.api.releaseSnapshot(f.api.context, resolvedLease) == MMS_OK, "release old target lease after parent-storage refusal");
    Check(f.registry.Catalog().Publish(large) == MMS_OK, "original flat large publication succeeds after rejecting only its chained storage-heavy copy");
    auto recoveredStorage = f.Acquire(MMS_UI_CATALOG_MAIN_CONTROLS);
    // A successful explicit republication may advance its publication token;
    // the complete entry image and registry/epoch tokens remain identical.
    auto recoveredImage = recoveredStorage; recoveredImage.revision = old.revision;
    Check(Digest(recoveredImage) == digest && Digest(old) == digest && f.registry.Revision() == originalRegistryRevision &&
        f.registry.PreferencesRevision() == originalPreferencesRevision && f.registry.ExportPreferences() == originalPreferences &&
        f.changes == originalChanges && f.registry.elements.size() == originalElements,
        "flat publication recovery retains the exact former targets, parentless entries and label bytes without leaked parent proofs or registry changes");
    f.Release(recoveredStorage);
    // The byte-quota cases below compare complete snapshots, including the
    // native publication token established by the successful recovery above.
    f.Release(old); old = f.Acquire(MMS_UI_CATALOG_MAIN_CONTROLS); const auto quotaDigest = Digest(old);
    auto second = f.Acquire(MMS_UI_CATALOG_MAIN_CONTROLS); auto denied = SnapshotMarker(); const auto unchanged = denied;
    Check(f.api.acquireSnapshot(f.api.context, MMS_UI_CATALOG_MAIN_CONTROLS, &denied) != MMS_OK && SameBytes(denied, unchanged) && Digest(old) == quotaDigest,
        "two near-eight-MiB leases fit sixteen MiB, while a third is rejected before its sixteenth handle slot");
    f.Release(second); auto replacement = f.Acquire(MMS_UI_CATALOG_MAIN_CONTROLS); Check(Digest(replacement) == quotaDigest, "releasing a large snapshot returns its actual retained byte reservation"); f.Release(replacement);
    auto over = large;
    for (unsigned i = 120; i < 129; ++i) { auto entry = over.entries.front(); entry.id = "mms.catalog.large." + std::to_string(i); entry.instance = 1000 + i;
        entry.label.replace(0, std::to_string(i).size(), std::to_string(i)); over.entries.push_back(std::move(entry)); }
    Check(f.registry.Catalog().Publish(over) != MMS_OK && Digest(old) == quotaDigest, "over-eight-MiB native publication cannot replace the previous whole directory");
    auto after = f.Acquire(MMS_UI_CATALOG_MAIN_CONTROLS); Check(after.revision == old.revision && Digest(after) == quotaDigest,
        "oversized publication retains all previous entries and revision rather than a partial prefix"); f.Release(after); f.Release(old);
    std::array<UiClient, 9> clients{}; std::array<MmsUiCatalogApiV1, 9> apis{}; std::array<MmsUiCatalogSnapshotV1, 9> leases{};
    for (unsigned i = 0; i < clients.size(); ++i) { clients[i].registry = &f.registry; clients[i].id = "example.bytequota." + std::to_string(i); apis[i] = f.registry.Catalog().Api(clients[i]); }
    for (unsigned i = 0; i < 8; ++i) { leases[i].h = Header<MmsUiCatalogSnapshotV1>(); Check(apis[i].acquireSnapshot(apis[i].context, MMS_UI_CATALOG_MAIN_CONTROLS, &leases[i]) == MMS_OK,
        "eight different owners can retain one complete large snapshot under the global sixty-four-MiB budget"); }
    denied = SnapshotMarker(); const auto globalUnchanged = denied;
    Check(apis[8].acquireSnapshot(apis[8].context, MMS_UI_CATALOG_MAIN_CONTROLS, &denied) != MMS_OK && SameBytes(denied, globalUnchanged),
        "global byte capacity rejects a ninth large lease with only eight global handles active");
    Check(apis[0].releaseSnapshot(apis[0].context, leases[0].handle) == MMS_OK, "release global retained bytes from their exact owner"); leases[0].handle = 0;
    leases[8].h = Header<MmsUiCatalogSnapshotV1>(); Check(apis[8].acquireSnapshot(apis[8].context, MMS_UI_CATALOG_MAIN_CONTROLS, &leases[8]) == MMS_OK,
        "global byte reservations recover after release without republishing or restarting");
    for (unsigned i = 0; i < leases.size(); ++i) if (leases[i].handle)
        Check(apis[i].releaseSnapshot(apis[i].context, leases[i].handle) == MMS_OK, "release large snapshot backing stores and owner/global budget charges");
    f.NoCallbacks();
}

void DeepAncestorBudgetIsAtomic() {
    Fixture f; const auto shallow = Publication();
    Check(f.registry.Catalog().Publish(shallow) == MMS_OK, "publish shallow baseline before bounded ancestor-storage admission");
    auto held = f.Acquire(); const auto digest = Digest(held); const auto* oldControl = Find(held, "mms.catalog.control");
    Check(oldControl, "shallow baseline contains its original native target"); const auto originalTarget = oldControl->target;
    const auto revision = f.registry.Revision(), preferences = f.registry.PreferencesRevision();
    const auto preferencesText = f.registry.ExportPreferences(); const auto changes = f.changes; const auto elementCount = f.registry.elements.size();
    HostUiCatalogPublication deep; deep.availableScopes = MMS_UI_CATALOG_REGISTRY | MMS_UI_CATALOG_MAIN_CONTROLS;
    deep.coverageFlags = MMS_UI_CATALOG_REGISTRY_COMPLETE | MMS_UI_CATALOG_DECLARED_CONTROLS | MMS_UI_CATALOG_INCOMPLETE_NATIVE;
    constexpr unsigned count = 1500;
    static_assert(uint64_t(count) * (count - 1) / 2 * sizeof(MmsHandle) > 8ull * 1024 * 1024,
        "even handle-only per-entry ancestor retention exceeds the complete publication budget");
    deep.entries.reserve(count); std::string parent;
    for (unsigned i = 0; i < count; ++i) {
        // Each ID has constant-sized depth-independent text. Only the direct
        // parent is supplied, so this test constructs O(N) input rather than
        // manufacturing an O(N squared) ancestor fixture of its own.
        const auto id = "mms.catalog.deep." + std::to_string(i);
        auto entry = Native(id.c_str(), 10000 + i); entry.parentId = parent;
        entry.kind = MMS_UI_GROUP; entry.role = MMS_UI_CATALOG_ROLE_UNKNOWN;
        entry.knownFields = MMS_UI_CATALOG_LABEL | MMS_UI_CATALOG_VISIBLE | MMS_UI_CATALOG_BOUNDS | MMS_UI_CATALOG_PRESENTATION;
        entry.state = MMS_UI_CATALOG_STATE_VISIBLE; entry.bounds = {0, 0, 1, 1}; entry.ordinal = i;
        deep.entries.push_back(std::move(entry)); parent = id;
    }
    Check(f.registry.Catalog().Publish(deep) == MMS_E_MEMORY,
        "valid deep parent graph refuses MEMORY when text plus retained ancestor proofs exceed eight MiB");
    auto current = f.Acquire();
    Check(current.revision == held.revision && current.registryRevision == held.registryRevision && Digest(current) == digest && Digest(held) == digest &&
        f.registry.Revision() == revision && f.registry.PreferencesRevision() == preferences && f.registry.ExportPreferences() == preferencesText &&
        f.changes == changes && f.registry.elements.size() == elementCount && !f.registry.elements.count("mms.catalog.deep.0"),
        "ancestor budget refusal installs no deep prefix and preserves old metadata, original registry, user preferences and held lease bytes");
    f.Release(current);
    auto resolved = EntryMarker(); MmsHandle lease = 0;
    Check(f.api.resolveElement(f.api.context, &originalTarget, &resolved, &lease) == MMS_OK && lease &&
        SameRef(resolved.target, originalTarget) && Str(resolved.id) == "mms.catalog.control" && Str(resolved.label) == "Published native metadata",
        "failed deep-graph preparation does not retire or replace the previous exact native target");
    Check(f.api.releaseSnapshot(f.api.context, lease) == MMS_OK, "release original target lease after ancestor admission refusal");
    Check(f.registry.Catalog().Publish(shallow) == MMS_OK, "shallow host publication succeeds after oversized ancestor candidate is discarded");
    auto recovered = f.Acquire(); const auto* recoveredControl = Find(recovered, "mms.catalog.control");
    Check(recoveredControl && SameRef(recoveredControl->target, originalTarget) && !Find(recovered, "mms.catalog.deep.0") && Digest(held) == digest &&
        f.registry.Revision() == revision && f.registry.PreferencesRevision() == preferences && f.changes == changes,
        "budget recovery leaves no poisoned publication reservation, deep branch or stale replacement identity");
    f.Release(recovered); f.Release(held); f.NoCallbacks();
}

void NativeSemanticAssociationsAndRevisionStability() {
    Fixture f;
    auto publication = Publication();
    for (auto& entry : publication.entries) {
        if (entry.id == "mms.catalog.control") {
            entry.commandId = "mms.command.timeline.play";
            entry.propertyId = "mms.property.light.color.r";
        }
    }
    Check(f.registry.Catalog().Publish(publication) == MMS_OK,
        "publish native observation with valid command and property semantics");
    auto held = f.Acquire();
    const auto digest = Digest(held);
    const auto* control = Find(held, "mms.catalog.control");
    Check(control && Str(control->commandId) == "mms.command.timeline.play" &&
        Str(control->propertyId) == "mms.property.light.color.r",
        "native observation projects commandId and propertyId into catalog entries");
    auto resolved = EntryMarker(); MmsHandle lease = 0;
    Check(f.api.resolveElement(f.api.context, &control->target, &resolved, &lease) == MMS_OK && lease &&
        Str(resolved.commandId) == "mms.command.timeline.play" &&
        Str(resolved.propertyId) == "mms.property.light.color.r",
        "resolveElement returns leased native commandId and propertyId");
    Check(f.api.releaseSnapshot(f.api.context, lease) == MMS_OK, "release semantic resolve lease");

    // Republishing identical semantic metadata must not advance catalog revision.
    Check(f.registry.Catalog().Publish(publication) == MMS_OK, "republish identical semantic metadata");
    auto same = f.Acquire();
    Check(same.revision == held.revision && Digest(same) == digest,
        "unchanged native semantic metadata keeps catalog revision stable");
    f.Release(same);

    // Invalid commandId/propertyId and alias semantic overrides must fail atomically.
    auto badCommand = publication;
    for (auto& entry : badCommand.entries) if (entry.id == "mms.catalog.control") entry.commandId = "Bad Command!";
    Check(f.registry.Catalog().Publish(badCommand) == MMS_E_ARGUMENT, "reject invalid native commandId");
    auto badProperty = publication;
    for (auto& entry : badProperty.entries) if (entry.id == "mms.catalog.control") entry.propertyId = "Bad Property!";
    Check(f.registry.Catalog().Publish(badProperty) == MMS_E_ARGUMENT, "reject invalid native propertyId");
    auto badAlias = publication;
    HostUiCatalogEntry aliasEntry;
    aliasEntry.id = "example.catalog.menu";
    aliasEntry.reuseElement = f.menu;
    aliasEntry.parentId = "mms.catalog.menu";
    aliasEntry.label = "Alias";
    aliasEntry.commandId = "mms.command.timeline.play";
    aliasEntry.kind = MMS_UI_MENU_ITEM;
    aliasEntry.role = MMS_UI_CATALOG_ROLE_MENU_ITEM;
    aliasEntry.scope = MMS_UI_CATALOG_MAIN_MENU;
    aliasEntry.knownFields = MMS_UI_CATALOG_LABEL | MMS_UI_CATALOG_ENABLED | MMS_UI_CATALOG_VISIBLE;
    aliasEntry.state = MMS_UI_CATALOG_STATE_ENABLED | MMS_UI_CATALOG_STATE_VISIBLE;
    badAlias.entries.push_back(std::move(aliasEntry));
    Check(f.registry.Catalog().Publish(badAlias) == MMS_E_ARGUMENT, "reject alias semantic override");
    auto afterInvalid = f.Acquire();
    Check(afterInvalid.revision == held.revision && Digest(afterInvalid) == digest,
        "invalid semantic publication leaves previous catalog untouched");
    f.Release(afterInvalid);

    // Updating semantic metadata advances revision while preserving element identity and old lease bytes.
    auto updated = publication;
    for (auto& entry : updated.entries) {
        if (entry.id == "mms.catalog.control") {
            entry.commandId.clear();
            entry.propertyId = "mms.property.camera.fov";
        }
    }
    Check(f.registry.Catalog().Publish(updated) == MMS_OK, "update native semantic metadata");
    auto next = f.Acquire();
    const auto* updatedControl = Find(next, "mms.catalog.control");
    Check(next.revision != held.revision && updatedControl &&
        updatedControl->element == control->element &&
        SameRef(updatedControl->target, control->target) &&
        Str(updatedControl->commandId).empty() &&
        Str(updatedControl->propertyId) == "mms.property.camera.fov" &&
        Digest(held) == digest,
        "semantic update advances revision, preserves element identity, and leaves old lease immutable");
    f.Release(next); f.Release(held); f.NoCallbacks();
}

void CrossMountPersistentMoveAndCommandStatePropagation() {
    UiRegistry registry{[] {}};
    UiClient plugin{&registry, "example.c2a"};
    auto ui = registry.Api(plugin);
    auto catalogApi = registry.Catalog().Api(plugin);

    struct CmdCtx { uint32_t enabled = 1, checked = 0, visible = 1; } cmdCtx;
    MmsCommandDescV1 cmd{};
    cmd.info.h = Header<MmsCommandDescV1>();
    cmd.info.id = S("example.c2a.toggle");
    cmd.info.ownerPlugin = S("example.c2a");
    cmd.info.label = S("Toggle");
    cmd.info.flags = MMS_COMMAND_INVOKE_ONLY;
    cmd.context = &cmdCtx;
    cmd.getState = [](void* ctx, MmsObjectRef, MmsCommandStateV1* out) -> MmsResult {
        auto* c = static_cast<CmdCtx*>(ctx);
        *out = {Header<MmsCommandStateV1>(), c->enabled, c->checked, c->visible, 0, {}};
        return MMS_OK;
    };
    cmd.invoke = [](void*, MmsObjectRef, MmsSpan, MmsHandle) -> MmsResult { return MMS_OK; };
    MmsHandle cmdHandle = 0;
    Check(ui.registerCommand(ui.context, &cmd, &cmdHandle) == MMS_OK && cmdHandle, "register C2-a command");

    MmsUiElementV1 btn{};
    btn.h = Header<MmsUiElementV1>();
    btn.id = S("example.c2a.button");
    btn.ownerPlugin = S("example.c2a");
    btn.parentId = S("mms.toolbar.main.extensions");
    btn.label = S("Cross mount button");
    btn.commandId = S("example.c2a.toggle");
    btn.kind = MMS_UI_BUTTON;
    btn.capabilities = MMS_UI_LAYOUT | MMS_UI_MOVE | MMS_UI_HIDE | MMS_UI_RESIZE;
    MmsHandle btnHandle = 0;
    Check(ui.registerElement(ui.context, &btn, &btnHandle) == MMS_OK && btnHandle, "register C2-a movable button");

    HWND hostWindow = CreateWindowExW(0, L"STATIC", L"c2a-host", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        0, 0, 800, 600, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    Check(hostWindow != nullptr && SetMenu(hostWindow, CreateMenu()) != FALSE, "create hidden C2-a host window");
    {
        NativeUi nativeUi(registry, hostWindow, {});
        unsigned stateChangedEvents = 0;
        nativeUi.SetCommandStateChanged([&](uint64_t) { ++stateChangedEvents; });
        nativeUi.SetSideAreas({0, 40, 800, 500}, 240, true);
        nativeUi.SetPropertyArea(560, 120, true);
        nativeUi.Refresh();
        nativeUi.Layout(0, 800, 160, true);
        nativeUi.DetectCommandStateChanges();
        const unsigned baselineEvents = stateChangedEvents;

        // Flip command state and verify DetectCommandStateChanges propagates it.
        cmdCtx.checked = 1;
        nativeUi.DetectCommandStateChanges();
        Check(stateChangedEvents == baselineEvents + 1, "command state flip propagates change event");
        nativeUi.DetectCommandStateChanges();
        Check(stateChangedEvents == baselineEvents + 1, "unchanged command state does not emit duplicate event");

        // Cross-mount persistent MMS_LAYOUT_MOVE: toolbar -> left sidebar -> properties -> toolbar.
        const char* targets[] = {
            "mms.sidebar.left.extensions",
            "mms.properties.main.extensions",
            "mms.toolbar.main.extensions"
        };
        for (const char* parentId : targets) {
            MmsUiCatalogSnapshotV1 beforeSnap{}; beforeSnap.h = Header<MmsUiCatalogSnapshotV1>();
            Check(catalogApi.acquireSnapshot(catalogApi.context, kAllScopes, &beforeSnap) == MMS_OK, "acquire catalog before move");
            const auto* beforeEntry = Find(beforeSnap, "example.c2a.button");
            Check(beforeEntry && beforeEntry->element == btnHandle, "button retains handle before cross-mount move");
            const uint64_t expectedGen = beforeEntry->descriptionGeneration;
            Check(catalogApi.releaseSnapshot(catalogApi.context, beforeSnap.handle) == MMS_OK, "release pre-move catalog");

            MmsHandle tx = 0;
            Check(ui.beginLayout(ui.context, registry.Revision(), &tx) == MMS_OK && tx, "begin cross-mount layout transaction");
            MmsLayoutOpV1 op{};
            op.h = Header<MmsLayoutOpV1>();
            op.operation = MMS_LAYOUT_MOVE;
            op.elementId = S("example.c2a.button");
            op.parentId = S(parentId);
            op.expectedGeneration = expectedGen;
            Check(ui.applyLayout(ui.context, tx, &op) == MMS_OK, "apply cross-mount MMS_LAYOUT_MOVE");
            Check(ui.commitLayout(ui.context, tx) == MMS_OK, "commit cross-mount MMS_LAYOUT_MOVE");

            nativeUi.Refresh();
            nativeUi.Layout(0, 800, 160, true);

            MmsUiCatalogSnapshotV1 afterSnap{}; afterSnap.h = Header<MmsUiCatalogSnapshotV1>();
            Check(catalogApi.acquireSnapshot(catalogApi.context, kAllScopes, &afterSnap) == MMS_OK, "acquire catalog after move");
            const auto* afterEntry = Find(afterSnap, "example.c2a.button");
            Check(afterEntry && afterEntry->element == btnHandle && Str(afterEntry->parentId) == parentId &&
                (afterEntry->knownFields & (MMS_UI_CATALOG_PRESENTATION | MMS_UI_CATALOG_BOUNDS)) ==
                    (MMS_UI_CATALOG_PRESENTATION | MMS_UI_CATALOG_BOUNDS) &&
                afterEntry->target.instanceGeneration != 0,
                "cross-mount move preserves element handle and updates parentId, presentation, and bounds");
            Check(catalogApi.releaseSnapshot(catalogApi.context, afterSnap.handle) == MMS_OK, "release post-move catalog");
        }

        // Unregister and re-register under same ID: stale commandStates entry must be pruned.
        Check(ui.unregisterItem(ui.context, btnHandle) == MMS_OK, "unregister button for stale state prune check");
        nativeUi.Refresh();
        nativeUi.DetectCommandStateChanges();
        cmdCtx.checked = 0;
        Check(ui.registerElement(ui.context, &btn, &btnHandle) == MMS_OK && btnHandle, "re-register button under same ID");
        nativeUi.Refresh();
        const unsigned beforeReregisterBaseline = stateChangedEvents;
        nativeUi.DetectCommandStateChanges();
        Check(stateChangedEvents == beforeReregisterBaseline, "re-registered element seeds fresh command state without stale false-positive event");
    }
    DestroyWindow(hostWindow);
}

void FloatingWindowAndHotspotLifecycleRetirement() {
    Fixture f;
    HostUiCatalogPublication floatingPub;
    floatingPub.availableScopes = MMS_UI_CATALOG_MAIN_CONTROLS;
    floatingPub.coverageFlags = MMS_UI_CATALOG_DECLARED_CONTROLS | MMS_UI_CATALOG_INCOMPLETE_NATIVE;
    auto winRoot = Native("mms.catalog.windows", 1001);
    winRoot.parentId.clear(); winRoot.label = "Auxiliary and dialog windows";
    auto hotRoot = Native("mms.catalog.main.hotspots", 1001);
    hotRoot.parentId.clear(); hotRoot.label = "Main timeline and HUD hotspots";
    auto floatingWin = Native("mms.catalog.window.floating_viewport", 7001);
    floatingWin.parentId = "mms.catalog.windows"; floatingWin.label = "Floating viewport window";
    floatingWin.commandId = "mms.command.menu.view.separate_window";
    auto hudHotspot = Native("mms.catalog.main.hotspot.viewport.hud.rotate_x", 7001);
    hudHotspot.parentId = "mms.catalog.window.floating_viewport"; hudHotspot.label = "Viewport HUD rotate X";
    hudHotspot.commandId = "mms.command.viewport.rotate_x";
    floatingPub.entries = {winRoot, hotRoot, floatingWin, hudHotspot};
    Check(f.registry.Catalog().Publish(floatingPub) == MMS_OK, "publish floating window and child HUD hotspot");

    auto held = f.Acquire();
    const auto digest = Digest(held);
    const auto* winEntry = Find(held, "mms.catalog.window.floating_viewport");
    const auto* hudEntry = Find(held, "mms.catalog.main.hotspot.viewport.hud.rotate_x");
    Check(winEntry && hudEntry && Str(hudEntry->parentId) == "mms.catalog.window.floating_viewport" &&
        Str(hudEntry->commandId) == "mms.command.viewport.rotate_x" &&
        winEntry->target.instanceGeneration == 7001 && hudEntry->target.instanceGeneration == 7001,
        "floating viewport window and child HUD hotspot share floating instance generation");

    // Retiring floating instance immediately invalidates both window and child HUD targets.
    f.registry.Catalog().RetireInstance(7001);
    auto staleOut = EntryMarker(); MmsHandle staleLease = 0;
    Check(f.api.resolveElement(f.api.context, &winEntry->target, &staleOut, &staleLease) == MMS_E_STALE && !staleLease,
        "retired floating window target rejects resolve with STALE");
    Check(f.api.resolveElement(f.api.context, &hudEntry->target, &staleOut, &staleLease) == MMS_E_STALE && !staleLease,
        "retired floating HUD hotspot target rejects resolve with STALE");
    Check(Digest(held) == digest, "retiring floating instance leaves held snapshot immutable");

    // Re-docking HUD hotspot under main hotspots preserves element handle with main instance.
    HostUiCatalogPublication dockedPub;
    dockedPub.availableScopes = MMS_UI_CATALOG_MAIN_CONTROLS;
    dockedPub.coverageFlags = MMS_UI_CATALOG_DECLARED_CONTROLS | MMS_UI_CATALOG_INCOMPLETE_NATIVE;
    auto dockedHud = hudHotspot;
    dockedHud.parentId = "mms.catalog.main.hotspots";
    dockedHud.instance = 1001;
    dockedPub.entries = {winRoot, hotRoot, dockedHud};
    Check(f.registry.Catalog().Publish(dockedPub) == MMS_OK, "publish docked HUD hotspot after floating close");
    auto docked = f.Acquire();
    const auto* dockedEntry = Find(docked, "mms.catalog.main.hotspot.viewport.hud.rotate_x");
    Check(dockedEntry && !Find(docked, "mms.catalog.window.floating_viewport") &&
        dockedEntry->element != 0 && dockedEntry->element != hudEntry->element &&
        Str(dockedEntry->parentId) == "mms.catalog.main.hotspots" &&
        dockedEntry->target.instanceGeneration == 1001 && Digest(held) == digest,
        "re-docked HUD hotspot after retirement gets fresh identity under main hotspots and leaves old lease unchanged");
    f.Release(docked); f.Release(held); f.NoCallbacks();
}
}

int main() {
    const auto run = [](const char* name, void (*body)()) {
        ++cases; std::printf("RUN UI catalog: %s\n", name); std::fflush(stdout); body();
    };
    try {
        run("capabilities, anchors and original handles", CapabilitiesAnchorsAndOriginalHandles);
        run("native metadata, scopes and aliases", NativeMetadataScopesAndAliasing);
        run("cached targets and unrelated accepted subtree", CachedTargetsAndUnrelatedSubtree);
        run("geometry: native coordinate mapping and revision retirement", NativeGeometryMapping);
        run("geometry: registered target identity and reflow", RegisteredGeometryReflow);
        run("geometry: atomic batches, thread and lease lifetime", GeometryBatchesAndLifecycle);
        run("input: authorization, geometry, budgets and lifetime", InputRegionPermissions);
        run("timeline: identity, signed frames, clipping and fractional DPI", TimelineCells);
        run("timeline: key lookup, authorized movement and deferred publication", TimelineDraftContracts);
        run("curve: rate and value handles, domains and inverse mapping", CurveCoordinates);
        run("curve: retained rate bytes, clipboard and native drag state", CurveRateState);
        run("pointer: retained editor sample and drag baseline", PointerState);
        run("curve: access, atomic failure and lifetime", CurveLifetimes);
        run("curve: authorized draft routing and deferred publication", CurveDraftContracts);
        run("curve: precise parameter preview and deferred command edits", CurveParameterContracts);
        run("curve: editor settings access and independent authority", CurveSettingsAccess);
        run("curve: camera and bone channel domains", CurveSettingsDomains);
        run("curve: atomic editor commands, conflicts and retirement", CurveSettingsTransactions);
        run("workspace: canvas authority and atomic presentation", WorkspaceCanvasContracts);
        run("workspace: read-only part identity and hit geometry", WorkspaceCanvasMaps);
        run("workspace: captured preview publication and rollback", WorkspaceCanvasPreview);
        run("workspace: exclusive painting, input and cancellation", WorkspaceCanvasHandoff);
        run("workspace: reflow, recovery and retirement", WorkspaceCanvasRecovery);
        run("workspace: timeline grid simultaneous takeover and scroll retirement", WorkspaceTimelineGridContracts);
        run("workspace: native region hide leases and SCREEN_PX mapping", WorkspaceRegionLeaseContracts);
        run("workspace: L2 floating windows, bounds, PMv2 DPI and lifecycle", WorkspaceFloatingWindowContracts);
        run("workspace: L2 workspace presets, JSON export/import and dormant Tombstones", WorkspacePresetContracts);
        run("shell: L3 mms.ui.shell registration, viewport override and safe fallback", WorkspaceShellContracts);
        run("shell: L3 cross-plugin panel discovery, hosting and fallback restore", WorkspaceShellPanelHostingContracts);
        run("selection: permissions, snapshot capacity and lifetime", TimelineSelectionAccess);
        run("selection: independent model members and command authority", ModelMemberCommands);
        run("selection: logical key and request validation", TimelineSelectionRequests);
        run("selection: atomic commands, conflicts and retirement", TimelineSelectionCommands);
        run("selection: range reads and source isolation", TimelineRangeContracts);
        run("selection: captured marquee, clamping and deferred publication", TimelineMarqueeContracts);
        run("selection: marquee failures, invalidation and retirement", TimelineMarqueeFailures);
        run("paint: permissions, reflow and lifetime", PaintOwnershipAndLifetime);
        run("paint: display lists, clipping and budgets", PaintDisplayListContracts);
        run("leases, thread, stop and retirement", LeaseThreadStoppingAndRetirement);
        run("registered ancestor removal and same-ID reconstruction", RegisteredAncestorLifecycle);
        run("effective alias/native parent cycle", EffectiveAliasParentCycle);
        run("protocol and native read-only boundary", ProtocolValidationAndNativeReadOnlyBoundary);
        run("invalid publication atomicity", InvalidPublicationsAreAtomic);
        run("recoverable real allocation failures", RecoverableAllocationFaults);
        run("joint entry and owner/global lease limits", CountAndLeaseQuotas);
        run("actual snapshot and retained byte budgets", ActualSnapshotByteBudgets);
        run("bounded deep-ancestor publication budget", DeepAncestorBudgetIsAtomic);
        run("native semantic associations and revision stability", NativeSemanticAssociationsAndRevisionStability);
        run("cross-mount persistent move and command state propagation", CrossMountPersistentMoveAndCommandStatePropagation);
        run("floating window and hotspot lifecycle retirement", FloatingWindowAndHotspotLifecycleRetirement);
        std::printf("PASS UI catalog: %u cases, %u checks\n", cases, checks); return 0;
    } catch (const std::exception& error) {
        allocationCountdown = -1; std::fprintf(stderr, "FAIL UI catalog exception after %u checks: %s\n", checks, error.what()); return 1;
    } catch (...) {
        allocationCountdown = -1; std::fprintf(stderr, "FAIL UI catalog unknown exception after %u checks\n", checks); return 1;
    }
}
