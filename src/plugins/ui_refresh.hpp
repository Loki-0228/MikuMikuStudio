#pragma once
#include "common.hpp"
#include <mms/refresh.h>
#include <mms/ui_geometry.h>
#include <mms/refresh_dependency.h>
#include <atomic>
#include <mutex>
#include <map>
#include <vector>

namespace mikumikustudio::plugins {
class UiRegistry;
struct UiClient;
class UiRefreshQueue;
class UiRefreshBindings;
class UiRefreshDependencies;
class UiPropertyRefresh;
struct ButtonStateContent;
struct PropertyRecord;
struct RefreshClient {
    UiRefreshQueue* queue;
    std::string owner;
    // Set before publishing the service. Workers only compare this identity.
    const UiClient* ui = nullptr;
    std::atomic<bool> stopping{false};
    std::atomic<unsigned> inFlight{0};
};
struct UiRefreshSubscriptionWork {
    RefreshClient* client = nullptr;
    MmsHandle subscription = 0, binding = 0;
    MmsUiTargetRefV1 target{};
    uint32_t kinds = 0;
    uint64_t revision = 0;
    uint64_t capacityRevision = 0, queueCapacityRevision = 0;
    MmsUiTargetRefV1 seed{};
    uint32_t scope = MMS_UI_REFRESH_SELF;
    uint64_t workGeneration = 0, dependencyRevision = 0;
    uint64_t sourcePublication = 0;
    uint32_t waitingFor = 0;
};
struct UiPropertyRefreshWork {
    RefreshClient* client = nullptr;
    MmsHandle subscription = 0;
    MmsUiTargetRefV1 target{};
    uint32_t kinds = 0;
    uint64_t sequence = 0, capacityRevision = 0;
    uint32_t scope = MMS_UI_REFRESH_SELF, waitingFor = 0;
    uint64_t workGeneration = 0, dependencyRevision = 0, sourcePublication = 0, displayCapacityRevision = 0;
    uint64_t resourceCapacityRevision = 0;
    bool resourceCapacity = false;
};
// Only the UI adapter supplies these. No HWND or registry access occurs in
// request/query/cancel/release, even when called from a background thread.
struct RefreshPresentation {
    MmsHandle element = 0;
    std::string owner;
    std::uint64_t instance = 0;
    HWND window = nullptr;
    std::uint32_t dpi = 96;
    float x = 0, y = 0, width = 0, height = 0;
    bool visible = false;
    // Host-owned buttons and property inputs opt in. Visibility changes need
    // either a retained slot or an accompanying LAYOUT request.
    bool stateRefresh = false, stateVisible = true;
    bool stateVisibility = false, layoutVisible = true;
    bool layoutRefresh = false;
    // A retained GROUP uses its original registration identity but has no
    // separate drawable client area. It supports SUBTREE and an explicit
    // DEPENDENTS graph when registered; SELF remains unavailable.
    bool container = false;
    // x/y share this host coordinate space. Native publication also retains
    // exact client origins so a DIP roundtrip cannot enlarge damage by a pixel.
    uint32_t coordinateDpi = 96;
    HWND coordinateWindow = nullptr;
    LONG pixelX = 0, pixelY = 0;
    bool pixelOrigin = false;
    // Native property fields can reread their original property on the UI
    // thread without registering another public source or binding.
    bool propertyDataRefresh = false;
    std::shared_ptr<const PropertyRecord> propertyRecord;
    // Native publication kind; surface HWNDs must never receive button messages.
    uint32_t kind = 0;
    // Non-client menus have no HWND client rectangle. These identities are
    // published by NativeUi and revalidated by its STATE consumer.
    HMENU menu = nullptr;
    ULONG_PTR menuCookie = 0;
    unsigned menuItem = 0;
};
class UiRefreshQueue {
    friend class UiPropertyRefresh;
    struct Target;
    struct Ticket;
    struct Registration {
        const UiClient* client = nullptr;
        bool layoutGroup = false;
        bool operator==(const Registration& other) const noexcept {
            return client == other.client && layoutGroup == other.layoutGroup;
        }
        bool Allows(const RefreshClient& source, const std::string& owner) const noexcept {
            // Only persisted layout groups outlive the client that created them.
            return source.ui && (client == source.ui || (layoutGroup && !client)) &&
                source.owner == owner && owner != "mms";
        }
    };
    struct TreeNode {
        MmsHandle parent = 0;
        std::string owner;
        uint32_t kind = 0;
        Registration registration;
        bool OwnedBy(const RefreshClient& source) const noexcept { return registration.Allows(source, owner); }
        bool operator==(const TreeNode& other) const noexcept {
            return parent == other.parent && owner == other.owner && kind == other.kind && registration == other.registration;
        }
    };
    UiRegistry& registry_;
    std::unique_ptr<UiRefreshBindings> bindings_;
    std::unique_ptr<UiRefreshDependencies> dependencies_;
    std::unique_ptr<UiPropertyRefresh> propertyRefresh_;
    DWORD thread_ = GetCurrentThreadId();
    mutable std::mutex mutex_;
    std::map<MmsHandle, Target> targets_;
    std::map<MmsHandle, Ticket> tickets_;
    std::map<MmsHandle, TreeNode> tree_;
    uint64_t topologyRevision_ = 1;
    bool topologyReady_ = false;
    std::uint64_t next_ = 1, nextGeneration_ = 1, nextGeometry_ = 1, epoch_ = 1;
    uint64_t subscriptionCapacityRevision_ = 1;
    bool draining_ = false;
    bool menuTracking_ = false;
    const RefreshClient* evaluatingStateOwner_ = nullptr;
    const UiClient* evaluatingStateProvider_ = nullptr;
    const RefreshClient* evaluatingDataOwner_ = nullptr;
    const RefreshClient* evaluatingLayoutOwner_ = nullptr;
    const UiClient* evaluatingLayoutProvider_ = nullptr;
    const RefreshClient* inheritedReadOnlyCause_ = nullptr;
    std::function<bool()> wake_;
    std::function<MmsResult(MmsHandle)> layout_;
    std::function<MmsResult(MmsHandle, const std::shared_ptr<const ButtonStateContent>&, bool,
        const std::function<MmsResult()>&)> stateContent_;
    std::function<MmsResult(MmsHandle, const std::function<MmsResult()>&, uint64_t&)> propertyData_;
    MmsResult Capabilities(RefreshClient&, MmsUiRefreshCapabilitiesV1*);
    MmsResult GetTarget(RefreshClient&, MmsHandle, MmsUiRefreshTargetV1*);
    MmsResult Request(RefreshClient&, const MmsUiRefreshRequestV1*, MmsHandle*, MmsHandle subscription = 0,
        MmsHandle propertySubscription = 0, uint64_t propertySequence = 0, UiRefreshSubscriptionWork* scoped = nullptr,
        UiPropertyRefreshWork* propertyScoped = nullptr);
    MmsResult Query(RefreshClient&, MmsHandle, MmsUiRefreshStateV1*);
    MmsResult Cancel(RefreshClient&, MmsHandle);
    MmsResult Release(RefreshClient&, MmsHandle);
    MmsResult DependencyCapabilities(RefreshClient&, MmsUiRefreshDependencyCapabilitiesV1*);
    MmsResult RegisterDependency(RefreshClient&, const MmsUiRefreshDependencyDescV1*, MmsHandle*);
    MmsResult UnregisterDependency(RefreshClient&, MmsHandle);
    bool ReadOnlyCauseLocked(const RefreshClient&) const noexcept;
    bool MenuBlockedLocked(const Ticket&) const;
    void InvalidateDependencyTicketsLocked() noexcept;
    std::vector<MmsHandle> SubtreeLocked(MmsHandle) const;
    // Compares one seed's real SUBTREE membership before and after a retained
    // tree publication using map walks only; it never allocates.
    bool SubtreeMembershipChanged(MmsHandle, const std::map<MmsHandle, TreeNode>&) const noexcept;
    MmsResult ValidateTicketLocked(const Ticket&, bool geometry) const;
    void SyncTargets(const std::vector<RefreshPresentation>&, bool menus);
    void WakeSubscriptions() noexcept;
    void SignalSubscriptionWakeLocked() noexcept;
    bool PendingSubscriptionsLocked() const noexcept;
    void CleanupSubscriptions() noexcept;
    void RetrySubscriptions() noexcept;
    void ScheduleSubscriptions();
    void RefreshScopedSubscriptionsLocked() noexcept;
    void RefreshScopedPropertySubscriptionsLocked() noexcept;
    MmsResult CollectScopedTargetsLocked(RefreshClient&, const MmsUiTargetRefV1&, uint32_t,
        std::vector<MmsUiTargetRefV1>&, uint64_t&, uint32_t&) const;
    MmsResult CheckPropertyScopedSeed(RefreshClient&, const MmsUiTargetRefV1&, uint32_t, uint32_t) const;
    void SchedulePropertySubscriptions();
    void PropertyBindingsChanged() noexcept;
    MmsResult CheckPropertyRefreshTarget(RefreshClient&, const UiClient*, const MmsUiTargetRefV1&,
        const std::shared_ptr<const PropertyRecord>&, uint32_t, bool&, bool&) const;
    bool PropertyReadOnlyCause(const RefreshClient&, const UiClient*) const;
    void PruneInvalidSubscriptionTargets();
    std::map<MmsHandle, Ticket>::iterator EraseTicketLocked(std::map<MmsHandle, Ticket>::iterator) noexcept;
public:
    explicit UiRefreshQueue(UiRegistry&);
    ~UiRefreshQueue();
    MmsUiRefreshApiV1 Api(RefreshClient&);
    // Main-client pixel damage from already validated native display layers.
    MmsResult PaintDamage(HWND, const RECT& previous, const RECT& next) const noexcept;
    MmsUiRefreshDependencyApiV1 DependencyApi(RefreshClient&);
    UiRefreshBindings& Bindings() noexcept { return *bindings_; }
    UiPropertyRefresh& PropertyRefresh() noexcept { return *propertyRefresh_; }
    // Manager UI tasks inherit the read-only origin of a refresh callback.
    // These tokens never enter public request structs or plugin-owned data.
    bool ReadOnlyCause() const;
    bool ReadOnlyCause(const RefreshClient&) const;
    const RefreshClient* ExchangeInheritedReadOnlyCause(const RefreshClient*) noexcept;
    // Configure once before plugin loading; Wake must be a nonblocking signal.
    void SetWake(std::function<bool()>);
    // The native adapter remeasures its retained layout. This is not a plugin
    // callback and must never evaluate scene data or save user preferences.
    void SetLayout(std::function<MmsResult(MmsHandle)>);
    void SetStateContent(std::function<MmsResult(MmsHandle, const std::shared_ptr<const ButtonStateContent>&, bool)>);
    void SetValidatedStateContent(std::function<MmsResult(MmsHandle, const std::shared_ptr<const ButtonStateContent>&,
        bool, const std::function<MmsResult()>&)>);
    void SetPropertyData(std::function<MmsResult(MmsHandle, const std::function<MmsResult()>&, uint64_t&)>);
    bool HasStateContent() const;
    MmsResult CheckStateContentTarget(const UiClient&, const MmsUiTargetRefV1&) const;
    void SetStateProviderRevision(MmsHandle, uint64_t) noexcept;
    bool CachedStateVisible(MmsHandle, bool fallback) const;
    // Pure cached metadata for the read-only catalog. No native validity query,
    // dependency traversal, provider invocation or permission grant.
    std::uint64_t ProjectEpoch() const noexcept { return GetCurrentThreadId() == thread_ ? epoch_ : 0; }
    bool CatalogTarget(MmsHandle, MmsUiTargetRefV1&, MmsUiDirtyRectV1&, bool& visible, bool& menu,
                       MmsUiGeometrySnapshotV1* geometry = nullptr) const;
    MmsResult PanelGeometry(const MmsUiTargetRefV1&, const UiClient& owner, HWND root,
                            uint64_t instance, MmsUiGeometrySnapshotV1&, HWND& host) const;
    MmsResult WithLayoutProvider(const UiClient&, const std::function<MmsResult()>&);
    void SyncTargets(const std::vector<RefreshPresentation>&);
    void SyncMenuTargets(const std::vector<RefreshPresentation>&);
    void SetMenuTracking(bool) noexcept;
    void SuspendMenuTargets() noexcept;
    // UI-only publication. Requests use this copy, never registry pointers.
    // Failure closes SUBTREE acceptance until the next successful publication.
    void SyncTopology() noexcept;
    void InvalidateTarget(MmsHandle) noexcept;
    bool SuspendPanelGeometry(MmsHandle, uint64_t instance, bool managedHide = false) noexcept;
    MmsResult AdvancePanelMapping(const MmsUiTargetRefV1&, uint64_t instance, uint64_t revision) noexcept;
    // Pause before native moves, retaining the last geometry revision. Only
    // a successful publication may make a target ready again.
    void SuspendTargets() noexcept;
    void Drain();
    bool Pending() const;
    void Retire(RefreshClient&) noexcept;
    bool HasLeases(const RefreshClient&) const;
    void AdvanceProjectEpoch() noexcept;
    void FailPending(MmsResult) noexcept;
};
}
