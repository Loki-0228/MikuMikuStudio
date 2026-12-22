// Included in UiInputRouter::Impl. Supports independent simultaneous takeover
// of the interpolation curve plot (slot 0) and native timeline grid (slot 1).
    static constexpr size_t kCanvasCurve = UiPaintLayers::kCanvasCurve;
    static constexpr size_t kCanvasTimelineGrid = UiPaintLayers::kCanvasTimelineGrid;
    static constexpr size_t kCanvasTimelineRuler = UiPaintLayers::kCanvasTimelineRuler;
    static constexpr size_t kCanvasTimelineTracks = UiPaintLayers::kCanvasTimelineTracks;
    static constexpr size_t kCanvasSlots = UiPaintLayers::kCanvasSlots;

    static uint64_t MixTimelineRevision(uint64_t scroll, uint64_t rows) noexcept {
        const uint64_t mixed = (scroll * 0x9e3779b97f4a7c15ull) ^ (rows + 0x517cc1b727220a95ull);
        return mixed ? mixed : 1ull;
    }
    struct CanvasSourceInfo {
        size_t slot = kCanvasSlots;
        MmsUiTargetRefV1 target{};
        uint64_t geometryRevision = 0;
        uint64_t contentRevision = 0;
        MmsUiCurveViewV1 curve{};
        MmsUiTimelineViewV1 timeline{};
    };
    struct Canvas {
        UiClient* owner = nullptr;
        MmsHandle region = 0;
        CanvasSourceInfo source{};
        RECT bounds{};
    };
    std::array<Canvas, kCanvasSlots> canvases{};
    bool workspaceEnabled = true;
    struct RegionLease {
        UiClient* owner = nullptr;
        MmsHandle handle = 0;
        uint32_t region = 0;
    };
    static constexpr uint32_t kKnownRegions = MMS_UI_WORKSPACE_REGION_SIDEBAR | MMS_UI_WORKSPACE_REGION_BOTTOM;
    static constexpr uint32_t kSupportedRegions = MMS_UI_WORKSPACE_REGION_SIDEBAR | MMS_UI_WORKSPACE_REGION_BOTTOM;
    std::array<RegionLease, 2> regionLeases{};
    std::function<MmsResult(uint32_t)> regionHandler;
    struct FloatingLease {
        UiClient* owner = nullptr;
        MmsHandle handle = 0;
        std::string elementId;
    };
    static constexpr size_t kMaxFloatingPerClient = 16;
    static constexpr uint32_t kMaxFloatingExtent = 16384u;
    static constexpr uint32_t kKnownFloatingFlags =
        MMS_UI_FLOATING_RESIZABLE | MMS_UI_FLOATING_TOOL_WINDOW |
        MMS_UI_FLOATING_PER_MONITOR_DPI | MMS_UI_FLOATING_HIDDEN |
        MMS_UI_FLOATING_DEFAULT_POS;
    static constexpr uint32_t kKnownBoundsFlags =
        MMS_UI_FLOATING_BOUNDS_POS | MMS_UI_FLOATING_BOUNDS_SIZE;
    std::map<MmsHandle, FloatingLease> floatingLeases;
    WorkspaceFloatingHost floatingHost;
    void ReleaseAllFloating() noexcept {
        std::vector<MmsHandle> handles;
        handles.reserve(floatingLeases.size());
        for (const auto& [h, lease] : floatingLeases) handles.push_back(h);
        floatingLeases.clear();
        if (floatingHost.close) {
            for (const auto h : handles) {
                try { (void)floatingHost.close(h); } catch (...) {}
            }
        }
    }
    void RetireFloating(const UiClient& client) noexcept {
        std::vector<MmsHandle> handles;
        for (auto it = floatingLeases.begin(); it != floatingLeases.end();) {
            if (it->second.owner == &client) {
                handles.push_back(it->first);
                it = floatingLeases.erase(it);
            } else ++it;
        }
        if (floatingHost.close) {
            for (const auto h : handles) {
                try { (void)floatingHost.close(h); } catch (...) {}
            }
        }
    }
    void NotifyFloatingClosed(MmsHandle handle) noexcept {
        if (handle) floatingLeases.erase(handle);
    }
    struct WorkspacePreset {
        std::string json;
        uint32_t hiddenRegions = 0;
        uint64_t revision = 1;
        std::vector<MmsUiDockNodeV1> dockNodes;
        uint32_t dockRootNodeId = 0;
    };
    std::map<std::string, WorkspacePreset> presets;
    uint64_t nextPresetRevision = 1;
    static constexpr uint32_t kKnownDockNodeFlags =
        MMS_UI_DOCK_NODE_FLAG_PINNED | MMS_UI_DOCK_NODE_FLAG_TOMBSTONE | MMS_UI_DOCK_NODE_FLAG_CLOSABLE;
    std::vector<MmsUiDockNodeV1> dockNodes;
    uint32_t dockRootNodeId = 0;
    uint64_t dockTreeRevision = 1;
    uint32_t nextDockNodeId = 1;
    bool IsLiveDockPanel(std::string_view elementId) const noexcept {
        if (elementId.empty()) return false;
        return registry.elements.find(std::string(elementId)) != registry.elements.end();
    }
    bool SyncDockTombstones() noexcept {
        bool changed = false;
        for (auto& node : dockNodes) {
            if (node.kind != MMS_UI_DOCK_NODE_PANEL) continue;
            const bool live = IsLiveDockPanel(std::string_view(node.elementId, strnlen(node.elementId, MMS_UI_DOCK_ID_MAX)));
            const uint32_t nextFlags = live
                ? (node.flags & ~MMS_UI_DOCK_NODE_FLAG_TOMBSTONE)
                : (node.flags | MMS_UI_DOCK_NODE_FLAG_TOMBSTONE);
            if (nextFlags != node.flags) {
                node.flags = nextFlags;
                changed = true;
            }
        }
        if (changed) ++dockTreeRevision;
        return changed;
    }
    void RetireDockNodes(const UiClient& client) noexcept {
        bool changed = false;
        for (auto& node : dockNodes) {
            if (node.kind != MMS_UI_DOCK_NODE_PANEL) continue;
            const std::string id(node.elementId, strnlen(node.elementId, MMS_UI_DOCK_ID_MAX));
            const auto it = registry.elements.find(id);
            const bool ownedByRetired = it != registry.elements.end() && it->second.owner == &client;
            const bool missing = it == registry.elements.end();
            if ((ownedByRetired || missing) && !(node.flags & MMS_UI_DOCK_NODE_FLAG_TOMBSTONE)) {
                node.flags |= MMS_UI_DOCK_NODE_FLAG_TOMBSTONE;
                changed = true;
            }
        }
        if (changed) ++dockTreeRevision;
    }
    MmsResult ValidateDockTree(const MmsUiDockNodeV1* nodes, uint32_t count, uint32_t& outRootId, uint32_t& outMaxId) const {
        outRootId = 0;
        outMaxId = 0;
        if (!count) return MMS_OK;
        if (!nodes || count > MMS_UI_DOCK_MAX_NODES) return MMS_E_ARGUMENT;
        std::map<uint32_t, uint32_t> idToIndex;
        std::map<std::string, bool> seenElements;
        uint32_t rootCount = 0;
        for (uint32_t i = 0; i < count; ++i) {
            const auto& n = nodes[i];
            if (!Valid(&n) || !n.nodeId || (n.flags & ~kKnownDockNodeFlags)) return MMS_E_ARGUMENT;
            if (!idToIndex.emplace(n.nodeId, i).second) return MMS_E_ARGUMENT;
            if (n.nodeId > outMaxId) outMaxId = n.nodeId;
            if (!n.parentId) { ++rootCount; outRootId = n.nodeId; }
            if (n.kind == MMS_UI_DOCK_NODE_SPLIT) {
                if (n.orientation > MMS_UI_DOCK_SPLIT_VERTICAL || n.minExtentDip > 4096u ||
                    !std::isfinite(n.splitRatio) || n.splitRatio < 0.05f || n.splitRatio > 0.95f ||
                    n.activeIndex != 0 || n.elementId[0] != '\0')
                    return MMS_E_ARGUMENT;
            } else if (n.kind == MMS_UI_DOCK_NODE_TAB_GROUP) {
                if (n.orientation != 0 || n.minExtentDip != 0 || n.splitRatio != 0.f || n.elementId[0] != '\0')
                    return MMS_E_ARGUMENT;
            } else if (n.kind == MMS_UI_DOCK_NODE_PANEL) {
                if (n.orientation != 0 || n.minExtentDip != 0 || n.splitRatio != 0.f || n.activeIndex != 0)
                    return MMS_E_ARGUMENT;
                const size_t len = strnlen(n.elementId, MMS_UI_DOCK_ID_MAX);
                if (!len || len >= MMS_UI_DOCK_ID_MAX) return MMS_E_ARGUMENT;
                if (!seenElements.emplace(std::string(n.elementId, len), true).second) return MMS_E_ARGUMENT;
            } else {
                return MMS_E_ARGUMENT;
            }
        }
        if (rootCount != 1) return MMS_E_ARGUMENT;
        std::vector<std::vector<uint32_t>> children(count);
        for (uint32_t i = 0; i < count; ++i) {
            const auto& n = nodes[i];
            if (!n.parentId) continue;
            const auto pit = idToIndex.find(n.parentId);
            if (pit == idToIndex.end() || pit->second == i) return MMS_E_ARGUMENT;
            children[pit->second].push_back(i);
        }
        for (uint32_t i = 0; i < count; ++i) {
            const auto& n = nodes[i];
            const auto& ch = children[i];
            if (n.kind == MMS_UI_DOCK_NODE_SPLIT) {
                if (ch.size() != 2) return MMS_E_ARGUMENT;
            } else if (n.kind == MMS_UI_DOCK_NODE_TAB_GROUP) {
                if (ch.empty() || n.activeIndex >= ch.size()) return MMS_E_ARGUMENT;
                for (const uint32_t ci : ch)
                    if (nodes[ci].kind != MMS_UI_DOCK_NODE_PANEL) return MMS_E_ARGUMENT;
            } else if (!ch.empty()) {
                return MMS_E_ARGUMENT;
            }
        }
        std::vector<uint8_t> visited(count, 0);
        std::vector<uint32_t> stack{idToIndex[outRootId]};
        uint32_t reached = 0;
        while (!stack.empty()) {
            const uint32_t cur = stack.back();
            stack.pop_back();
            if (visited[cur]) return MMS_E_ARGUMENT;
            visited[cur] = 1;
            ++reached;
            for (const uint32_t ci : children[cur]) stack.push_back(ci);
        }
        return reached == count ? MMS_OK : MMS_E_ARGUMENT;
    }
    void RemoveDockPanelIfPresent(std::string_view elementId) {
        auto it = std::find_if(dockNodes.begin(), dockNodes.end(), [&](const MmsUiDockNodeV1& n) {
            return n.kind == MMS_UI_DOCK_NODE_PANEL &&
                   std::string_view(n.elementId, strnlen(n.elementId, MMS_UI_DOCK_ID_MAX)) == elementId;
        });
        if (it == dockNodes.end()) return;
        const uint32_t removedId = it->nodeId;
        const uint32_t parentId = it->parentId;
        dockNodes.erase(it);
        if (!parentId) {
            dockNodes.clear();
            dockRootNodeId = 0;
            return;
        }
        auto findNode = [&](uint32_t id) -> MmsUiDockNodeV1* {
            for (auto& n : dockNodes) if (n.nodeId == id) return &n;
            return nullptr;
        };
        std::vector<uint32_t> siblings;
        for (const auto& n : dockNodes) if (n.parentId == parentId) siblings.push_back(n.nodeId);
        if (auto* parent = findNode(parentId)) {
            if (parent->kind == MMS_UI_DOCK_NODE_TAB_GROUP) {
                if (!siblings.empty()) {
                    if (parent->activeIndex >= siblings.size()) parent->activeIndex = uint32_t(siblings.size() - 1);
                    return;
                }
                // Empty tab group: remove it and collapse its parent if SPLIT.
                const uint32_t gpId = parent->parentId;
                dockNodes.erase(std::remove_if(dockNodes.begin(), dockNodes.end(),
                    [&](const MmsUiDockNodeV1& n) { return n.nodeId == parentId; }), dockNodes.end());
                if (!gpId) { dockRootNodeId = 0; return; }
                std::vector<uint32_t> gpSibs;
                for (const auto& n : dockNodes) if (n.parentId == gpId) gpSibs.push_back(n.nodeId);
                if (auto* gp = findNode(gpId); gp && gp->kind == MMS_UI_DOCK_NODE_SPLIT && gpSibs.size() == 1) {
                    const uint32_t ggpId = gp->parentId;
                    if (auto* survivor = findNode(gpSibs[0])) {
                        survivor->parentId = ggpId;
                        if (!ggpId) dockRootNodeId = survivor->nodeId;
                    }
                    dockNodes.erase(std::remove_if(dockNodes.begin(), dockNodes.end(),
                        [&](const MmsUiDockNodeV1& n) { return n.nodeId == gpId; }), dockNodes.end());
                }
            } else if (parent->kind == MMS_UI_DOCK_NODE_SPLIT && siblings.size() == 1) {
                const uint32_t gpId = parent->parentId;
                if (auto* survivor = findNode(siblings[0])) {
                    survivor->parentId = gpId;
                    if (!gpId) dockRootNodeId = survivor->nodeId;
                }
                dockNodes.erase(std::remove_if(dockNodes.begin(), dockNodes.end(),
                    [&](const MmsUiDockNodeV1& n) { return n.nodeId == parentId; }), dockNodes.end());
            }
        }
        (void)removedId;
    }
    struct ShellEntry {
        UiClient* owner = nullptr;
        MmsHandle handle = 0;
        std::string id;
        void* context = nullptr;
        uint32_t flags = 0;
        MmsResult (MMS_CALL *onActivate)(void*, uintptr_t) = nullptr;
        void (MMS_CALL *onDeactivate)(void*, uint32_t) = nullptr;
        int32_t (MMS_CALL *onNcHitTest)(void*, int32_t, int32_t) = nullptr;
        uint32_t (MMS_CALL *onViewportInput)(void*, uint32_t, int32_t, int32_t, uint32_t) = nullptr;
    };
    static constexpr uint32_t kKnownShellFlags =
        MMS_UI_SHELL_HIDE_NATIVE_CHROME | MMS_UI_SHELL_CUSTOM_VIEWPORT |
        MMS_UI_SHELL_CUSTOM_NCHITTEST | MMS_UI_SHELL_VIEWPORT_INPUT_POLICY |
        MMS_UI_SHELL_DX12_VIEWPORT_SURFACE;
    static constexpr uint32_t kKnownShellViewportFlags =
        MMS_UI_SHELL_VIEWPORT_VISIBLE | MMS_UI_SHELL_VIEWPORT_EXACT |
        MMS_UI_SHELL_VIEWPORT_INPUT_BLOCKED;
    static constexpr uint32_t kKnownShellSurfaceFlags =
        MMS_UI_SHELL_SURFACE_SAME_DEVICE | MMS_UI_SHELL_SURFACE_SHARED_NT_HANDLE |
        MMS_UI_SHELL_SURFACE_HAS_DEPTH | MMS_UI_SHELL_SURFACE_SRGB |
        MMS_UI_SHELL_SURFACE_HDR10 | MMS_UI_SHELL_SURFACE_PREMULTIPLIED;
    std::map<MmsHandle, ShellEntry> shells;
    WorkspaceShellHost shellHost;
    WorkspaceShellPanelHost shellPanelHost;
    WorkspaceShellSurfaceHost shellSurfaceHost;
    MmsHandle activeShell = 0;
    MmsHandle activeSurfaceLease = 0;
    MmsHandle nextSurfaceLease = 1;
    uint32_t shellActiveFlags = 0;
    bool shellHasViewport = false;
    MmsUiShellViewportV1 shellViewport{};
    uint64_t shellRevision = 1;
    uint64_t shellViewportRevision = 1;
    bool shellBusy = false;
    void DeactivateActiveShell(uint32_t reason) noexcept {
        if (!activeShell) return;
        const auto it = shells.find(activeShell);
        ShellEntry saved{};
        const bool hasEntry = it != shells.end();
        if (hasEntry) saved = it->second;
        activeShell = 0;
        shellActiveFlags = 0;
        shellHasViewport = false;
        shellViewport = {};
        ++shellRevision;
        if (activeSurfaceLease) {
            const MmsHandle lease = activeSurfaceLease;
            activeSurfaceLease = 0;
            if (shellSurfaceHost.release) {
                try { shellSurfaceHost.release(lease); } catch (...) {}
            }
        }
        if (shellPanelHost.unmountAll) {
            try { shellPanelHost.unmountAll(); } catch (...) {}
        }
        if (shellHost.apply) {
            try { (void)shellHost.apply(false, 0, false, {}); } catch (...) {}
        }
        if (hasEntry && saved.onDeactivate) {
            const bool prev = shellBusy;
            shellBusy = true;
            try { saved.onDeactivate(saved.context, reason); } catch (...) {}
            shellBusy = prev;
        }
    }
    void RetireShells(const UiClient& client) noexcept {
        if (activeShell) {
            const auto it = shells.find(activeShell);
            if (it != shells.end() && it->second.owner == &client)
                DeactivateActiveShell(MMS_UI_SHELL_DEACTIVATE_STOPPING);
        }
        for (auto it = shells.begin(); it != shells.end();) {
            if (it->second.owner == &client) it = shells.erase(it);
            else ++it;
        }
    }
    static bool ValidPresetName(const MmsString& raw, std::string& out) {
        if (!raw.data || !raw.bytes || raw.bytes >= MMS_UI_WORKSPACE_PRESET_NAME_MAX) return false;
        out.assign(raw.data, raw.bytes);
        for (unsigned char ch : out) if (ch < 0x20u || ch == 0x7fu) return false;
        return true;
    }
    uint32_t HiddenRegionMask() const noexcept {
        uint32_t mask = 0;
        for (const auto& l : regionLeases) if (l.handle) mask |= l.region;
        return mask;
    }
    void ReleaseAllRegions() noexcept {
        const uint32_t before = HiddenRegionMask();
        regionLeases = {};
        if (before && regionHandler) {
            try { (void)regionHandler(0); } catch (...) {}
        }
    }
    void RetireRegions(const UiClient& client) noexcept {
        const uint32_t before = HiddenRegionMask();
        for (auto& l : regionLeases) if (l.owner == &client) l = {};
        const uint32_t after = HiddenRegionMask();
        if (before != after && regionHandler) {
            try { (void)regionHandler(after); } catch (...) {}
        }
    }

    size_t FindCanvasRegion(MmsHandle handle) const noexcept {
        if (!handle) return kCanvasSlots;
        for (size_t s = 0; s < kCanvasSlots; ++s)
            if (canvases[s].region == handle) return s;
        return kCanvasSlots;
    }
    bool IsCanvasRegion(MmsHandle handle) const noexcept { return FindCanvasRegion(handle) < kCanvasSlots; }
    bool CanvasHasAny() const noexcept {
        for (size_t s = 0; s < kCanvasSlots; ++s)
            if (canvases[s].region && registry.Paint().HasCanvas(s)) return true;
        return false;
    }
    bool CanvasCurrent(size_t slot, const CanvasSourceInfo* current = nullptr) const noexcept {
        if (slot >= kCanvasSlots) return false;
        const auto& cv = canvases[slot];
        if (!cv.region || !workspaceEnabled || !registry.Paint().HasCanvas(slot) ||
            !cv.owner->workspaceAllowed || !cv.owner->inputActive || cv.owner->stopping) return false;
        if (slot == kCanvasCurve) {
            return current ? (current->slot == kCanvasCurve &&
                              std::memcmp(&current->curve, &cv.source.curve, sizeof(cv.source.curve)) == 0)
                           : registry.Catalog().CurveCurrent(*cv.owner, cv.source.curve);
        }
        return current ? (current->slot == slot &&
                          std::memcmp(&current->timeline, &cv.source.timeline, sizeof(cv.source.timeline)) == 0)
                       : registry.Catalog().TimelineCurrent(*cv.owner, cv.source.timeline);
    }
    MmsHandle CanvasHit(LPARAM lp) const noexcept {
        const POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        for (size_t s = 0; s < kCanvasSlots; ++s)
            if (canvases[s].region && PtInRect(&canvases[s].bounds, pt) && CanvasCurrent(s))
                return canvases[s].region;
        return 0;
    }
    // No callback from WM_PAINT, even on copy failure. A cancelled or
    // invalid canvas never falls back to an ordinary input registration.
    void InvalidateCanvas(size_t slot) noexcept {
        if (slot >= kCanvasSlots) return;
        const auto& cv = canvases[slot];
        if (!cv.region || !registry.Paint().HasCanvas(slot)) return;
        registry.Paint().ClearCanvas(slot);
        if (last.region == cv.region) {
            if (!pendingCancel) pendingCancel = MMS_UI_CANCEL_STALE;
            registry.RequestPresentation();
        }
    }
    void RemoveCanvas(size_t slot, uint32_t reason) noexcept {
        if (slot >= kCanvasSlots) return;
        auto& cv = canvases[slot];
        if (!cv.region) return;
        registry.Paint().ClearCanvas(slot);
        if (last.region == cv.region) Cancel(reason);
        if (busy || completing || last.region == cv.region) return;
        regions.erase(cv.region);
        cv = {};
    }
    void RemoveAllCanvases(uint32_t reason) noexcept {
        for (size_t s = 0; s < kCanvasSlots; ++s) RemoveCanvas(s, reason);
    }
    void ValidateCanvases() noexcept {
        for (size_t s = 0; s < kCanvasSlots; ++s)
            if (canvases[s].region && !CanvasCurrent(s)) RemoveCanvas(s, MMS_UI_CANCEL_STALE);
    }
    void RetireCanvases(const UiClient& client) noexcept {
        for (size_t s = 0; s < kCanvasSlots; ++s)
            if (canvases[s].owner == &client) RemoveCanvas(s, MMS_UI_CANCEL_STOPPING);
    }
    bool PaintCanvas(HDC dc, const RECT& dirty, const RECT& bounds, size_t slot) noexcept {
        if (GetCurrentThreadId() != thread || slot >= kCanvasSlots || !canvases[slot].region) return false;
        if (CanvasCurrent(slot) && registry.Paint().CopyCanvas(dc, dirty, bounds, slot)) return true;
        InvalidateCanvas(slot);
        return false;
    }
    MmsResult WorkspaceCheck(UiClient& client, bool mutation) const {
        if (const auto r = Check(client)) return r;
        if (!client.workspaceAllowed) return MMS_E_UNSUPPORTED;
        if (!client.inputActive) return MMS_E_NOT_READY;
        if (mutation && (busy || completing || registry.InCallback() || registry.Refresh().ReadOnlyCause()))
            return MMS_E_BUSY;
        return MMS_OK;
    }
    MmsResult CanvasSource(UiClient& client, const MmsUiTargetRefV1* target, uint64_t revision,
                           CanvasSourceInfo& out) const {
        out = {};
        const auto curveApi = registry.Catalog().CurveApi(client);
        MmsUiCurveViewV1 curve{Header<MmsUiCurveViewV1>()};
        const auto cr = curveApi.readView(curveApi.context, target, revision, &curve);
        if (cr == MMS_OK) {
            if (!(curve.flags & MMS_UI_CURVE_EDITABLE)) return MMS_E_NOT_READY;
            out.slot = kCanvasCurve;
            out.target = curve.target;
            out.geometryRevision = curve.geometryRevision;
            out.contentRevision = curve.curveRevision;
            out.curve = curve;
            return MMS_OK;
        }
        if (cr != MMS_E_UNSUPPORTED) return cr;
        const auto timelineApi = registry.Catalog().TimelineApi(client);
        MmsUiTimelineViewV1 tl{Header<MmsUiTimelineViewV1>()};
        const auto tr = timelineApi.readView(timelineApi.context, target, revision, &tl);
        if (tr != MMS_OK) return tr;
        if (tl.part == MMS_UI_TIMELINE_GRID) out.slot = kCanvasTimelineGrid;
        else if (tl.part == MMS_UI_TIMELINE_RULER) out.slot = kCanvasTimelineRuler;
        else if (tl.part == MMS_UI_TIMELINE_TRACKS) out.slot = kCanvasTimelineTracks;
        else return MMS_E_UNSUPPORTED;
        out.target = tl.target;
        out.geometryRevision = tl.geometryRevision;
        out.contentRevision = MixTimelineRevision(tl.scrollRevision, tl.rowsRevision);
        out.timeline = tl;
        return MMS_OK;
    }
    MmsResult QueryCanvas(UiClient& client, const MmsUiTargetRefV1* target, uint64_t revision,
                          MmsUiCanvasStateV1* out) {
        if (const auto r = WorkspaceCheck(client, false)) return r;
        if (!Valid(out)) return MMS_E_ARGUMENT;
        CanvasSourceInfo source{};
        if (const auto r = CanvasSource(client, target, revision, source)) return r;
        MmsUiCanvasStateV1 state{Header<MmsUiCanvasStateV1>(), source.contentRevision, MMS_UI_CANVAS_AVAILABLE};
        if (!workspaceEnabled) state.status = MMS_UI_CANVAS_DISABLED;
        else if (CanvasCurrent(source.slot)) {
            const auto& cv = canvases[source.slot];
            state.status = cv.owner == &client ? MMS_UI_CANVAS_OWNED : MMS_UI_CANVAS_OCCUPIED;
            if (cv.owner == &client) state.region = cv.region;
        }
        *out = state;
        return MMS_OK;
    }
    MmsResult CanvasSnapshot(size_t slot, MmsUiCanvasMapV1& map, const MmsUiCanvasPartV1*& parts) const noexcept {
        const auto& cv = canvases[slot];
        map = {Header<MmsUiCanvasMapV1>(), cv.source.target, cv.source.geometryRevision,
               cv.source.contentRevision};
        return registry.Paint().ReadCanvasMap(map, parts, slot);
    }
    MmsResult ReadCanvasMap(UiClient& client, const MmsUiTargetRefV1* target, uint64_t geometry,
                            uint64_t content, MmsUiCanvasMapV1* out) const {
        if (const auto r = Check(client)) return r;
        if (!Valid(out) || !content) return MMS_E_ARGUMENT;
        CanvasSourceInfo source{};
        if (const auto r = CanvasSource(client, target, geometry, source)) return r;
        if (source.contentRevision != content) return MMS_E_STALE;
        if (!CanvasCurrent(source.slot, &source)) return MMS_E_NOT_FOUND;
        MmsUiCanvasMapV1 map{};
        const MmsUiCanvasPartV1* parts = nullptr;
        if (const auto r = CanvasSnapshot(source.slot, map, parts)) return r;
        *out = map;
        return MMS_OK;
    }
    MmsResult CanvasPart(UiClient& client, const MmsUiCanvasMapV1* expected, uint32_t id,
                         const MmsUiGeometryPointV1* point, MmsUiCanvasPartV1* out) const {
        if (const auto r = Check(client)) return r;
        if (!Valid(expected) || !out) return MMS_E_ARGUMENT;
        if (point && (!std::isfinite(point->x) || !std::isfinite(point->y))) return MMS_E_ARGUMENT;
        size_t slot = kCanvasSlots;
        for (size_t s = 0; s < kCanvasSlots; ++s) {
            if (canvases[s].region && canvases[s].source.target.element == expected->target.element) {
                slot = s;
                break;
            }
        }
        if (slot >= kCanvasSlots || !CanvasCurrent(slot)) return MMS_E_STALE;
        if (!point && !UiPaintLayers::ValidCanvasPartId(slot, id))
            return MMS_E_ARGUMENT;
        MmsUiCanvasMapV1 map{};
        const MmsUiCanvasPartV1* parts = nullptr;
        if (const auto r = CanvasSnapshot(slot, map, parts)) return r;
        if (std::memcmp(&map, expected, sizeof(map)) != 0) return MMS_E_STALE;
        const MmsUiCanvasPartV1* match = nullptr;
        for (uint32_t i = 0; i < map.partCount; ++i) {
            const auto& p = parts[i];
            if (point ? point->x < p.left || point->x >= p.right || point->y < p.top || point->y >= p.bottom :
                        p.id != id) continue;
            if (match) return MMS_E_CONFLICT;
            match = &p;
        }
        if (!match) return MMS_E_NOT_FOUND;
        *out = *match;
        return MMS_OK;
    }
    static bool ValidCanvasFrame(const MmsUiCanvasFrameV1* frame) noexcept {
        return Valid(frame) && Valid(&frame->paint) && Valid(&frame->paint.target) && frame->contentRevision;
    }
    MmsResult MountCanvas(UiClient& client, const MmsUiCanvasFrameV1* frame,
                          void* user, MmsUiPointerCallbackV1 callback, MmsHandle* out) {
        if (const auto r = WorkspaceCheck(client, true)) return r;
        if (!workspaceEnabled) return MMS_E_UNSUPPORTED;
        if (!out || !callback || !ValidCanvasFrame(frame)) return MMS_E_ARGUMENT;
        if (last.region || GetCapture()) return MMS_E_BUSY;
        CanvasSourceInfo source{};
        if (const auto r = CanvasSource(client, &frame->paint.target, frame->paint.geometryRevision, source)) return r;
        if (source.contentRevision != frame->contentRevision) return MMS_E_STALE;
        const size_t slot = source.slot;
        if (canvases[slot].region) {
            if (CanvasCurrent(slot)) return MMS_E_CONFLICT;
            RemoveCanvas(slot, MMS_UI_CANCEL_STALE);
        }
        MmsUiGeometrySnapshotV1 g{};
        HostCurveClip clip{};
        if (const auto r = registry.Catalog().PaintGeometry(source.target, source.geometryRevision, g, &clip)) return r;
        const MmsUiInputRegionV1 desc{Header<MmsUiInputRegionV1>(), g.target, g.geometryRevision,
                                     0, 0, g.widthDip, g.heightDip, user, callback};
        MmsHandle handle = 0;
        if (const auto r = Register(client, &desc, &handle, 0)) return r;
        // No externally visible frame or callback on a failed first publish.
        const auto result = Boundary([&] { return registry.Paint().SetCanvas(client, *frame, 0, slot); });
        if (result) { regions.erase(handle); return result; }
        canvases[slot] = {&client, handle, source, {LONG(g.originPx.x), LONG(g.originPx.y), clip.rightPx, clip.bottomPx}};
        *out = handle;
        return MMS_OK;
    }
    MmsResult CanvasOwner(UiClient& client, MmsHandle handle, size_t& slot, bool preview = false) const {
        if (const auto r = WorkspaceCheck(client, !preview)) return r;
        if (!handle) return MMS_E_ARGUMENT;
        slot = FindCanvasRegion(handle);
        if (slot >= kCanvasSlots) return MMS_E_NOT_FOUND;
        return canvases[slot].owner == &client ? MMS_OK : MMS_E_ARGUMENT;
    }
    MmsResult PresentCanvas(UiClient& client, MmsHandle handle, const MmsUiCanvasFrameV1* frame, bool preview) {
        size_t slot = kCanvasSlots;
        if (const auto r = CanvasOwner(client, handle, slot, preview)) return r;
        if (!ValidCanvasFrame(frame)) return MMS_E_ARGUMENT;
        const auto& cv = canvases[slot];
        const auto& paint = frame->paint;
        if (paint.target.element != cv.source.target.element) return MMS_E_ARGUMENT;
        if (paint.target.instanceGeneration != cv.source.target.instanceGeneration ||
            paint.target.projectEpoch != cv.source.target.projectEpoch ||
            paint.geometryRevision != cv.source.geometryRevision ||
            frame->contentRevision != cv.source.contentRevision ||
            !CanvasCurrent(slot)) return MMS_E_STALE;
        return registry.Paint().SetCanvas(client, *frame, preview ? handle : 0, slot);
    }
    MmsResult ReleaseCanvas(UiClient& client, MmsHandle handle) {
        size_t slot = kCanvasSlots;
        if (const auto r = CanvasOwner(client, handle, slot)) return r;
        RemoveCanvas(slot, MMS_UI_CANCEL_RELEASE);
        return MMS_OK;
    }
    MmsResult QueryRegions(UiClient& client, uint32_t* supported, uint32_t* hidden, uint32_t* owned) const {
        if (const auto r = WorkspaceCheck(client, false)) return r;
        if (!supported && !hidden && !owned) return MMS_E_ARGUMENT;
        uint32_t h = 0, o = 0;
        for (const auto& l : regionLeases) {
            if (!l.handle) continue;
            h |= l.region;
            if (l.owner == &client) o |= l.region;
        }
        if (supported) *supported = workspaceEnabled ? kSupportedRegions : 0u;
        if (hidden) *hidden = h;
        if (owned) *owned = o;
        return MMS_OK;
    }
    MmsResult AcquireRegion(UiClient& client, uint32_t region, MmsHandle* out) {
        if (const auto r = WorkspaceCheck(client, true)) return r;
        if (!workspaceEnabled) return MMS_E_UNSUPPORTED;
        if (!out || !region || (region & ~kKnownRegions) || (region & (region - 1u))) return MMS_E_ARGUMENT;
        if (!(region & kSupportedRegions)) return MMS_E_UNSUPPORTED;
        const size_t idx = (region == MMS_UI_WORKSPACE_REGION_SIDEBAR) ? 0 : 1;
        if (regionLeases[idx].handle) return MMS_E_CONFLICT;
        MmsHandle handle = 0;
        if (const auto r = registry.Catalog().ReservePresentationHandle(handle)) return r;
        if (region == MMS_UI_WORKSPACE_REGION_BOTTOM && canvases[kCanvasCurve].region)
            RemoveCanvas(kCanvasCurve, MMS_UI_CANCEL_STALE);
        if (region == MMS_UI_WORKSPACE_REGION_SIDEBAR) {
            if (canvases[kCanvasTimelineGrid].region) RemoveCanvas(kCanvasTimelineGrid, MMS_UI_CANCEL_STALE);
            if (canvases[kCanvasTimelineRuler].region) RemoveCanvas(kCanvasTimelineRuler, MMS_UI_CANCEL_STALE);
            if (canvases[kCanvasTimelineTracks].region) RemoveCanvas(kCanvasTimelineTracks, MMS_UI_CANCEL_STALE);
        }
        regionLeases[idx] = {&client, handle, region};
        if (regionHandler) {
            const auto r = Boundary([&] { return regionHandler(HiddenRegionMask()); });
            if (r) {
                regionLeases[idx] = {};
                return r;
            }
        }
        *out = handle;
        return MMS_OK;
    }
    MmsResult ReleaseRegion(UiClient& client, MmsHandle handle) {
        if (const auto r = WorkspaceCheck(client, true)) return r;
        if (!handle) return MMS_E_ARGUMENT;
        for (auto& l : regionLeases) {
            if (l.handle != handle) continue;
            if (l.owner != &client) return MMS_E_ARGUMENT;
            const auto saved = l;
            l = {};
            if (regionHandler) {
                const auto r = Boundary([&] { return regionHandler(HiddenRegionMask()); });
                if (r) { l = saved; return r; }
            }
            return MMS_OK;
        }
        return MMS_E_NOT_FOUND;
    }
    MmsResult OpenFloatingWindow(UiClient& client, const MmsUiFloatingWindowDescV1* desc, MmsHandle* out) {
        if (const auto r = WorkspaceCheck(client, true)) return r;
        if (!workspaceEnabled || !floatingHost.open) return MMS_E_UNSUPPORTED;
        if (!Valid(desc) || !out || desc->reserved || (desc->flags & ~kKnownFloatingFlags)) return MMS_E_ARGUMENT;
        if (!desc->width || !desc->height || desc->width > kMaxFloatingExtent || desc->height > kMaxFloatingExtent)
            return MMS_E_ARGUMENT;
        if (!desc->elementId.data || !desc->elementId.bytes || desc->elementId.bytes > 128) return MMS_E_ARGUMENT;
        if (desc->title.bytes && (!desc->title.data || desc->title.bytes > 256)) return MMS_E_ARGUMENT;
        const std::string elementId = String(desc->elementId);
        const std::string title = desc->title.bytes ? String(desc->title) : std::string{};
        if (elementId.find('\0') != std::string::npos || title.find('\0') != std::string::npos)
            return MMS_E_ARGUMENT;
        const auto elem = registry.elements.find(elementId);
        if (elem == registry.elements.end()) return MMS_E_NOT_FOUND;
        if (elem->second.nativeObserved || elem->second.desc.kind != MMS_UI_PANEL) return MMS_E_UNSUPPORTED;
        if (elem->second.owner != &client) return MMS_E_ARGUMENT;
        if (!registry.surfaces.count(String(elem->second.desc.surfaceId))) return MMS_E_NOT_FOUND;
        size_t ownedCount = 0;
        for (const auto& [h, lease] : floatingLeases) {
            if (lease.elementId == elementId) return MMS_E_CONFLICT;
            if (lease.owner == &client) ++ownedCount;
        }
        if (ownedCount >= kMaxFloatingPerClient) return MMS_E_MEMORY;
        MmsHandle handle = 0;
        if (const auto r = registry.Catalog().ReservePresentationHandle(handle)) return r;
        floatingLeases.emplace(handle, FloatingLease{&client, handle, elementId});
        const auto r = Boundary([&] {
            return floatingHost.open(handle, elementId, title, desc->x, desc->y, desc->width, desc->height, desc->flags);
        });
        if (r) {
            floatingLeases.erase(handle);
            return r;
        }
        *out = handle;
        return MMS_OK;
    }
    MmsResult CloseFloatingWindow(UiClient& client, MmsHandle handle) {
        if (const auto r = WorkspaceCheck(client, true)) return r;
        if (!handle) return MMS_E_ARGUMENT;
        const auto it = floatingLeases.find(handle);
        if (it == floatingLeases.end()) return MMS_E_NOT_FOUND;
        if (it->second.owner != &client) return MMS_E_ARGUMENT;
        const auto saved = it->second;
        floatingLeases.erase(it);
        if (floatingHost.close) {
            const auto r = Boundary([&] { return floatingHost.close(handle); });
            if (r && r != MMS_E_NOT_FOUND) {
                floatingLeases.emplace(handle, saved);
                return r;
            }
        }
        return MMS_OK;
    }
    MmsResult SetFloatingBounds(UiClient& client, MmsHandle handle, int32_t x, int32_t y,
                                uint32_t width, uint32_t height, uint32_t flags) {
        if (const auto r = WorkspaceCheck(client, true)) return r;
        if (!handle || !flags || (flags & ~kKnownBoundsFlags)) return MMS_E_ARGUMENT;
        if ((flags & MMS_UI_FLOATING_BOUNDS_SIZE) &&
            (!width || !height || width > kMaxFloatingExtent || height > kMaxFloatingExtent))
            return MMS_E_ARGUMENT;
        const auto it = floatingLeases.find(handle);
        if (it == floatingLeases.end()) return MMS_E_NOT_FOUND;
        if (it->second.owner != &client) return MMS_E_ARGUMENT;
        if (!floatingHost.setBounds) return MMS_E_UNSUPPORTED;
        return Boundary([&] { return floatingHost.setBounds(handle, x, y, width, height, flags); });
    }
    MmsResult QueryFloatingWindow(UiClient& client, MmsHandle handle, MmsUiFloatingWindowStateV1* out) const {
        if (const auto r = WorkspaceCheck(client, false)) return r;
        if (!handle || !Valid(out)) return MMS_E_ARGUMENT;
        const auto it = floatingLeases.find(handle);
        if (it == floatingLeases.end()) return MMS_E_NOT_FOUND;
        if (it->second.owner != &client) return MMS_E_ARGUMENT;
        if (!floatingHost.query) return MMS_E_UNSUPPORTED;
        MmsUiFloatingWindowStateV1 state{Header<MmsUiFloatingWindowStateV1>()};
        const auto r = Boundary([&] { return floatingHost.query(handle, state); });
        if (r) return r;
        state.h = Header<MmsUiFloatingWindowStateV1>();
        *out = state;
        return MMS_OK;
    }
    MmsResult SavePreset(UiClient& client, MmsString rawName) {
        if (const auto r = WorkspaceCheck(client, true)) return r;
        if (!workspaceEnabled) return MMS_E_UNSUPPORTED;
        std::string name;
        if (!ValidPresetName(rawName, name)) return MMS_E_ARGUMENT;
        if (!presets.count(name) && presets.size() >= MMS_UI_WORKSPACE_PRESET_MAX_COUNT) return MMS_E_MEMORY;
        std::string json = registry.ExportPreferences();
        if (json.size() > MMS_UI_WORKSPACE_PRESET_MAX_JSON) return MMS_E_MEMORY;
        presets[name] = WorkspacePreset{std::move(json), HiddenRegionMask(), nextPresetRevision++, dockNodes, dockRootNodeId};
        return MMS_OK;
    }
    MmsResult ApplyPreset(UiClient& client, MmsString rawName) {
        if (const auto r = WorkspaceCheck(client, true)) return r;
        if (!workspaceEnabled) return MMS_E_UNSUPPORTED;
        std::string name;
        if (!ValidPresetName(rawName, name)) return MMS_E_ARGUMENT;
        const auto it = presets.find(name);
        if (it == presets.end()) return MMS_E_NOT_FOUND;
        const auto r = registry.ImportPreferences(it->second.json);
        if (r) return r;
        dockNodes = it->second.dockNodes;
        dockRootNodeId = it->second.dockRootNodeId;
        SyncDockTombstones();
        ++dockTreeRevision;
        return MMS_OK;
    }
    MmsResult DeletePreset(UiClient& client, MmsString rawName) {
        if (const auto r = WorkspaceCheck(client, true)) return r;
        if (!workspaceEnabled) return MMS_E_UNSUPPORTED;
        std::string name;
        if (!ValidPresetName(rawName, name)) return MMS_E_ARGUMENT;
        return presets.erase(name) ? MMS_OK : MMS_E_NOT_FOUND;
    }
    MmsResult ListPresets(UiClient& client, MmsUiWorkspacePresetInfoV1* out,
                          uint32_t capacity, uint32_t* count) const {
        if (const auto r = WorkspaceCheck(client, false)) return r;
        if (!count || (capacity && !out)) return MMS_E_ARGUMENT;
        const uint32_t total = uint32_t(presets.size());
        *count = total;
        if (!out && !capacity) return MMS_OK;
        if (capacity < total) return MMS_E_MEMORY;
        uint32_t i = 0;
        for (const auto& [name, preset] : presets) {
            MmsUiWorkspacePresetInfoV1 info{Header<MmsUiWorkspacePresetInfoV1>()};
            std::memcpy(info.name, name.data(), name.size());
            info.name[name.size()] = '\0';
            info.nameBytes = uint32_t(name.size());
            info.hiddenRegions = preset.hiddenRegions;
            info.revision = preset.revision;
            out[i++] = info;
        }
        return MMS_OK;
    }
    MmsResult ExportPresetJson(UiClient& client, MmsString rawName, char* out,
                               uint32_t capacity, uint32_t* written) const {
        if (const auto r = WorkspaceCheck(client, false)) return r;
        if (!written || (capacity && !out)) return MMS_E_ARGUMENT;
        std::string liveJson;
        const std::string* source = nullptr;
        if (!rawName.bytes) {
            if (rawName.data && rawName.bytes) return MMS_E_ARGUMENT;
            liveJson = registry.ExportPreferences();
            source = &liveJson;
        } else {
            std::string name;
            if (!ValidPresetName(rawName, name)) return MMS_E_ARGUMENT;
            const auto it = presets.find(name);
            if (it == presets.end()) return MMS_E_NOT_FOUND;
            source = &it->second.json;
        }
        const uint32_t bytes = uint32_t(source->size());
        *written = bytes;
        if (!out && !capacity) return MMS_OK;
        if (capacity < bytes) return MMS_E_MEMORY;
        if (bytes) std::memcpy(out, source->data(), bytes);
        return MMS_OK;
    }
    MmsResult ImportPresetJson(UiClient& client, MmsString rawName, MmsString rawJson) {
        if (const auto r = WorkspaceCheck(client, true)) return r;
        if (!workspaceEnabled) return MMS_E_UNSUPPORTED;
        std::string name;
        if (!ValidPresetName(rawName, name)) return MMS_E_ARGUMENT;
        if (!rawJson.data || !rawJson.bytes || rawJson.bytes > MMS_UI_WORKSPACE_PRESET_MAX_JSON)
            return MMS_E_ARGUMENT;
        if (!presets.count(name) && presets.size() >= MMS_UI_WORKSPACE_PRESET_MAX_COUNT) return MMS_E_MEMORY;
        const std::string_view json(rawJson.data, rawJson.bytes);
        if (const auto r = registry.ValidatePreferences(json)) return r;
        presets[name] = WorkspacePreset{std::string(json), 0u, nextPresetRevision++, {}, 0u};
        return MMS_OK;
    }
    MmsResult QueryDockTree(UiClient& client, MmsUiDockTreeInfoV1* info,
                            MmsUiDockNodeV1* nodes, uint32_t capacity, uint32_t* count) {
        if (const auto r = WorkspaceCheck(client, false)) return r;
        if (!info || !Valid(info) || !count || (capacity && !nodes)) return MMS_E_ARGUMENT;
        SyncDockTombstones();
        const uint32_t total = uint32_t(dockNodes.size());
        info->h = Header<MmsUiDockTreeInfoV1>();
        info->treeRevision = dockTreeRevision;
        info->nodeCount = total;
        info->rootNodeId = dockRootNodeId;
        *count = total;
        if (!nodes && !capacity) return MMS_OK;
        if (capacity < total) return MMS_E_MEMORY;
        if (total) std::memcpy(nodes, dockNodes.data(), total * sizeof(MmsUiDockNodeV1));
        return MMS_OK;
    }
    MmsResult SetDockTree(UiClient& client, const MmsUiDockNodeV1* nodes,
                          uint32_t count, uint64_t expectedRevision) {
        if (const auto r = WorkspaceCheck(client, true)) return r;
        if (!workspaceEnabled) return MMS_E_UNSUPPORTED;
        SyncDockTombstones();
        if (expectedRevision && expectedRevision != dockTreeRevision) return MMS_E_STALE;
        uint32_t newRoot = 0, maxId = 0;
        if (const auto r = ValidateDockTree(nodes, count, newRoot, maxId)) return r;
        std::vector<MmsUiDockNodeV1> next;
        next.reserve(count);
        for (uint32_t i = 0; i < count; ++i) {
            MmsUiDockNodeV1 n = nodes[i];
            n.h = Header<MmsUiDockNodeV1>();
            if (n.kind == MMS_UI_DOCK_NODE_PANEL) {
                const bool live = IsLiveDockPanel(std::string_view(n.elementId, strnlen(n.elementId, MMS_UI_DOCK_ID_MAX)));
                if (live) n.flags &= ~MMS_UI_DOCK_NODE_FLAG_TOMBSTONE;
                else n.flags |= MMS_UI_DOCK_NODE_FLAG_TOMBSTONE;
            }
            next.push_back(n);
        }
        dockNodes = std::move(next);
        dockRootNodeId = newRoot;
        if (maxId >= nextDockNodeId) nextDockNodeId = maxId + 1;
        ++dockTreeRevision;
        return MMS_OK;
    }
    MmsResult DockPanel(UiClient& client, MmsString rawElementId, uint32_t targetNodeId,
                        uint32_t zone, float splitRatio, uint32_t* outNodeId) {
        if (const auto r = WorkspaceCheck(client, true)) return r;
        if (!workspaceEnabled) return MMS_E_UNSUPPORTED;
        if (!rawElementId.data || !rawElementId.bytes || rawElementId.bytes >= MMS_UI_DOCK_ID_MAX)
            return MMS_E_ARGUMENT;
        if (zone < MMS_UI_DOCK_ZONE_LEFT || zone > MMS_UI_DOCK_ZONE_CENTER) return MMS_E_ARGUMENT;
        if (zone != MMS_UI_DOCK_ZONE_CENTER &&
            (!std::isfinite(splitRatio) || splitRatio < 0.05f || splitRatio > 0.95f))
            return MMS_E_ARGUMENT;
        const std::string_view elemId(rawElementId.data, rawElementId.bytes);
        if (elemId.find('\0') != std::string_view::npos) return MMS_E_ARGUMENT;
        // Validate target before mutating existing tree.
        const auto savedNodes = dockNodes;
        const uint32_t savedRoot = dockRootNodeId;
        const uint32_t savedNextId = nextDockNodeId;
        auto rollback = [&] {
            dockNodes = savedNodes;
            dockRootNodeId = savedRoot;
            nextDockNodeId = savedNextId;
        };
        RemoveDockPanelIfPresent(elemId);
        MmsUiDockNodeV1 panel{Header<MmsUiDockNodeV1>()};
        panel.nodeId = nextDockNodeId++;
        panel.kind = MMS_UI_DOCK_NODE_PANEL;
        panel.flags = MMS_UI_DOCK_NODE_FLAG_CLOSABLE |
                      (IsLiveDockPanel(elemId) ? 0u : MMS_UI_DOCK_NODE_FLAG_TOMBSTONE);
        std::memcpy(panel.elementId, elemId.data(), elemId.size());
        panel.elementId[elemId.size()] = '\0';

        if (dockNodes.empty()) {
            if (targetNodeId != 0) { rollback(); return MMS_E_NOT_FOUND; }
            panel.parentId = 0;
            dockNodes.push_back(panel);
            dockRootNodeId = panel.nodeId;
            ++dockTreeRevision;
            if (outNodeId) *outNodeId = panel.nodeId;
            return MMS_OK;
        }
        const uint32_t effectiveTarget = targetNodeId ? targetNodeId : dockRootNodeId;
        auto targetIt = std::find_if(dockNodes.begin(), dockNodes.end(),
            [&](const MmsUiDockNodeV1& n) { return n.nodeId == effectiveTarget; });
        if (targetIt == dockNodes.end()) { rollback(); return MMS_E_NOT_FOUND; }
        const size_t targetIdx = size_t(targetIt - dockNodes.begin());

        if (zone == MMS_UI_DOCK_ZONE_CENTER) {
            if (dockNodes[targetIdx].kind == MMS_UI_DOCK_NODE_TAB_GROUP) {
                if (dockNodes.size() + 1 > MMS_UI_DOCK_MAX_NODES) { rollback(); return MMS_E_MEMORY; }
                uint32_t childCount = 0;
                for (const auto& n : dockNodes) if (n.parentId == effectiveTarget) ++childCount;
                panel.parentId = effectiveTarget;
                dockNodes[targetIdx].activeIndex = childCount;
                dockNodes.push_back(panel);
            } else if (dockNodes[targetIdx].kind == MMS_UI_DOCK_NODE_PANEL) {
                if (dockNodes.size() + 2 > MMS_UI_DOCK_MAX_NODES) { rollback(); return MMS_E_MEMORY; }
                MmsUiDockNodeV1 group{Header<MmsUiDockNodeV1>()};
                group.nodeId = nextDockNodeId++;
                group.parentId = dockNodes[targetIdx].parentId;
                group.kind = MMS_UI_DOCK_NODE_TAB_GROUP;
                group.activeIndex = 1;
                if (!group.parentId) dockRootNodeId = group.nodeId;
                dockNodes[targetIdx].parentId = group.nodeId;
                panel.parentId = group.nodeId;
                dockNodes.push_back(group);
                dockNodes.push_back(panel);
            } else {
                rollback();
                return MMS_E_ARGUMENT;
            }
        } else {
            if (dockNodes.size() + 2 > MMS_UI_DOCK_MAX_NODES) { rollback(); return MMS_E_MEMORY; }
            MmsUiDockNodeV1 split{Header<MmsUiDockNodeV1>()};
            split.nodeId = nextDockNodeId++;
            split.parentId = dockNodes[targetIdx].parentId;
            split.kind = MMS_UI_DOCK_NODE_SPLIT;
            split.orientation = (zone == MMS_UI_DOCK_ZONE_LEFT || zone == MMS_UI_DOCK_ZONE_RIGHT)
                ? MMS_UI_DOCK_SPLIT_HORIZONTAL : MMS_UI_DOCK_SPLIT_VERTICAL;
            split.minExtentDip = 48u;
            split.splitRatio = splitRatio;
            if (!split.parentId) dockRootNodeId = split.nodeId;
            dockNodes[targetIdx].parentId = split.nodeId;
            panel.parentId = split.nodeId;
            if (zone == MMS_UI_DOCK_ZONE_LEFT || zone == MMS_UI_DOCK_ZONE_TOP) {
                dockNodes.insert(dockNodes.begin() + ptrdiff_t(targetIdx), panel);
                dockNodes.insert(dockNodes.begin() + ptrdiff_t(targetIdx), split);
            } else {
                dockNodes.push_back(split);
                dockNodes.push_back(panel);
            }
        }
        ++dockTreeRevision;
        if (outNodeId) *outNodeId = panel.nodeId;
        return MMS_OK;
    }
    MmsResult SetSplitRatio(UiClient& client, uint32_t splitNodeId, float ratio) {
        if (const auto r = WorkspaceCheck(client, true)) return r;
        if (!workspaceEnabled) return MMS_E_UNSUPPORTED;
        if (!splitNodeId || !std::isfinite(ratio) || ratio < 0.05f || ratio > 0.95f)
            return MMS_E_ARGUMENT;
        for (auto& n : dockNodes) {
            if (n.nodeId == splitNodeId) {
                if (n.kind != MMS_UI_DOCK_NODE_SPLIT) return MMS_E_ARGUMENT;
                n.splitRatio = ratio;
                ++dockTreeRevision;
                return MMS_OK;
            }
        }
        return MMS_E_NOT_FOUND;
    }
    MmsResult SetActiveTab(UiClient& client, uint32_t tabGroupNodeId, uint32_t activeIndex, uint32_t flags) {
        if (const auto r = WorkspaceCheck(client, true)) return r;
        if (!workspaceEnabled) return MMS_E_UNSUPPORTED;
        if (!tabGroupNodeId || (flags & ~(MMS_UI_DOCK_NODE_FLAG_PINNED | MMS_UI_DOCK_NODE_FLAG_CLOSABLE)))
            return MMS_E_ARGUMENT;
        MmsUiDockNodeV1* group = nullptr;
        for (auto& n : dockNodes) if (n.nodeId == tabGroupNodeId) { group = &n; break; }
        if (!group) return MMS_E_NOT_FOUND;
        if (group->kind != MMS_UI_DOCK_NODE_TAB_GROUP) return MMS_E_ARGUMENT;
        std::vector<MmsUiDockNodeV1*> tabs;
        for (auto& n : dockNodes) if (n.parentId == tabGroupNodeId) tabs.push_back(&n);
        if (activeIndex >= tabs.size()) return MMS_E_ARGUMENT;
        group->activeIndex = activeIndex;
        if (flags) {
            const uint32_t tombstone = tabs[activeIndex]->flags & MMS_UI_DOCK_NODE_FLAG_TOMBSTONE;
            tabs[activeIndex]->flags = flags | tombstone;
        }
        ++dockTreeRevision;
        return MMS_OK;
    }
    MmsResult ShellCheck(UiClient& client, bool mutate) const {
        if (const auto r = Check(client)) return r;
        if (!client.shellAllowed) return MMS_E_UNSUPPORTED;
        if (mutate && (registry.InCallback() || busy || completing || planning || shellBusy))
            return MMS_E_BUSY;
        return MMS_OK;
    }
    MmsResult RegisterShell(UiClient& client, const MmsUiShellDescV1* desc, MmsHandle* out) {
        if (const auto r = ShellCheck(client, true)) return r;
        if (!Valid(desc) || !out || desc->reserved || (desc->flags & ~kKnownShellFlags) ||
            !desc->onActivate || !desc->onDeactivate) return MMS_E_ARGUMENT;
        if ((desc->flags & MMS_UI_SHELL_CUSTOM_NCHITTEST) && !desc->onNcHitTest) return MMS_E_ARGUMENT;
        if ((desc->flags & MMS_UI_SHELL_VIEWPORT_INPUT_POLICY) && !desc->onViewportInput) return MMS_E_ARGUMENT;
        if (!desc->id.data || !desc->id.bytes || desc->id.bytes > 128) return MMS_E_ARGUMENT;
        const std::string id = String(desc->id);
        if (id.find('\0') != std::string::npos || id.rfind(client.id + ".", 0) != 0 ||
            id.size() <= client.id.size() + 1) return MMS_E_ARGUMENT;
        for (const auto& [h, e] : shells) if (e.id == id) return MMS_E_CONFLICT;
        MmsHandle handle = 0;
        if (const auto r = registry.Catalog().ReservePresentationHandle(handle)) return r;
        shells.emplace(handle, ShellEntry{&client, handle, id, desc->context, desc->flags,
                                          desc->onActivate, desc->onDeactivate,
                                          desc->onNcHitTest, desc->onViewportInput});
        *out = handle;
        return MMS_OK;
    }
    MmsResult UnregisterShell(UiClient& client, MmsHandle handle) {
        if (const auto r = ShellCheck(client, true)) return r;
        if (!handle) return MMS_E_ARGUMENT;
        const auto it = shells.find(handle);
        if (it == shells.end()) return MMS_E_NOT_FOUND;
        if (it->second.owner != &client) return MMS_E_ARGUMENT;
        if (activeShell == handle) return MMS_E_BUSY;
        shells.erase(it);
        return MMS_OK;
    }
    MmsResult ActivateShell(UiClient& client, MmsHandle handle) {
        if (const auto r = ShellCheck(client, true)) return r;
        if (!workspaceEnabled) return MMS_E_UNSUPPORTED;
        if (!handle) return MMS_E_ARGUMENT;
        const auto it = shells.find(handle);
        if (it == shells.end()) return MMS_E_NOT_FOUND;
        if (it->second.owner != &client) return MMS_E_ARGUMENT;
        if (activeShell) return MMS_E_CONFLICT;
        const ShellEntry entry = it->second;
        if (shellHost.apply) {
            const auto r = Boundary([&] { return shellHost.apply(true, entry.flags, false, {}); });
            if (r) return r;
        }
        activeShell = handle;
        shellActiveFlags = entry.flags;
        shellHasViewport = false;
        shellViewport = {};
        ++shellRevision;
        const uintptr_t mainHwnd = shellHost.mainWindow ? shellHost.mainWindow()
            : reinterpret_cast<uintptr_t>(registry.Paint().Window());
        struct BusyGuard { bool& b; ~BusyGuard() { b = false; } } guard{shellBusy};
        shellBusy = true;
        const auto r = Boundary([&] { return entry.onActivate(entry.context, mainHwnd); });
        if (r) {
            activeShell = 0;
            shellActiveFlags = 0;
            shellHasViewport = false;
            shellViewport = {};
            ++shellRevision;
            if (shellHost.apply) {
                try { (void)shellHost.apply(false, 0, false, {}); } catch (...) {}
            }
            return r;
        }
        return MMS_OK;
    }
    MmsResult DeactivateShell(UiClient& client, MmsHandle handle) {
        if (const auto r = ShellCheck(client, true)) return r;
        if (!handle) return MMS_E_ARGUMENT;
        const auto it = shells.find(handle);
        if (it == shells.end()) return MMS_E_NOT_FOUND;
        if (it->second.owner != &client) return MMS_E_ARGUMENT;
        if (activeShell != handle) return MMS_E_NOT_READY;
        DeactivateActiveShell(MMS_UI_SHELL_DEACTIVATE_REQUESTED);
        return MMS_OK;
    }
    MmsResult SetShellViewport(UiClient& client, MmsHandle handle, const MmsUiShellViewportV1* vp) {
        if (const auto r = ShellCheck(client, true)) return r;
        if (!handle || !Valid(vp) || vp->reserved || (vp->flags & ~kKnownShellViewportFlags))
            return MMS_E_ARGUMENT;
        const auto it = shells.find(handle);
        if (it == shells.end()) return MMS_E_NOT_FOUND;
        if (it->second.owner != &client) return MMS_E_ARGUMENT;
        if (activeShell != handle) return MMS_E_NOT_READY;
        if (!(shellActiveFlags & MMS_UI_SHELL_CUSTOM_VIEWPORT)) return MMS_E_UNSUPPORTED;
        if (vp->flags & MMS_UI_SHELL_VIEWPORT_VISIBLE) {
            if (vp->left >= vp->right || vp->top >= vp->bottom ||
                vp->left < -32768 || vp->top < -32768 || vp->right > 32768 || vp->bottom > 32768)
                return MMS_E_ARGUMENT;
        }
        const auto prevVp = shellViewport;
        const bool prevHas = shellHasViewport;
        shellViewport = *vp;
        shellHasViewport = true;
        if (shellHost.apply) {
            const auto r = Boundary([&] { return shellHost.apply(true, shellActiveFlags, true, shellViewport); });
            if (r) {
                shellViewport = prevVp;
                shellHasViewport = prevHas;
                return r;
            }
        }
        ++shellViewportRevision;
        return MMS_OK;
    }
    MmsResult QueryShellState(UiClient& client, MmsUiShellStateV1* out) const {
        if (const auto r = ShellCheck(client, false)) return r;
        if (!Valid(out)) return MMS_E_ARGUMENT;
        MmsUiShellStateV1 st{Header<MmsUiShellStateV1>()};
        st.active = activeShell ? 1u : 0u;
        st.enabled = workspaceEnabled ? 1u : 0u;
        st.flags = shellActiveFlags;
        if (activeShell) {
            const auto it = shells.find(activeShell);
            if (it != shells.end() && it->second.owner == &client) st.activeShell = activeShell;
        }
        st.shellRevision = shellRevision;
        st.viewportRevision = shellViewportRevision;
        *out = st;
        return MMS_OK;
    }
    bool ShellNcHitTest(int32_t screenX, int32_t screenY, int32_t& outHit) noexcept {
        if (!activeShell || !workspaceEnabled || shellBusy ||
            !(shellActiveFlags & MMS_UI_SHELL_CUSTOM_NCHITTEST)) return false;
        const auto it = shells.find(activeShell);
        if (it == shells.end() || !it->second.onNcHitTest) return false;
        const ShellEntry entry = it->second;
        struct BusyGuard { bool& b; ~BusyGuard() { b = false; } } guard{shellBusy};
        shellBusy = true;
        int32_t hit = MMS_UI_NCHIT_DEFAULT;
        try {
            hit = entry.onNcHitTest(entry.context, screenX, screenY);
        } catch (...) {
            return false;
        }
        const bool allowed = (hit == MMS_UI_NCHIT_CLIENT || hit == MMS_UI_NCHIT_CAPTION ||
            (hit >= MMS_UI_NCHIT_LEFT && hit <= MMS_UI_NCHIT_BOTTOMRIGHT));
        if (!allowed) return false;
        outHit = hit;
        return true;
    }
    bool ShellViewportInputConsumed(uint32_t message, int32_t clientX, int32_t clientY, uint32_t modifiers) noexcept {
        if (!activeShell || !workspaceEnabled || shellBusy) return false;
        if (shellHasViewport && ((shellViewport.flags & MMS_UI_SHELL_VIEWPORT_INPUT_BLOCKED) ||
                                 !(shellViewport.flags & MMS_UI_SHELL_VIEWPORT_VISIBLE)))
            return true;
        if (!(shellActiveFlags & MMS_UI_SHELL_VIEWPORT_INPUT_POLICY)) return false;
        const auto it = shells.find(activeShell);
        if (it == shells.end() || !it->second.onViewportInput) return false;
        const ShellEntry entry = it->second;
        struct BusyGuard { bool& b; ~BusyGuard() { b = false; } } guard{shellBusy};
        shellBusy = true;
        uint32_t disposition = MMS_UI_SHELL_INPUT_PASS_THROUGH;
        try {
            disposition = entry.onViewportInput(entry.context, message, clientX, clientY, modifiers);
        } catch (...) {
            return false;
        }
        return disposition == MMS_UI_SHELL_INPUT_CONSUME;
    }
    MmsResult VerifyActiveShellOwner(UiClient& client, MmsHandle handle) const {
        if (!handle) return MMS_E_ARGUMENT;
        const auto it = shells.find(handle);
        if (it == shells.end()) return MMS_E_NOT_FOUND;
        if (it->second.owner != &client) return MMS_E_ARGUMENT;
        if (activeShell != handle) return MMS_E_NOT_READY;
        return MMS_OK;
    }
    bool IsElementFloatingLease(const std::string& id) const noexcept {
        for (const auto& [h, l] : floatingLeases) if (l.elementId == id) return true;
        return false;
    }
    MmsResult ListShellPanels(UiClient& client, MmsHandle handle, MmsUiShellPanelInfoV1* out,
                              uint32_t capacity, uint32_t* count) const {
        if (const auto r = ShellCheck(client, false)) return r;
        if (const auto r = VerifyActiveShellOwner(client, handle)) return r;
        if (!count || (capacity && !out)) return MMS_E_ARGUMENT;
        std::vector<MmsUiShellPanelInfoV1> items;
        for (const auto& [id, rec] : registry.elements) {
            if (rec.nativeObserved || rec.desc.kind != MMS_UI_PANEL) continue;
            const std::string owner = String(rec.desc.ownerPlugin);
            if (id.size() >= sizeof(MmsUiShellPanelInfoV1::id) ||
                owner.size() >= sizeof(MmsUiShellPanelInfoV1::ownerPlugin)) continue;
            MmsUiShellPanelInfoV1 info{Header<MmsUiShellPanelInfoV1>()};
            std::memcpy(info.id, id.data(), id.size());
            info.id[id.size()] = '\0';
            info.idBytes = uint32_t(id.size());
            std::memcpy(info.ownerPlugin, owner.data(), owner.size());
            info.ownerPlugin[owner.size()] = '\0';
            info.ownerBytes = uint32_t(owner.size());
            if (shellPanelHost.isHosted && shellPanelHost.isHosted(id)) info.flags |= MMS_UI_SHELL_PANEL_HOSTED;
            if (IsElementFloatingLease(id)) info.flags |= MMS_UI_SHELL_PANEL_FLOATING;
            if (registry.EffectiveLayout(rec).visible) info.flags |= MMS_UI_SHELL_PANEL_VISIBLE;
            items.push_back(info);
        }
        const uint32_t total = uint32_t(items.size());
        *count = total;
        if (!out && !capacity) return MMS_OK;
        if (capacity < total) return MMS_E_MEMORY;
        for (uint32_t i = 0; i < total; ++i) out[i] = items[i];
        return MMS_OK;
    }
    MmsResult MountShellPanel(UiClient& client, MmsHandle handle, MmsString rawId,
                              uintptr_t parentWindow, const MmsUiRectV1* bounds,
                              uint32_t dpi, uint32_t visible) {
        if (const auto r = ShellCheck(client, true)) return r;
        if (const auto r = VerifyActiveShellOwner(client, handle)) return r;
        if (!shellPanelHost.mount) return MMS_E_UNSUPPORTED;
        if (!rawId.data || !rawId.bytes || rawId.bytes > 128 || !parentWindow || !bounds ||
            dpi < 48 || dpi > 960 || visible > 1u || bounds->width > 16384u || bounds->height > 16384u)
            return MMS_E_ARGUMENT;
        const std::string id = String(rawId);
        if (id.find('\0') != std::string::npos) return MMS_E_ARGUMENT;
        const auto elem = registry.elements.find(id);
        if (elem == registry.elements.end()) return MMS_E_NOT_FOUND;
        if (elem->second.nativeObserved || elem->second.desc.kind != MMS_UI_PANEL) return MMS_E_UNSUPPORTED;
        if (!registry.surfaces.count(String(elem->second.desc.surfaceId))) return MMS_E_NOT_FOUND;
        if (IsElementFloatingLease(id)) return MMS_E_CONFLICT;
        return Boundary([&] { return shellPanelHost.mount(id, parentWindow, *bounds, dpi, visible != 0); });
    }
    MmsResult UnmountShellPanel(UiClient& client, MmsHandle handle, MmsString rawId) {
        if (const auto r = ShellCheck(client, true)) return r;
        if (const auto r = VerifyActiveShellOwner(client, handle)) return r;
        if (!shellPanelHost.unmount) return MMS_E_UNSUPPORTED;
        if (!rawId.data || !rawId.bytes || rawId.bytes > 128) return MMS_E_ARGUMENT;
        const std::string id = String(rawId);
        if (id.find('\0') != std::string::npos) return MMS_E_ARGUMENT;
        return Boundary([&] { return shellPanelHost.unmount(id); });
    }
    MmsResult FocusShellPanel(UiClient& client, MmsHandle handle, MmsString rawId) {
        if (const auto r = ShellCheck(client, true)) return r;
        if (const auto r = VerifyActiveShellOwner(client, handle)) return r;
        if (!shellPanelHost.focus) return MMS_E_UNSUPPORTED;
        if (!rawId.data || !rawId.bytes || rawId.bytes > 128) return MMS_E_ARGUMENT;
        const std::string id = String(rawId);
        if (id.find('\0') != std::string::npos) return MMS_E_ARGUMENT;
        return Boundary([&] { return shellPanelHost.focus(id); });
    }
    MmsResult QueryShellViewportSurfaceCaps(UiClient& client, MmsHandle handle,
                                            uint32_t* capsMask, uint64_t* deviceGeneration) const {
        if (const auto r = ShellCheck(client, false)) return r;
        if (!handle || !capsMask || !deviceGeneration) return MMS_E_ARGUMENT;
        const auto it = shells.find(handle);
        if (it == shells.end()) return MMS_E_NOT_FOUND;
        if (it->second.owner != &client) return MMS_E_ARGUMENT;
        if (!shellSurfaceHost.queryCaps) {
            *capsMask = 0;
            *deviceGeneration = 0;
            return MMS_OK;
        }
        uint32_t caps = 0;
        uint64_t gen = 0;
        const auto r = Boundary([&] { return shellSurfaceHost.queryCaps(caps, gen); });
        if (r) return r;
        *capsMask = caps & kKnownShellSurfaceFlags;
        *deviceGeneration = gen;
        return MMS_OK;
    }
    MmsResult AcquireShellViewportSurface(UiClient& client, MmsHandle handle,
                                          MmsUiShellViewportSurfaceV1* out) {
        if (const auto r = ShellCheck(client, true)) return r;
        if (const auto r = VerifyActiveShellOwner(client, handle)) return r;
        if (!Valid(out)) return MMS_E_ARGUMENT;
        if (!(shellActiveFlags & MMS_UI_SHELL_DX12_VIEWPORT_SURFACE) || !shellSurfaceHost.acquire)
            return MMS_E_UNSUPPORTED;
        if (activeSurfaceLease) return MMS_E_BUSY;
        const MmsHandle lease = nextSurfaceLease++;
        MmsUiShellViewportSurfaceV1 surface{Header<MmsUiShellViewportSurfaceV1>()};
        const auto r = Boundary([&] { return shellSurfaceHost.acquire(lease, surface); });
        if (r) return r;
        if (!surface.width || !surface.height || !surface.deviceGeneration ||
            (surface.flags & ~kKnownShellSurfaceFlags) ||
            (!surface.colorResource && !surface.sharedColorHandle)) {
            if (shellSurfaceHost.release) {
                try { shellSurfaceHost.release(lease); } catch (...) {}
            }
            return MMS_E_FAILED;
        }
        surface.h = Header<MmsUiShellViewportSurfaceV1>();
        surface.lease = lease;
        surface.reserved = 0;
        activeSurfaceLease = lease;
        *out = surface;
        return MMS_OK;
    }
    MmsResult ReleaseShellViewportSurface(UiClient& client, MmsHandle handle, MmsHandle lease) {
        if (const auto r = ShellCheck(client, true)) return r;
        if (const auto r = VerifyActiveShellOwner(client, handle)) return r;
        if (!lease) return MMS_E_ARGUMENT;
        if (lease != activeSurfaceLease) return MMS_E_NOT_FOUND;
        activeSurfaceLease = 0;
        if (shellSurfaceHost.release) {
            try { shellSurfaceHost.release(lease); } catch (...) {}
        }
        return MMS_OK;
    }
