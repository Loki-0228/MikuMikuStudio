// Included inside UiInputRouter::Impl. Only a handled event may publish a
// staged sample. A token belongs to one client and one capture lifetime.
    MmsResult CheckDisplayInput(const MmsDisplayKeyModelEditV1* request) const noexcept {
        if (!PoseSpan(request,1)) return MMS_E_ARGUMENT;
        const auto& h = request->expected;
        if (!Valid(&h) || h.h.size != sizeof(h) || h.reserved || !h.object.generation ||
            (!h.object.id.lo && !h.object.id.hi) || h.modelSlot >= 255 || request->reserved ||
            !request->count || !PoseSpan(request->changes,request->count) ||
            PoseOverlap(request,1,request->changes,request->count)) return MMS_E_ARGUMENT;
        if (request->count > (64u * 1024u * 1024u) / sizeof(MmsDisplayKeyDeltaV1)) return MMS_E_MEMORY;
        if (h.projectEpoch != last.target.projectEpoch || h.projectEpoch != registry.Refresh().ProjectEpoch())
            return MMS_E_STALE;
        return MMS_OK;
    }
    MmsResult BeginDisplay(UiClient& client, MmsHandle region, const MmsDisplayKeyModelEditV1* request,
                           MmsHandle* out) {
        if (!region || !PoseSpan(out,1)) return MMS_E_ARGUMENT;
        if (!displayFactory) return MMS_E_UNSUPPORTED;
        if (notifying != &client || !registry.DirectCallback() || last.kind != MMS_UI_POINTER_DOWN ||
            pendingCancel || !wantCapture) return MMS_E_NOT_READY;
        if (region != last.region) return MMS_E_ARGUMENT;
        if (draft.owner) return MMS_E_CONFLICT;
        if (auto r = CheckDisplayInput(request)) return r;
        if (PoseOverlap(request,1,out,1) || PoseOverlap(request->changes,request->count,out,1))
            return MMS_E_ARGUMENT;
        std::unique_ptr<UiDisplayDraft> display;
        if (auto r = displayFactory(*request,display)) return r;
        if (!display || !display->Current()) return MMS_E_STALE;
        MmsHandle token = 0;
        if (auto r = registry.Catalog().ReservePresentationHandle(token)) return r;
        draft.owner = &client;
        draft.region = region;
        draft.display = std::move(display);
        client.lastDisplayDraft = token;
        client.lastDisplayOutcome = MMS_E_CANCELLED;
        *out = token;
        return MMS_OK;
    }
    MmsResult LiveDisplay(UiClient& client, MmsHandle token, bool modifying) const {
        if (!token) return MMS_E_ARGUMENT;
        if (!draft.display || draft.owner != &client || token != client.lastDisplayDraft) return MMS_E_STALE;
        if (draft.cancelled || pendingCancel || completing || last.region != draft.region) return MMS_E_NOT_READY;
        if (!DraftCapture(client)) return MMS_E_STALE;
        if (modifying) {
            if (notifying != &client || !registry.DirectCallback() ||
                (last.kind != MMS_UI_POINTER_MOVE && last.kind != MMS_UI_POINTER_UP)) return MMS_E_NOT_READY;
            if (draft.submit) return MMS_E_CONFLICT;
        }
        const auto region = regions.find(draft.region);
        // Stage and Read each validate their source before using it. Avoid
        // walking the entire key pool twice in one synchronous service call.
        return client.inputActive && !client.stopping && region != regions.end() && region->second.owner == &client &&
            GeometryCurrent(region->second) ? MMS_OK : MMS_E_STALE;
    }
    MmsResult UpdateDisplay(UiClient& client, MmsHandle token, const MmsDisplayKeyModelEditV1* request) {
        if (auto r = LiveDisplay(client,token,true)) return r;
        if (auto r = CheckDisplayInput(request)) return r;
        if (auto r = draft.display->Stage(*request)) return r;
        draft.updated = true;
        return MMS_OK;
    }
    MmsResult FinishDisplay(UiClient& client, MmsHandle token, bool submit) {
        if (auto r = LiveDisplay(client,token,true)) return r;
        if (!draft.display->Current()) return MMS_E_STALE;
        if (submit) {
            if (last.kind != MMS_UI_POINTER_UP || !draft.updated) return MMS_E_NOT_READY;
            draft.submit = true;
        } else {
            draft.cancelled = true;
            Cancel(MMS_UI_CANCEL_RELEASE);
        }
        return MMS_OK;
    }
    MmsResult ReadDisplay(UiClient& client, MmsHandle token, MmsDisplayKeyPreviewV1* out, uint8_t* ik,
                          uint32_t ikCapacity, MmsDisplayParentStateV1* parents, uint32_t parentCapacity) const {
        if (!ValidDisplayOutput(out,ik,ikCapacity,parents,parentCapacity)) return MMS_E_ARGUMENT;
        if (auto r = LiveDisplay(client,token,false)) return r;
        return draft.display->Read(*out,ik,ikCapacity,parents,parentCapacity);
    }
    MmsResult DisplayResult(UiClient& client, MmsHandle token, MmsResult* out) const noexcept {
        if (!token || !PoseSpan(out,1)) return MMS_E_ARGUMENT;
        if (token != client.lastDisplayDraft) return MMS_E_STALE;
        if (draft.owner == &client && draft.display) return MMS_E_BUSY;
        *out = client.lastDisplayOutcome;
        return MMS_OK;
    }
