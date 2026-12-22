// Included inside UiInputRouter::Impl. Only the mounted surface root can
// originate a panel press. A captured gesture continues on the main window.
    PanelDispatcher panelDispatch;
    // A tab group can replace its visible child before an already consumed
    // press is released. Only its unmatched tail follows the mount.
    HWND consumedMount = nullptr;
    bool settingHostFocus = false;

    static bool PanelEnabled(const PanelInputTarget& panel) noexcept {
        if (!panel.root || !IsWindowVisible(panel.root) || IsIconic(panel.host)) return false;
        for (HWND h = panel.root; h; h = GetParent(h)) {
            if (!IsWindowEnabled(h)) return false;
            if (h == panel.host) return true;
            if (!(GetWindowLongPtrW(h, GWL_STYLE) & WS_CHILD)) return false;
        }
        return false;
    }

    static bool PanelPoint(HWND root, HWND host, POINT& px) noexcept {
        // Clip at every ancestor, including a scrolled workspace. Do not
        // repack the translated main-client point into a 16-bit LPARAM.
        HWND descendant = nullptr;
        for (HWND h = root; h; h = GetParent(h)) {
            RECT rect{};
            if (!GetClientRect(h, &rect) || !PtInRect(&rect, px)) return false;
            const HWND hit = ChildWindowFromPointEx(h, px, CWP_SKIPINVISIBLE);
            if (hit != (descendant ? descendant : h)) return false;
            if (h == host) return true;
            const HWND parent = GetParent(h);
            if (!parent || !(GetWindowLongPtrW(h, GWL_STYLE) & WS_CHILD)) return false;
            SetLastError(ERROR_SUCCESS);
            if (!MapWindowPoints(h, parent, &px, 1) && GetLastError() != ERROR_SUCCESS) return false;
            descendant = h;
        }
        return false;
    }

    bool PanelMessage(HWND root, MmsHandle element, uint64_t instance, UINT message, WPARAM wp, LPARAM lp) {
#if defined(MMS_ENABLE_UI_GESTURES) && MMS_ENABLE_UI_GESTURES
        if (IsGestureMessage(message)) {
            const auto stream = streams.find(root);
            if (stream == streams.end() || stream->second.instance != instance || !panelDispatch) return false;
            return panelDispatch(stream->second.host, root, message, wp, lp);
        }
        if (gesture.binding && gesture.root == root) {
            if (const auto reason = GestureInterruption(message, wp, lp)) {
                CancelGesture(reason);
                if (reason == MMS_UI_CANCEL_ESCAPE) return true;
            } else if (message == WM_WINDOWPOSCHANGED) ValidateGesture();
        }
#endif
        if (message == WM_LBUTTONDOWN || message == WM_LBUTTONDBLCLK) {
            // A delayed press on an old surface must not cancel a live gesture
            // on another surface or the native timeline.
            if (!panelDispatch || last.region || busy || completing || GetCapture()) return false;
            if (consumeUp) { consumeUp = false; consumedMount = nullptr; }
            for (const auto& [id, region] : regions) {
                if (region.panel.root == root && region.panel.instance == instance)
                    return panelDispatch(region.panel.host, root, message, wp, lp);
            }
            return false;
        }
        if (consumeUp && consumedMount &&
            (message == WM_LBUTTONUP || (message == WM_MOUSEMOVE && (wp & MK_LBUTTON))) &&
            GetParent(root) == consumedMount) {
            // Captured samples belong on the host. A queued surface message
            // cannot end a newer drag or invoke the surface's raw handler.
            if (last.region) return last.target.element == element && window && GetCapture() == window;
            if (message == WM_LBUTTONUP) { consumeUp = false; consumedMount = nullptr; }
            return !GetCapture();
        }
        if (!last.region) return false;
        const auto reason = CancelReason(message, wp, lp);
        const bool wheel = message == WM_MOUSEWHEEL || message == WM_MOUSEHWHEEL;
        if (!wheel && !reason && message != WM_WINDOWPOSCHANGED) return false;
        const auto it = regions.find(last.region);
        if (it == regions.end() || it->second.panel.root != root || it->second.panel.instance != instance)
            return false;
        // The surface can keep keyboard focus while its host owns capture.
        // Match Dispatch without swallowing wheel input on other surfaces.
        if (wheel) return true;
        if (message == WM_KILLFOCUS && settingHostFocus && reinterpret_cast<HWND>(wp) == it->second.panel.host)
            return false;
        if (reason) Cancel(reason);
        else Validate();
        return reason == MMS_UI_CANCEL_ESCAPE;
    }

    MmsResult InvalidatePanelMapping(UiClient& client, const MmsUiTargetRefV1* target, uint64_t revision) {
        if (auto r = Check(client)) return r;
        if (!client.inputActive) return MMS_E_NOT_READY;
        if (!Valid(target)) return MMS_E_ARGUMENT;
        if (completing || planning || selection.Reading() || parameters.Reading()) return MMS_E_BUSY;
        // Only a direct callback on this panel can invalidate from a read
        // scope. During ReleaseCapture the owner can still revoke a pending UP.
        if (registry.InCallback() && (!PanelCallback(client) || last.target.element != target->element ||
                                      last.kind == MMS_UI_POINTER_CANCEL)) return MMS_E_BUSY;
        PanelInputTarget panel;
        MmsUiGeometrySnapshotV1 geometry{};
        if (auto r = registry.Catalog().PanelInputGeometry(client, *target, revision, geometry, panel)) return r;
        if (auto r = registry.Refresh().AdvancePanelMapping(*target, panel.instance, revision)) return r;
#if defined(MMS_ENABLE_UI_GESTURES) && MMS_ENABLE_UI_GESTURES
        if (gesture.binding && gesture.root == panel.root) CancelGesture(MMS_UI_CANCEL_STALE);
#endif
        // No refresh lock held across capture release or a plugin callback.
        if (last.region && last.target.element == target->element &&
            last.target.instanceGeneration == target->instanceGeneration && last.target.projectEpoch == target->projectEpoch)
            Cancel(MMS_UI_CANCEL_STALE);
        return MMS_OK;
    }

    void DetachPanel(HWND root, uint64_t instance) noexcept {
        if (!root || GetCurrentThreadId() != thread) return;
#if defined(MMS_ENABLE_UI_GESTURES) && MMS_ENABLE_UI_GESTURES
        const auto stream = streams.find(root);
        if (stream != streams.end() && stream->second.instance == instance) {
            streams.erase(stream);
            if (gesture.binding && gesture.root == root) CancelGesture(MMS_UI_CANCEL_STALE);
        }
#endif
        bool cancel = false;
        for (auto& [id, region] : regions) {
            if (region.panel.root != root || region.panel.instance != instance) continue;
#if defined(MMS_ENABLE_UI_GESTURES) && MMS_ENABLE_UI_GESTURES
            region.binding = 0;
            region.gesture = {};
#endif
            // Keep the handle available to updateRegion, but never let a
            // recycled HWND revive a registration for a destroyed view.
            region.panel.root = nullptr;
            cancel |= id == last.region;
        }
        if (cancel) Cancel(MMS_UI_CANCEL_STALE);
    }
