// Exercise selection with the same direct command owner as curve edits.
// The provider represents a coherent logical selection without a native grid.
struct SelectionFixture : CurveSettingsFixture {
    using View = MmsTimelineSelectionV1;
    using Key = MmsSelectionKeyV1;
    using Keys = std::vector<Key>;
    const MmsSelectionApiV1 selection = router.SelectionApi(owner), otherSelection = router.SelectionApi(peer);
    View view{Header<View>(), refresh.ProjectEpoch(), 0, 31, 2, 3};
    Keys selected{{MMS_TIMELINE_BONE, 2, 7, -11, 0}, {MMS_TIMELINE_MORPH, 2, 7, -11, 0},
                  {MMS_TIMELINE_DISPLAY, 2, UINT32_MAX, -3, MMS_SELECTION_PARTIAL}};
    const Key addition{MMS_TIMELINE_BONE, 2, 7, 12, 0};
    unsigned reads = 0, prepares = 0, publications = 0, accepted = 0, refreshed = 0, live = 0;
    uint32_t operation = 0;
    Keys received;
    MmsResult readStatus = MMS_OK, prepareStatus = MMS_OK, publishStatus = MMS_OK;
    std::function<void()> duringRead, duringPrepare, duringPublish;
    MmsModelSelectionV1 memberView{Header<MmsModelSelectionV1>(),{{91,92},3},refresh.ProjectEpoch(),2,9,4,2,1};
    std::vector<MmsModelMemberV1> members{{MMS_TIMELINE_MORPH,5,9}};
    std::vector<MmsModelGroupStateV1> receivedGroups;
    MmsUiTimelineScrollV1 receivedScroll{};
    int32_t receivedSeekFrame = 0;
    uint32_t receivedSeekFlags = 0;
    int32_t receivedEditMode = -1;
    bool receivedModelSet = false;
    MmsObjectRef receivedModel{};
    MmsRowSelectionV1 rowView{Header<MmsRowSelectionV1>(),refresh.ProjectEpoch(),2,9,4,
                              {{23,42},7},{{},MMS_TIMELINE_CAMERA},UINT32_MAX,1,1,1};
    std::vector<MmsObjectRef> rowObjects{rowView.activeAccessory};
    MmsModelMarksV1 marksView{Header<MmsModelMarksV1>(),memberView.object,refresh.ProjectEpoch(),2,2,3,
                              1,0x81,{-1,5,0,4},1,6};
    std::array<uint8_t,3> marks{0,0x41,0x80};
    bool omitMarks = false;
    unsigned markReads = 0;
    MmsBoneEditsV1 editView{Header<MmsBoneEditsV1>(),memberView.object,refresh.ProjectEpoch(),2,2,3,-11,1};
    std::array<uint8_t,3> edits{0x81,0,0xff};
    bool omitEdits = false;
    unsigned editReads = 0;

    struct Change final : TimelineSelectionChange {
        SelectionFixture& f;
        View source;
        Change(SelectionFixture& owner, View expected) : f(owner), source(expected) { ++f.live; }
        ~Change() override { --f.live; }
        MmsResult Publish() override {
            Check(!f.registry.InCallback() && f.router.Completing() && !GetCapture() && !f.router.Active(),
                  "only publish selection after leaving the direct command");
            if (!SameBytes(source, f.view)) return MMS_E_STALE;
            ++f.publications;
            if (f.duringPublish) f.duringPublish();
            return f.publishStatus;
        }
        void Accept() noexcept override { ++f.accepted; }
        void Refresh() noexcept override { ++f.refreshed; }
    };
    struct Provider final : TimelineSelectionProvider {
        SelectionFixture& f;
        explicit Provider(SelectionFixture& owner) : f(owner) {}
        MmsResult ReadBoneEdits(MmsBoneEditsV1& out, const uint8_t*& result) override {
            ++f.editReads;
            Check(SameBytes(out.h,Header<MmsBoneEditsV1>()) && out.projectEpoch == f.refresh.ProjectEpoch() &&
                  SameBytes(out.object,f.memberView.object) && (out.modelSlot == UINT32_MAX || out.modelSlot == 2) &&
                  !out.sceneRevision && !out.boneCount && !out.frame && !out.available && !result,
                  "discard stale output fields before sampling bone edits");
            out = f.editView;
            if (!f.omitEdits) result = f.edits.data();
            if (f.duringRead) f.duringRead();
            return f.readStatus;
        }
        MmsResult ReadMarks(MmsModelMarksV1& out, const uint8_t*& result) override {
            ++f.markReads;
            Check(SameBytes(out.h,Header<MmsModelMarksV1>()) && out.projectEpoch == f.refresh.ProjectEpoch() &&
                  SameBytes(out.object,f.memberView.object) && (out.modelSlot == UINT32_MAX || out.modelSlot == 2) &&
                  !out.boneCount && !out.sceneRevision && !result, "forward only model identity, slot and live epoch");
            out = f.marksView;
            if (!f.omitMarks) result = f.marks.data();
            if (f.duringRead) f.duringRead();
            return f.readStatus;
        }
        MmsResult ReadMembers(MmsModelSelectionV1& out, const std::vector<MmsModelMemberV1>*& result) override {
            Check(SameBytes(out.h,Header<MmsModelSelectionV1>()) && out.projectEpoch == f.refresh.ProjectEpoch(),
                  "initialize member query before dispatch");
            out = f.memberView;
            result = &f.members;
            if (f.duringRead) f.duringRead();
            return f.readStatus;
        }
        MmsResult ReadRows(MmsRowSelectionV1& view,const std::vector<MmsObjectRef>*& out) override {
            Check(SameBytes(view.h,Header<MmsRowSelectionV1>()) && view.projectEpoch == f.refresh.ProjectEpoch() &&
                  !view.selectionRevision && !out,"read rows with just the current version and project");
            view = f.rowView;
            out = &f.rowObjects;
            if (f.duringRead) f.duringRead();
            return f.readStatus;
        }
        MmsResult PrepareRows(const MmsRowSelectionV1& view,uint32_t,
                              const std::vector<MmsTimelineRowV1>&,
                              std::unique_ptr<TimelineSelectionChange>& out) override {
            if (!SameBytes(view,f.rowView)) return MMS_E_STALE;
            ++f.prepares;
            out = std::make_unique<Change>(f,f.view);
            if (f.duringPrepare) f.duringPrepare();
            return f.prepareStatus;
        }
        MmsResult PrepareMembers(const MmsModelSelectionV1& view,uint32_t,
                                 const std::vector<MmsModelMemberV1>&,
                                 std::unique_ptr<TimelineSelectionChange>& out) override {
            if (!SameBytes(view,f.memberView)) return MMS_E_STALE;
            ++f.prepares;
            out = std::make_unique<Change>(f,f.view);
            if (f.duringPrepare) f.duringPrepare();
            return f.prepareStatus;
        }
        MmsResult PrepareGroups(const MmsModelSelectionV1& view,const MmsModelGroupStateV1* groups,
                                uint32_t count,std::unique_ptr<TimelineSelectionChange>& out) override {
            if (!SameBytes(view,f.memberView)) return MMS_E_STALE;
            Check(groups && count, "router rejects empty group state batches before dispatch");
            f.receivedGroups.assign(groups,groups+count);
            ++f.prepares;
            out = std::make_unique<Change>(f,f.view);
            if (f.duringPrepare) f.duringPrepare();
            return f.prepareStatus;
        }
        MmsResult PrepareScroll(const MmsUiTimelineViewV1&,const MmsUiTimelineScrollV1& req,
                                std::unique_ptr<TimelineSelectionChange>& out) override {
            f.receivedScroll = req;
            ++f.prepares;
            out = std::make_unique<Change>(f,f.view);
            if (f.duringPrepare) f.duringPrepare();
            return f.prepareStatus;
        }
        MmsResult PrepareSeek(const MmsUiTimelineViewV1&,int32_t targetFrame,uint32_t flags,
                              std::unique_ptr<TimelineSelectionChange>& out) override {
            f.receivedSeekFrame = targetFrame;
            f.receivedSeekFlags = flags;
            ++f.prepares;
            out = std::make_unique<Change>(f,f.view);
            if (f.duringPrepare) f.duringPrepare();
            return f.prepareStatus;
        }
        MmsResult PrepareEditMode(const MmsUiTimelineViewV1&,int32_t editMode,
                                  std::unique_ptr<TimelineSelectionChange>& out) override {
            f.receivedEditMode = editMode;
            ++f.prepares;
            out = std::make_unique<Change>(f,f.view);
            if (f.duringPrepare) f.duringPrepare();
            return f.prepareStatus;
        }
        MmsResult PrepareSelectModel(const MmsUiTimelineViewV1&,const MmsObjectRef* model,
                                     std::unique_ptr<TimelineSelectionChange>& out) override {
            f.receivedModelSet = model != nullptr;
            f.receivedModel = model ? *model : MmsObjectRef{};
            ++f.prepares;
            out = std::make_unique<Change>(f,f.view);
            if (f.duringPrepare) f.duringPrepare();
            return f.prepareStatus;
        }
        MmsResult Read(View& out, const Keys*& keys) override {
            ++f.reads;
            Check(SameBytes(out.h, Header<View>()) && out.projectEpoch == f.refresh.ProjectEpoch(),
                  "router initializes selection header and project epoch");
            out = f.view;
            keys = &f.selected;
            if (f.duringRead) f.duringRead();
            return f.readStatus;
        }
        MmsResult Prepare(const View& source, uint32_t op, const Keys& keys,
                          const MmsUiTimelineCellV1* anchor, std::unique_ptr<TimelineSelectionChange>& out) override {
            Check(!anchor, "command selection does not pretend to be a pointer gesture");
            ++f.prepares;
            if (!SameBytes(source, f.view)) return MMS_E_STALE;
            f.operation = op;
            f.received = keys;
            out = std::make_unique<Change>(f, source);
            if (f.duringPrepare) f.duringPrepare();
            return f.prepareStatus;
        }
    };

    SelectionFixture() {
        owner.selectionEditAllowed = peer.selectionEditAllowed = true;
        owner.selectionCommandAllowed = peer.selectionCommandAllowed = true;
        router.SetSelectionProvider(std::make_unique<Provider>(*this));
        router.SetTimelineDraftFactory(
            [](const MmsUiTimelineCellV1&, uint32_t&) { return MMS_E_FAILED; },
            [](const MmsUiTimelineCellV1&, std::unique_ptr<UiTimelineDraft>&) { return MMS_E_FAILED; });
        Check(SameBytes(selection.h, Header<MmsSelectionApiV1>()) && selection.context &&
              selection.readTimeline && selection.applyTimeline && selection.beginTimelineMove &&
              selection.readModelMembers && selection.applyModelMembers && selection.readModelMarks &&
              selection.readBoneEdits && selection.beginPanelMove && selection.readPanelRange &&
              selection.beginPanelMarquee && selection.updatePanelMarquee && selection.readRows && selection.applyRows &&
              selection.applyModelGroups,
              "complete selection 1.0 table");
    }
    MmsResult Query(View& out, Key* keys = nullptr, uint32_t capacity = 0) const {
        return selection.readTimeline(selection.context, &out, keys, capacity);
    }
    MmsResult Add() const {
        return selection.applyTimeline(selection.context, &view, MMS_SELECTION_ADD, &addition, 1);
    }
};

void ModelMarksAccess() {
    SelectionFixture f;
    const auto& api = f.selection;
    auto marker = OutputMarker<MmsModelMarksV1>();
    marker.object = f.memberView.object;
    marker.modelSlot = UINT32_MAX;
    auto out = marker;
    std::array<uint8_t,4> bytes{7,8,9,10};
    const auto before = bytes;
    const auto read = [&] { return api.readModelMarks(api.context,&out,bytes.data(),4); };
    const auto untouched = [&] { return SameBytes(out,marker) && bytes == before; };
    Check(read() == MMS_E_UNSUPPORTED, "timeline access alone grants no model marks");
    f.owner.membersReadAllowed = true;
    f.owner.inputActive = false;
    Check(read() == MMS_E_NOT_READY, "dormant owners cannot sample marks");
    f.owner.inputActive = true;
    f.owner.stopping = true;
    Check(read() == MMS_E_NOT_READY, "stopping owners cannot sample marks");
    f.owner.stopping = false;
    MmsResult workerResult = MMS_OK;
    std::thread worker([&] { workerResult = read(); });
    worker.join();
    Check(workerResult == MMS_E_THREAD && untouched() && !f.markReads, "require a live owner on its UI thread");
    const auto invalid = [&](auto corrupt) {
        auto bad = marker;
        corrupt(bad);
        const auto saved = bad;
        Check(api.readModelMarks(api.context,&bad,bytes.data(),4) == MMS_E_ARGUMENT &&
              SameBytes(bad,saved) && bytes == before, "invalid model marks request retains both outputs");
    };
    invalid([](auto& m) { --m.h.size; });
    invalid([](auto& m) { ++m.h.size; });
    invalid([](auto& m) { ++m.h.minor; });
    invalid([](auto& m) { m.object.id = {}; });
    invalid([](auto& m) { m.object.generation = 0; });
    invalid([](auto& m) { m.modelSlot = 255; });
    Check(api.readModelMarks(nullptr,&out,bytes.data(),4) == MMS_E_ARGUMENT &&
          api.readModelMarks(api.context,nullptr,bytes.data(),4) == MMS_E_ARGUMENT &&
          api.readModelMarks(api.context,&out,nullptr,1) == MMS_E_ARGUMENT &&
          api.readModelMarks(api.context,&out,reinterpret_cast<uint8_t*>(&out.morphCount),4) == MMS_E_ARGUMENT &&
          untouched() && !f.markReads, "reject missing or overlapping mark outputs before dispatch");
    auto shortResult = marker;
    shortResult.boneCount = f.marksView.boneCount;
    Check(api.readModelMarks(api.context,&out,bytes.data(),2) == MMS_E_MEMORY &&
          SameBytes(out,shortResult) && bytes == before, "short buffer reports only the required bone count");
    out = marker;
    Check(api.readModelMarks(api.context,&out,nullptr,0) == MMS_OK && SameBytes(out,f.marksView) &&
          bytes == before, "metadata resolves the slot without copying bone marks");
    const auto good = f.marksView;
    const auto rejected = [&](auto corrupt, MmsResult reason) {
        f.marksView = good;
        corrupt(f.marksView);
        out = marker;
        Check(read() == reason && untouched(), "reject stale or malformed provider marks atomically");
    };
    rejected([](auto& m) { ++m.object.generation; }, MMS_E_STALE);
    rejected([](auto& m) { ++m.object.id.hi; }, MMS_E_STALE);
    rejected([](auto& m) { ++m.projectEpoch; }, MMS_E_STALE);
    rejected([](auto& m) { --m.h.size; }, MMS_E_FAILED);
    rejected([](auto& m) { m.modelSlot = UINT32_MAX; }, MMS_E_FAILED);
    rejected([](auto& m) { m.activeBone = -2; }, MMS_E_FAILED);
    rejected([](auto& m) { m.activeBone = m.focusedBone = 3; }, MMS_E_FAILED);
    rejected([](auto& m) { m.focusedBone = 2; }, MMS_E_FAILED);
    rejected([](auto& m) { m.activeBone = -1; m.focusedBone = 3; }, MMS_E_FAILED);
    rejected([](auto& m) { m.displayMark = 256; }, MMS_E_FAILED);
    f.omitMarks = true;
    rejected([](auto&) {}, MMS_E_FAILED);
    f.omitMarks = false;
    out = good;
    ++f.marksView.modelSlot;
    Check(read() == MMS_E_STALE && SameBytes(out,good) && bytes == before, "a pinned slot rejects relocation");
    f.marksView = good;
    out = marker;
    f.readStatus = MMS_E_BUSY;
    Check(read() == MMS_E_BUSY && untouched(), "provider failure leaves marks untouched");
    f.readStatus = MMS_OK;
    f.duringRead = [&] { f.owner.membersReadAllowed = false; };
    Check(read() == MMS_E_STALE && untouched(), "revalidate model mark access after dispatch");
    f.owner.membersEditAllowed = true;
    f.duringRead = [&] { f.router.Retire(f.owner); };
    Check(read() == MMS_E_STALE && untouched(), "retiring the caller cancels mark publication");
    f.duringRead = [&] { f.refresh.AdvanceProjectEpoch(); };
    Check(read() == MMS_E_STALE && untouched(), "project replacement cancels mark publication");
    f.marksView.projectEpoch = f.refresh.ProjectEpoch();
    f.duringRead = [&] {
        Check(read() == MMS_E_BUSY && f.Query(f.view) == MMS_E_BUSY && untouched(),
              "nested selection reads never race the borrowed mark source");
    };
    Check(read() == MMS_OK && SameBytes(out,f.marksView) && std::equal(f.marks.begin(),f.marks.end(),bytes.begin()) &&
          bytes.back() == before.back(), "member edit grants exact raw marks without touching spare capacity");
    f.duringRead = {};
    f.marks.fill(0);
    f.marksView.activeBone = -1;
    Check(bytes[1] == 0x41 && read() == MMS_OK && out.activeBone == -1 && out.focusedBone == 1 &&
          bytes[1] == 0 && bytes[2] == 0, "a fresh read distinguishes focus from an empty edit selection");
    f.marksView.boneCount = 0;
    f.marksView.focusedBone = -1;
    f.omitMarks = true;
    bytes = before;
    Check(read() == MMS_OK && SameBytes(out,f.marksView) && bytes == before, "a boneless model needs no source array");
}

void BoneEditsAccess() {
    SelectionFixture f;
    const auto& api = f.selection;
    auto marker = OutputMarker<MmsBoneEditsV1>();
    marker.object = f.memberView.object;
    marker.modelSlot = UINT32_MAX;
    auto out = marker;
    std::array<uint8_t,4> bytes{11,22,33,44};
    const auto before = bytes;
    const auto read = [&](uint32_t capacity = 4) {
        return api.readBoneEdits(api.context,&out,bytes.data(),capacity);
    };
    const auto untouched = [&] { return SameBytes(out,marker) && bytes == before; };
    Check(read() == MMS_E_UNSUPPORTED && untouched(), "key rights do not grant bone edit observation");
    f.owner.membersReadAllowed = true;
    f.owner.inputActive = false;
    Check(read() == MMS_E_NOT_READY && untouched(), "dormant owners cannot read bone edits");
    f.owner.inputActive = true;
    f.owner.stopping = true;
    Check(read() == MMS_E_NOT_READY && untouched(), "stopping owners cannot read bone edits");
    f.owner.stopping = false;
    MmsResult workerResult = MMS_OK;
    std::thread worker([&] { workerResult = read(); });
    worker.join();
    Check(workerResult == MMS_E_THREAD && untouched(), "bone edits can only be read on the owner thread");
    const auto invalid = [&](auto corrupt) {
        auto bad = marker;
        corrupt(bad);
        const auto saved = bad;
        Check(api.readBoneEdits(api.context,&bad,bytes.data(),4) == MMS_E_ARGUMENT &&
              SameBytes(bad,saved) && bytes == before, "invalid bone edit request preserves header and payload");
    };
    invalid([](auto& v) { --v.h.size; });
    invalid([](auto& v) { ++v.h.size; });
    invalid([](auto& v) { ++v.h.minor; });
    invalid([](auto& v) { v.object.id = {}; });
    invalid([](auto& v) { v.object.generation = 0; });
    invalid([](auto& v) { v.modelSlot = 255; });
    Check(api.readBoneEdits(nullptr,&out,bytes.data(),4) == MMS_E_ARGUMENT &&
          api.readBoneEdits(api.context,nullptr,bytes.data(),4) == MMS_E_ARGUMENT &&
          api.readBoneEdits(api.context,&out,nullptr,1) == MMS_E_ARGUMENT &&
          api.readBoneEdits(api.context,&out,reinterpret_cast<uint8_t*>(&out.available),4) == MMS_E_ARGUMENT &&
          untouched() && !f.editReads, "reject missing and overlapping bone edit outputs before dispatch");
    auto shortResult = marker;
    shortResult.boneCount = f.editView.boneCount;
    Check(read(2) == MMS_E_MEMORY && SameBytes(out,shortResult) && bytes == before,
          "a short buffer exposes only the required bone count");
    out = marker;
    Check(api.readBoneEdits(api.context,&out,nullptr,0) == MMS_OK && SameBytes(out,f.editView) &&
          bytes == before, "metadata includes the signed frame and availability without copying edits");
    const auto valid = f.editView;
    const auto rejected = [&](auto corrupt, MmsResult reason) {
        f.editView = valid;
        corrupt(f.editView);
        out = marker;
        Check(read() == reason && untouched(), "reject stale and malformed bone edit results atomically");
    };
    rejected([](auto& v) { ++v.object.id.lo; }, MMS_E_STALE);
    rejected([](auto& v) { ++v.object.generation; }, MMS_E_STALE);
    rejected([](auto& v) { ++v.projectEpoch; }, MMS_E_STALE);
    rejected([](auto& v) { --v.h.size; }, MMS_E_FAILED);
    rejected([](auto& v) { ++v.h.minor; }, MMS_E_FAILED);
    rejected([](auto& v) { v.modelSlot = UINT32_MAX; }, MMS_E_FAILED);
    rejected([](auto& v) { v.available = 2; }, MMS_E_FAILED);
    rejected([](auto& v) { v.available = 0; }, MMS_E_FAILED);
    rejected([](auto& v) { v.boneCount = 0; }, MMS_E_FAILED);
    f.omitEdits = true;
    rejected([](auto&) {}, MMS_E_FAILED);
    f.omitEdits = false;
    out = valid;
    ++f.editView.modelSlot;
    Check(read() == MMS_E_STALE && SameBytes(out,valid) && bytes == before,
          "a pinned slot cannot follow a relocated edit array");
    f.editView = valid;
    out = marker;
    f.readStatus = MMS_E_BUSY;
    Check(read() == MMS_E_BUSY && untouched(), "provider failure never exposes borrowed flags");
    f.readStatus = MMS_OK;
    f.duringRead = [&] { f.owner.membersReadAllowed = false; };
    Check(read() == MMS_E_STALE && untouched(), "revalidate bone edit observation rights after dispatch");
    f.owner.membersEditAllowed = true;
    f.duringRead = [&] { f.router.Retire(f.owner); };
    Check(read() == MMS_E_STALE && untouched(), "retiring the reader prevents publishing edits");
    f.duringRead = [&] { f.refresh.AdvanceProjectEpoch(); };
    Check(read() == MMS_E_STALE && untouched(), "a project replacement invalidates sampled flags");
    f.editView.projectEpoch = f.refresh.ProjectEpoch();
    f.duringRead = [&] {
        auto marks = f.marksView;
        Check(read() == MMS_E_BUSY && api.readModelMarks(api.context,&marks,nullptr,0) == MMS_E_BUSY &&
              untouched() && !f.markReads, "nested reads cannot invalidate a borrowed edit array");
    };
    Check(read() == MMS_OK && SameBytes(out,f.editView) && std::equal(f.edits.begin(),f.edits.end(),bytes.begin()) &&
          bytes.back() == before.back(), "preserve raw edit bytes independently of membership and capacity");
    f.duringRead = {};
    f.edits.fill(0);
    Check(bytes[0] == 0x81 && read() == MMS_OK && out.available && out.frame == -11 &&
          !bytes[0] && !bytes[1] && !bytes[2] && bytes.back() == before.back(),
          "same frame and revision can yield a fresh all-zero edit array");
    f.omitEdits = true;
    f.editView.available = 0;
    f.editView.frame = 7;
    bytes = before;
    Check(read(1) == MMS_OK && SameBytes(out,f.editView) && bytes == before,
          "an absent array reports the real count even with insufficient payload capacity");
    f.editView.boneCount = 0;
    Check(read() == MMS_OK && SameBytes(out,f.editView) && bytes == before,
          "a boneless model has no edit array");
}

void RowCommandAuthority() {
    SelectionFixture f;
    const auto& api = f.selection;
    const auto marker = OutputMarker<MmsRowSelectionV1>();
    auto out = marker;
    MmsObjectRef id{};
    const auto read = [&] { return api.readRows(api.context,&out,&id,1); };
    const auto clear = [&] { return api.applyRows(api.context,&f.rowView,MMS_SELECTION_CLEAR,nullptr,0); };
    f.owner.membersEditAllowed = true;
    f.duringRead = [&] {
        Check(read() == MMS_E_BUSY,"no nested row reads while gathering an image");
        f.owner.membersEditAllowed = false;
    };
    Check(read() == MMS_E_STALE && SameBytes(marker,out) && SameBytes(id,MmsObjectRef{}),
          "a retired row reader gets neither metadata nor the active accessory identity");
    f.owner.membersEditAllowed = true;
    f.duringRead = {};
    f.rowObjects.front().generation = 0;
    Check(read() == MMS_E_FAILED && SameBytes(marker,out) && SameBytes(id,MmsObjectRef{}),
          "a malformed row identity never reaches either output");
    f.rowObjects.front() = f.rowView.activeAccessory;
    Check(!read() && SameBytes(out,f.rowView) && SameBytes(id,f.rowView.activeAccessory),
          "a failed read does not poison the next valid snapshot");
    f.duringPrepare = [&] { f.owner.selectionCommandAllowed = false; };
    Check(f.Run(clear) == MMS_E_STALE && !f.live && !f.publications,"retire a row command during staging");
    f.owner.selectionCommandAllowed = true;
    f.duringPrepare = {};
    f.duringPublish = [&] { f.owner.membersEditAllowed = false; };
    Check(f.Run(clear) == MMS_E_STALE && !f.live && !f.accepted && !f.refreshed,
          "key permission cannot accept a row change after member authority expires");
    f.owner.membersEditAllowed = true;
    f.duringPublish = {};
    Check(f.Run([&] {
        Check(clear() == MMS_OK && f.Add() == MMS_E_CONFLICT,"row and key commands share a transaction slot");
        return MMS_E_CANCELLED;
    }) == MMS_E_CANCELLED && !f.live && !f.accepted && !f.refreshed,"cancel a staged row change");
    Check(f.Run(clear) == MMS_OK && f.accepted == 1 && f.refreshed == 1 && !f.live,
          "a fresh row command commits exactly once");
}

void ModelGroupCommandAuthority() {
    SelectionFixture f;
    const auto& api = f.selection;
    const MmsModelGroupStateV1 single{3,0};
    const auto fold = [&](const MmsModelSelectionV1* source, const MmsModelGroupStateV1* items, uint32_t count) {
        return api.applyModelGroups(api.context,source,items,count);
    };
    Check(f.Run([&] { return fold(&f.memberView,&single,1); }) == MMS_E_UNSUPPORTED && !f.prepares,
          "key rights alone cannot change model group expansion");
    f.owner.membersReadAllowed = true;
    Check(f.Run([&] { return fold(&f.memberView,&single,1); }) == MMS_E_UNSUPPORTED && !f.prepares,
          "read-only member rights cannot change model group expansion");
    f.owner.membersReadAllowed = false;
    f.owner.membersEditAllowed = true;
    f.owner.selectionCommandAllowed = false;
    Check(f.Run([&] { return fold(&f.memberView,&single,1); }) == MMS_E_UNSUPPORTED && !f.prepares,
          "member edit rights without ui.command cannot change model group expansion");
    f.owner.selectionCommandAllowed = true;
    Check(fold(&f.memberView,&single,1) == MMS_E_NOT_READY && !f.prepares,
          "model group commands require an active direct UI command");

    const MmsModelGroupStateV1 pinned0{0,0}, pinned1{1,1}, badValue{2,2};
    const MmsModelGroupStateV1 duplicate[]{{4,0},{2,1},{4,1}};
    Check(f.Run([&] {
        Check(api.applyModelGroups(nullptr,&f.memberView,&single,1) == MMS_E_ARGUMENT &&
              fold(nullptr,&single,1) == MMS_E_ARGUMENT &&
              fold(&f.memberView,nullptr,1) == MMS_E_ARGUMENT &&
              fold(&f.memberView,&single,0) == MMS_E_ARGUMENT &&
              fold(&f.memberView,&pinned0,1) == MMS_E_ARGUMENT &&
              fold(&f.memberView,&pinned1,1) == MMS_E_ARGUMENT &&
              fold(&f.memberView,&badValue,1) == MMS_E_ARGUMENT &&
              fold(&f.memberView,duplicate,3) == MMS_E_ARGUMENT && !f.prepares,
              "invalid model group arguments fail before reaching the provider");
        auto staleEpoch = f.memberView;
        ++staleEpoch.projectEpoch;
        Check(fold(&staleEpoch,&single,1) == MMS_E_STALE && !f.prepares, "foreign project epoch fails immediately");
        return MMS_OK;
    }) == MMS_OK && !f.publications, "validation failures leave no staged change");

    f.duringPrepare = [&] { f.owner.selectionCommandAllowed = false; };
    Check(f.Run([&] { return fold(&f.memberView,&single,1); }) == MMS_E_STALE && !f.live && !f.publications,
          "losing command authority during group staging aborts the candidate");
    f.owner.selectionCommandAllowed = true;
    f.duringPrepare = {};
    f.duringPublish = [&] { f.owner.membersEditAllowed = false; };
    Check(f.Run([&] { return fold(&f.memberView,&single,1); }) == MMS_E_STALE && !f.live && !f.accepted && !f.refreshed,
          "losing member edit permission at publication rolls back the group command");
    f.owner.membersEditAllowed = true;
    f.duringPublish = {};

    Check(f.Run([&] {
        MmsModelGroupStateV1 local[]{{5,0},{2,1}};
        auto source = f.memberView;
        Check(f.otherSelection.applyModelGroups(f.otherSelection.context,&source,local,2) == MMS_E_UNSUPPORTED,
              "peer without member edit rights is rejected immediately");
        f.peer.membersEditAllowed = true;
        Check(f.otherSelection.applyModelGroups(f.otherSelection.context,&source,local,2) == MMS_E_NOT_READY &&
              f.registry.WithReadOnlyCallback([&] { return fold(&source,local,2); }) == MMS_E_NOT_READY &&
              fold(&source,local,2) == MMS_OK,
              "only the direct command owner stages a copied group state batch");
        local[0] = {0,9};
        ++source.rowsRevision;
        Check(fold(&f.memberView,&single,1) == MMS_E_CONFLICT &&
              api.applyModelMembers(api.context,&f.memberView,MMS_SELECTION_CLEAR,nullptr,0) == MMS_E_CONFLICT &&
              f.Add() == MMS_E_CONFLICT && f.Submit() == MMS_E_CONFLICT && f.Apply() == MMS_E_CONFLICT &&
              f.receivedGroups.size() == 2 && f.receivedGroups[0].group == 2 && f.receivedGroups[0].expanded == 1 &&
              f.receivedGroups[1].group == 5 && f.receivedGroups[1].expanded == 0,
              "group staging copies sorted distinct headers and shares the single command slot");
        return MMS_E_CANCELLED;
    }) == MMS_E_CANCELLED && !f.live && !f.accepted && !f.refreshed,
          "failed command discards the staged group batch");
    Check(f.Run([&] { return fold(&f.memberView,&single,1); }) == MMS_OK &&
          f.accepted == 1 && f.refreshed == 1 && !f.live,
          "a valid direct group command commits and refreshes once");
}

void TimelineScrollCommandAuthority() {
    SelectionFixture f;
    auto& catalog = f.registry.Catalog();
    const auto timeline = catalog.TimelineApi(f.owner);
    const auto otherTimeline = catalog.TimelineApi(f.peer);
    uint64_t scrollRev = 5, rowsRev = 7;
    int32_t firstFrame = 10, listScroll = 2;
    catalog.SetTimelineSource([&](MmsUiTimelineViewV1& v, MmsUiTimelineCellV1*) {
        v.scrollRevision = scrollRev;
        v.rowsRevision = rowsRev;
        v.firstFrame = firstFrame;
        v.listScroll = listScroll;
        v.modelSlot = UINT32_MAX;
        return MMS_OK;
    });
    const auto publishPart = [&](uint32_t part) {
        HostUiCatalogPublication pub = Publication();
        pub.coordinateDpi = 96;
        auto& item = pub.entries.front();
        item.pixelBounds = true;
        item.leftPx = 0; item.topPx = 0; item.rightPx = 120; item.bottomPx = 80;
        item.bounds = {0, 0, 120, 80};
        item.paintLayer = true;
        item.pointerInput = true;
        item.state |= MMS_UI_CATALOG_STATE_ENABLED;
        auto axes = std::make_shared<HostTimelinePart>();
        axes->part = part;
        if (part != MMS_UI_TIMELINE_TRACKS) axes->columns = {20, 40};
        if (part != MMS_UI_TIMELINE_RULER) axes->rows = {20, 40};
        axes->rightPx = 120; axes->bottomPx = 80;
        item.timeline = axes;
        Check(catalog.Publish(pub) == MMS_OK, "publish synthetic timeline part");
        const auto geom = catalog.GeometryApi(f.owner);
        MmsUiTargetRefV1 target{Header<MmsUiTargetRefV1>()};
        MmsUiGeometrySnapshotV1 snap{Header<MmsUiGeometrySnapshotV1>()};
        MmsUiTimelineViewV1 view{Header<MmsUiTimelineViewV1>()};
        Check(geom.resolve(geom.context, {item.id.c_str(), item.id.size()}, &target) == MMS_OK &&
              geom.acquire(geom.context, &target, 0, &snap) == MMS_OK &&
              timeline.readView(timeline.context, &snap.target, snap.geometryRevision, &view) == MMS_OK &&
              geom.releaseSnapshot(geom.context, snap.handle) == MMS_OK, "read synthetic timeline view");
        return view;
    };
    const auto grid = publishPart(MMS_UI_TIMELINE_GRID);
    const MmsUiTimelineScrollV1 reqFrame{Header<MmsUiTimelineScrollV1>(), MMS_UI_TIMELINE_SCROLL_FRAME, 0, 42, 0};
    const MmsUiTimelineScrollV1 reqRow{Header<MmsUiTimelineScrollV1>(), MMS_UI_TIMELINE_SCROLL_ROW, 0, 0, 4};
    const MmsUiTimelineScrollV1 reqBoth{Header<MmsUiTimelineScrollV1>(), MMS_UI_TIMELINE_SCROLL_FRAME | MMS_UI_TIMELINE_SCROLL_ROW, 0, -9, 3};
    const auto apply = [&](const MmsUiTimelineViewV1* v, const MmsUiTimelineScrollV1* r) {
        return timeline.applyScroll(timeline.context, v, r);
    };

    Check(f.Run([&] { return apply(&grid, &reqFrame); }) == MMS_E_UNSUPPORTED && !f.prepares,
          "scroll requires ui.timeline.scroll capability");
    f.owner.timelineScrollAllowed = true;
    f.owner.selectionCommandAllowed = false;
    Check(f.Run([&] { return apply(&grid, &reqFrame); }) == MMS_E_UNSUPPORTED && !f.prepares,
          "scroll requires ui.command alongside ui.timeline.scroll");
    f.owner.selectionCommandAllowed = true;
    Check(apply(&grid, &reqFrame) == MMS_E_NOT_READY && !f.prepares,
          "scroll requires an active direct UI command");

    MmsUiTimelineScrollV1 badZero = reqFrame; badZero.mask = 0;
    MmsUiTimelineScrollV1 badBit = reqFrame; badBit.mask = 4;
    MmsUiTimelineScrollV1 badRes = reqFrame; badRes.reserved = 1;
    MmsUiTimelineScrollV1 badHdr = reqFrame; badHdr.h.minor = 1;
    auto staleRev = grid; ++staleRev.scrollRevision;
    auto staleRows = grid; ++staleRows.rowsRevision;
    auto staleGeom = grid; ++staleGeom.geometryRevision;
    auto staleEpoch = grid; ++staleEpoch.target.projectEpoch;
    Check(f.Run([&] {
        Check(timeline.applyScroll(nullptr, &grid, &reqFrame) == MMS_E_ARGUMENT &&
              apply(nullptr, &reqFrame) == MMS_E_ARGUMENT &&
              apply(&grid, nullptr) == MMS_E_ARGUMENT &&
              apply(&grid, &badZero) == MMS_E_ARGUMENT &&
              apply(&grid, &badBit) == MMS_E_ARGUMENT &&
              apply(&grid, &badRes) == MMS_E_ARGUMENT &&
              apply(&grid, &badHdr) == MMS_E_ARGUMENT &&
              apply(&staleRev, &reqFrame) == MMS_E_STALE &&
              apply(&staleRows, &reqFrame) == MMS_E_STALE &&
              apply(&staleGeom, &reqFrame) == MMS_E_STALE &&
              apply(&staleEpoch, &reqFrame) == MMS_E_STALE && !f.prepares,
              "invalid or stale scroll requests fail before reaching the provider");
        return MMS_OK;
    }) == MMS_OK && !f.publications, "rejected scroll requests leave no staged change");

    const auto ruler = publishPart(MMS_UI_TIMELINE_RULER);
    Check(f.Run([&] { return apply(&ruler, &reqRow); }) == MMS_E_UNSUPPORTED && !f.prepares,
          "ruler rejects vertical row scrolling");
    const auto tracks = publishPart(MMS_UI_TIMELINE_TRACKS);
    Check(f.Run([&] { return apply(&tracks, &reqFrame); }) == MMS_E_UNSUPPORTED && !f.prepares,
          "tracks reject horizontal frame scrolling");
    const auto liveGrid = publishPart(MMS_UI_TIMELINE_GRID);

    f.duringPrepare = [&] { f.owner.selectionCommandAllowed = false; };
    Check(f.Run([&] { return apply(&liveGrid, &reqFrame); }) == MMS_E_STALE && !f.live && !f.publications,
          "losing command authority during scroll staging aborts the candidate");
    f.owner.selectionCommandAllowed = true;
    f.duringPrepare = {};
    f.duringPublish = [&] { f.owner.timelineScrollAllowed = false; };
    Check(f.Run([&] { return apply(&liveGrid, &reqFrame); }) == MMS_E_STALE && !f.live && !f.accepted && !f.refreshed,
          "losing scroll permission at publication rolls back the scroll command");
    f.owner.timelineScrollAllowed = true;
    f.duringPublish = {};

    Check(f.Run([&] {
        Check(otherTimeline.applyScroll(otherTimeline.context, &liveGrid, &reqBoth) == MMS_E_UNSUPPORTED,
              "peer without scroll rights is rejected immediately");
        f.peer.timelineScrollAllowed = true;
        Check(otherTimeline.applyScroll(otherTimeline.context, &liveGrid, &reqBoth) == MMS_E_NOT_READY &&
              f.registry.WithReadOnlyCallback([&] { return apply(&liveGrid, &reqBoth); }) == MMS_E_NOT_READY &&
              apply(&liveGrid, &reqBoth) == MMS_OK,
              "only the direct command owner stages a scroll request");
        Check(apply(&liveGrid, &reqFrame) == MMS_E_CONFLICT &&
              f.Add() == MMS_E_CONFLICT && f.Submit() == MMS_E_CONFLICT && f.Apply() == MMS_E_CONFLICT &&
              SameBytes(f.receivedScroll, reqBoth),
              "scroll shares the single command slot and forwards the exact request");
        return MMS_E_CANCELLED;
    }) == MMS_E_CANCELLED && !f.live && !f.accepted && !f.refreshed,
          "failed command discards the staged scroll");
    Check(f.Run([&] { return apply(&liveGrid, &reqBoth); }) == MMS_OK &&
          f.accepted == 1 && f.refreshed == 1 && !f.live,
          "a valid direct scroll command commits and refreshes once");

    const auto seek = [&](const MmsUiTimelineViewV1* v, int32_t frame, uint32_t flags) {
        return timeline.seekFrame(timeline.context, v, frame, flags);
    };
    Check(f.Run([&] { return seek(&liveGrid, -7, 0); }) == MMS_E_UNSUPPORTED,
          "seek requires ui.timeline.seek capability");
    f.owner.timelineSeekAllowed = true;
    f.owner.selectionCommandAllowed = false;
    Check(f.Run([&] { return seek(&liveGrid, -7, 0); }) == MMS_E_UNSUPPORTED,
          "seek requires ui.command alongside ui.timeline.seek");
    f.owner.selectionCommandAllowed = true;
    Check(seek(&liveGrid, -7, 0) == MMS_E_NOT_READY,
          "seek requires an active direct UI command");
    Check(f.Run([&] {
        Check(timeline.seekFrame(nullptr, &liveGrid, 0, 0) == MMS_E_ARGUMENT &&
              seek(nullptr, 0, 0) == MMS_E_ARGUMENT &&
              seek(&liveGrid, 0, 2u) == MMS_E_ARGUMENT &&
              seek(&staleRev, 0, 0) == MMS_E_STALE,
              "invalid or stale seek requests fail before reaching the provider");
        Check(otherTimeline.seekFrame(otherTimeline.context, &liveGrid, 5, 0) == MMS_E_UNSUPPORTED,
              "peer without seek rights is rejected immediately");
        f.peer.timelineSeekAllowed = true;
        Check(otherTimeline.seekFrame(otherTimeline.context, &liveGrid, 5, 0) == MMS_E_NOT_READY &&
              f.registry.WithReadOnlyCallback([&] { return seek(&liveGrid, 5, 0); }) == MMS_E_NOT_READY &&
              seek(&liveGrid, -15, MMS_UI_TIMELINE_SEEK_REVEAL) == MMS_OK &&
              seek(&liveGrid, 3, 0) == MMS_E_CONFLICT &&
              apply(&liveGrid, &reqFrame) == MMS_E_CONFLICT &&
              f.receivedSeekFrame == -15 && f.receivedSeekFlags == MMS_UI_TIMELINE_SEEK_REVEAL,
              "seek shares the single command slot and forwards frame and flags");
        return MMS_E_CANCELLED;
    }) == MMS_E_CANCELLED && !f.live && f.accepted == 1 && f.refreshed == 1,
          "failed command discards the staged seek");
    f.duringPublish = [&] { f.owner.timelineSeekAllowed = false; };
    Check(f.Run([&] { return seek(&liveGrid, 21, 0); }) == MMS_E_STALE && !f.live && f.accepted == 1,
          "losing seek permission at publication rolls back the seek command");
    f.owner.timelineSeekAllowed = true;
    f.duringPublish = {};
    Check(f.Run([&] { return seek(&liveGrid, 21, 0); }) == MMS_OK &&
          f.accepted == 2 && f.refreshed == 2 && !f.live,
          "a valid direct seek command commits and refreshes once");

    const auto setMode = [&](const MmsUiTimelineViewV1* v, int32_t mode) {
        return timeline.setEditMode(timeline.context, v, mode);
    };
    const auto selectModel = [&](const MmsUiTimelineViewV1* v, const MmsObjectRef* m) {
        return timeline.selectActiveModel(timeline.context, v, m);
    };
    const MmsObjectRef validRef{{11, 22}, 3};
    const MmsObjectRef zeroRef{};
    const MmsObjectRef badGenRef{{11, 22}, 0};
    const MmsObjectRef badIdRef{{0, 0}, 3};
    Check(f.Run([&] { return setMode(&liveGrid, MMS_EDIT_MODE_ROTATE); }) == MMS_E_UNSUPPORTED &&
          f.Run([&] { return selectModel(&liveGrid, nullptr); }) == MMS_E_UNSUPPORTED,
          "mode switches require ui.timeline.mode capability");
    f.owner.timelineModeAllowed = true;
    f.owner.selectionCommandAllowed = false;
    Check(f.Run([&] { return setMode(&liveGrid, MMS_EDIT_MODE_ROTATE); }) == MMS_E_UNSUPPORTED &&
          f.Run([&] { return selectModel(&liveGrid, &validRef); }) == MMS_E_UNSUPPORTED,
          "mode switches require ui.command alongside ui.timeline.mode");
    f.owner.selectionCommandAllowed = true;
    Check(setMode(&liveGrid, MMS_EDIT_MODE_ROTATE) == MMS_E_NOT_READY &&
          selectModel(&liveGrid, nullptr) == MMS_E_NOT_READY,
          "mode switches require an active direct UI command");
    Check(f.Run([&] {
        Check(timeline.setEditMode(nullptr, &liveGrid, MMS_EDIT_MODE_NONE) == MMS_E_ARGUMENT &&
              setMode(nullptr, MMS_EDIT_MODE_NONE) == MMS_E_ARGUMENT &&
              setMode(&liveGrid, -1) == MMS_E_ARGUMENT &&
              setMode(&liveGrid, MMS_EDIT_MODE_TOOL_DRAG) == MMS_E_ARGUMENT &&
              setMode(&liveGrid, MMS_EDIT_MODE_SCALE + 1) == MMS_E_ARGUMENT &&
              setMode(&staleRev, MMS_EDIT_MODE_NONE) == MMS_E_STALE,
              "invalid, transient or stale editMode requests fail before provider");
        Check(timeline.selectActiveModel(nullptr, &liveGrid, nullptr) == MMS_E_ARGUMENT &&
              selectModel(nullptr, nullptr) == MMS_E_ARGUMENT &&
              selectModel(&liveGrid, &badGenRef) == MMS_E_ARGUMENT &&
              selectModel(&liveGrid, &badIdRef) == MMS_E_ARGUMENT &&
              selectModel(&staleRev, nullptr) == MMS_E_STALE,
              "invalid, partial or stale selectActiveModel requests fail before provider");
        Check(setMode(&liveGrid, MMS_EDIT_MODE_MOVE) == MMS_OK &&
              setMode(&liveGrid, MMS_EDIT_MODE_NONE) == MMS_E_CONFLICT &&
              selectModel(&liveGrid, nullptr) == MMS_E_CONFLICT &&
              f.receivedEditMode == MMS_EDIT_MODE_MOVE,
              "setEditMode shares the single command slot");
        return MMS_E_CANCELLED;
    }) == MMS_E_CANCELLED && !f.live && f.accepted == 2 && f.refreshed == 2,
          "failed command discards staged editMode");
    f.duringPublish = [&] { f.owner.timelineModeAllowed = false; };
    Check(f.Run([&] { return setMode(&liveGrid, MMS_EDIT_MODE_ROTATE); }) == MMS_E_STALE && !f.live && f.accepted == 2,
          "losing mode permission at publication rolls back");
    f.owner.timelineModeAllowed = true;
    f.duringPublish = {};
    Check(f.Run([&] { return setMode(&liveGrid, MMS_EDIT_MODE_ROTATE); }) == MMS_OK &&
          f.accepted == 3 && f.refreshed == 3 && !f.live,
          "valid setEditMode commits and refreshes once");
    Check(f.Run([&] { return selectModel(&liveGrid, &validRef); }) == MMS_OK &&
          f.receivedModelSet && SameBytes(f.receivedModel, validRef) &&
          f.accepted == 4 && f.refreshed == 4,
          "valid selectActiveModel forwards object ref");
    Check(f.Run([&] { return selectModel(&liveGrid, &zeroRef); }) == MMS_OK &&
          !f.receivedModelSet && f.accepted == 5 && f.refreshed == 5,
          "all-zero MmsObjectRef normalizes to camera mode (nullptr)");
}

void ModelMemberCommands() {
    RowCommandAuthority();
    ModelGroupCommandAuthority();
    TimelineScrollCommandAuthority();
    ModelMarksAccess();
    BoneEditsAccess();
    SelectionFixture f;
    const auto& api = f.selection;
    auto view = OutputMarker<MmsModelSelectionV1>();
    const auto before = view;
    MmsModelMemberV1 target{MMS_TIMELINE_BONE,3,UINT32_MAX};
    const auto read = [&] { return api.readModelMembers(api.context,&view,&target,1); };
    const auto clear = [&] {
        return api.applyModelMembers(api.context,&f.memberView,MMS_SELECTION_CLEAR,nullptr,0);
    };
    Check(read() == MMS_E_UNSUPPORTED && f.Run(clear) == MMS_E_UNSUPPORTED && SameBytes(view,before),
          "key rights alone cannot read or change list membership");
    f.owner.membersReadAllowed = true;
    Check(api.readModelMembers(api.context,&view,reinterpret_cast<MmsModelMemberV1*>(&view),1) == MMS_E_ARGUMENT &&
          SameBytes(view,before) && read() == MMS_OK && SameBytes(view,f.memberView) &&
          SameBytes(target,f.members[0]) && f.Run(clear) == MMS_E_UNSUPPORTED,
          "read-only membership and non-overlapping results");
    f.owner.membersReadAllowed = false;
    f.owner.membersEditAllowed = true;
    f.owner.selectionCommandAllowed = false;
    Check(read() == MMS_OK && f.Run(clear) == MMS_E_UNSUPPORTED &&
          f.Run([&] { return f.Add(); }) == MMS_E_UNSUPPORTED && !f.prepares,
          "neither key nor member edit grants direct command authority");
    f.owner.selectionCommandAllowed = true;
    const auto activate = [&](const MmsModelMemberV1* members, uint32_t count) {
        return api.applyModelMembers(api.context,&f.memberView,MMS_SELECTION_ACTIVATE_MORPH,members,count);
    };
    const MmsModelMemberV1 pair[]{{MMS_TIMELINE_MORPH,3,7},{MMS_TIMELINE_MORPH,5,9}};
    const MmsModelMemberV1 bone{MMS_TIMELINE_BONE,1,UINT32_MAX};
    Check(f.Run([&] {
        Check(activate(nullptr,0) == MMS_E_ARGUMENT && activate(pair,2) == MMS_E_ARGUMENT &&
              activate(&bone,1) == MMS_E_ARGUMENT && !f.prepares && activate(pair,1) == MMS_OK,
              "only a single morph target may change the active panel");
        return MMS_E_CANCELLED;
    }) == MMS_E_CANCELLED && !f.live && !f.publications, "revoked panel activation leaves no staged change");
    f.duringPrepare = [&] {
        Check(read() == MMS_E_BUSY && f.Query(f.view) == MMS_E_BUSY && clear() == MMS_E_BUSY,
              "member preparation cannot reenter either selection read");
    };
    Check(f.Run([&] {
        Check(f.registry.WithReadOnlyCallback(clear) == MMS_E_NOT_READY && clear() == MMS_OK &&
              f.Add() == MMS_E_CONFLICT && f.Submit() == MMS_E_CONFLICT && f.Apply() == MMS_E_CONFLICT,
              "one captured member command excludes all other staged changes");
        return MMS_E_CANCELLED;
    }) == MMS_E_CANCELLED && !f.live && !f.publications, "abort the exclusive membership change");
    f.duringPrepare = {};
    Check(f.Run([&] {
        Check(f.Add() == MMS_OK && clear() == MMS_E_CONFLICT, "member edits cannot replace staged keys");
        return MMS_E_CANCELLED;
    }) == MMS_E_CANCELLED, "discard staged keys on callback failure");
    f.duringPublish = [&] { f.owner.membersEditAllowed = false; };
    Check(f.Run(clear) == MMS_E_STALE && !f.accepted && !f.live,
          "losing member permission at publication rejects even with key rights");
    f.owner.membersEditAllowed = true;
    f.duringPublish = [&] { f.owner.selectionCommandAllowed = false; };
    Check(f.Run(clear) == MMS_E_STALE && !f.accepted && !f.live,
          "losing command authority at publication rolls back the change");
    f.owner.selectionCommandAllowed = true;
    f.owner.selectionEditAllowed = false;
    f.duringPublish = {};
    Check(f.Query(f.view) == MMS_E_UNSUPPORTED && f.Run(clear) == MMS_OK && f.accepted == 1 &&
          f.refreshed == 1 && !f.live, "member-only clients do not gain key privileges");
}

void TimelineSelectionAccess() {
    using F = SelectionFixture;
    F f;
    const auto& api = f.selection;
    const auto marker = OutputMarker<F::View>();
    auto out = marker;
    std::array<F::Key, 4> keys;
    std::memset(keys.data(), 0xa5, sizeof(keys));
    const auto before = keys;
    const auto read = [&] { return f.Query(out, keys.data(), 4); };
    MmsHandle token = 23;
    const auto move = [&] {
        return api.beginTimelineMove(api.context, 1, &f.view, MMS_SELECTION_ADD, &f.addition, 1, &token);
    };
    f.owner.timelineEditAllowed = true;
    f.owner.selectionEditAllowed = false;
    Check(read() == MMS_E_UNSUPPORTED && f.Run([&] { return f.Add(); }) == MMS_E_UNSUPPORTED &&
          move() == MMS_E_UNSUPPORTED, "key movement grants no standalone selection access");
    f.owner.selectionReadAllowed = true;
    Check(f.Query(out) == MMS_OK && SameBytes(out, f.view) &&
          f.Run([&] { return f.Add(); }) == MMS_E_UNSUPPORTED && move() == MMS_E_UNSUPPORTED,
          "read-only selection grants metadata but no writes");
    f.owner.selectionReadAllowed = false;
    f.owner.selectionEditAllowed = true;
    f.owner.timelineEditAllowed = false;
    Check(move() == MMS_E_UNSUPPORTED && token == 23, "selection editing alone cannot initiate movement");
    f.owner.timelineEditAllowed = true;
    out = marker;
    const auto reads = f.reads;
    f.owner.inputActive = false;
    Check(read() == MMS_E_NOT_READY && f.Add() == MMS_E_NOT_READY, "inactive owner cannot use selection");
    f.owner.inputActive = true;
    f.owner.stopping = true;
    Check(read() == MMS_E_NOT_READY && f.Add() == MMS_E_NOT_READY, "stopping owner cannot use selection");
    f.owner.stopping = false;
    std::array<MmsResult, 3> status{};
    std::thread worker([&] { status = {read(), f.Add(), move()}; });
    worker.join();
    for (auto r : status) Check(r == MMS_E_THREAD, "all selection entries require the owning thread");
    Check(f.Add() == MMS_E_NOT_READY && move() == MMS_E_NOT_READY && token == 23 &&
          SameBytes(keys, before) && SameBytes(out, marker) && f.reads == reads && !f.prepares,
          "denied calls preserve outputs and cannot reach the provider");

    auto bad = marker;
    ++bad.h.minor;
    const auto saved = bad;
    Check(api.readTimeline(api.context, nullptr, keys.data(), 4) == MMS_E_ARGUMENT &&
          f.Query(bad, keys.data(), 4) == MMS_E_ARGUMENT && SameBytes(bad, saved) &&
          f.Query(out, nullptr, 1) == MMS_E_ARGUMENT && SameBytes(out, marker) && SameBytes(keys, before),
          "invalid selection output arguments preserve both buffers");
    auto shortResult = marker;
    shortResult.keyCount = f.view.keyCount;
    Check(f.Query(out, keys.data(), 2) == MMS_E_MEMORY && SameBytes(out, shortResult) && SameBytes(keys, before),
          "a short key buffer publishes only the required count");
    out = marker;
    f.readStatus = MMS_E_BUSY;
    Check(read() == MMS_E_BUSY && SameBytes(out, marker) && SameBytes(keys, before),
          "a failed provider cannot publish its temporary values");
    f.readStatus = MMS_OK;
    f.duringRead = [] { throw std::bad_alloc(); };
    Check(read() == MMS_E_MEMORY && SameBytes(out, marker) && SameBytes(keys, before),
          "allocation failure is distinct from a short buffer");
    f.duringRead = [&] {
        auto nested = marker;
        Check(f.Query(nested) == MMS_E_BUSY && SameBytes(nested, marker), "selection reads cannot recurse");
    };
    f.view.keyCount = 2;
    Check(read() == MMS_E_FAILED && SameBytes(out, marker) && SameBytes(keys, before),
          "a provider cannot report fewer keys than its copy");
    f.view.keyCount = 3;
    f.selected.front().flags = MMS_SELECTION_PARTIAL;
    Check(read() == MMS_E_FAILED && SameBytes(out, marker) && SameBytes(keys, before),
          "partial selection only describes a compound display key");
    f.selected.front().flags = 0;
    f.duringRead = [&] { f.owner.selectionEditAllowed = false; };
    Check(read() == MMS_E_STALE && SameBytes(out, marker) && SameBytes(keys, before),
          "losing the last selection capability revokes an in-flight read");
    f.owner.selectionEditAllowed = true;
    f.duringRead = [&] { f.router.Retire(f.owner); };
    Check(read() == MMS_E_STALE && SameBytes(out, marker) && SameBytes(keys, before),
          "owner retirement during selection read revokes the result");
    f.duringRead = [&] { f.refresh.AdvanceProjectEpoch(); };
    Check(read() == MMS_E_STALE && SameBytes(out, marker) && SameBytes(keys, before),
          "project replacement during read revokes both outputs");
    f.view.projectEpoch = f.refresh.ProjectEpoch();
    f.duringRead = {};
    Check(read() == MMS_OK && SameBytes(out, f.view) && SameBytes(keys.back(), before.back()),
          "edit permission includes read and unused output capacity is untouched");
    for (const auto& key : f.selected)
        Check(std::count_if(keys.begin(), keys.end() - 1, [&](const auto& value) { return SameBytes(value, key); }) == 1,
              "preserve signed frames, track identity and partial display marks independently of order");
    f.selected.clear();
    f.view.keyCount = 0;
    ++f.view.selectionRevision;
    const auto previous = keys;
    Check(read() == MMS_OK && SameBytes(out, f.view) && SameBytes(keys, previous),
          "empty selection publishes the new revision with no key writes");
}

void TimelineSelectionRequests() {
    using F = SelectionFixture;
    F f;
    const auto send = [&](const F::View* view, uint32_t op, const F::Key* keys, uint32_t count) {
        return f.Run([&] { return f.selection.applyTimeline(f.selection.context, view, op, keys, count); });
    };
    const auto valid = &f.view;
    const auto key = &f.addition;
    Check(send(nullptr, MMS_SELECTION_ADD, key, 1) == MMS_E_ARGUMENT &&
          send(valid, 0, key, 1) == MMS_E_ARGUMENT && send(valid, 5, key, 1) == MMS_E_ARGUMENT &&
          send(valid, MMS_SELECTION_CLEAR, key, 0) == MMS_E_ARGUMENT &&
          send(valid, MMS_SELECTION_CLEAR, nullptr, 1) == MMS_E_ARGUMENT,
          "selection edits require a snapshot, a known operation and empty CLEAR input");
    for (auto op : {MMS_SELECTION_ADD, MMS_SELECTION_REMOVE, MMS_SELECTION_REPLACE}) {
        const F::Key duplicate[]{*key, f.selected.front(), *key};
        Check(send(valid, op, nullptr, 1) == MMS_E_ARGUMENT && send(valid, op, key, 0) == MMS_E_ARGUMENT &&
              send(valid, op, duplicate, 3) == MMS_E_ARGUMENT,
              "nonempty selection edits require distinct logical keys, including nonadjacent duplicates");
    }
    auto bad = f.view;
    ++bad.h.minor;
    Check(send(&bad, MMS_SELECTION_ADD, key, 1) == MMS_E_ARGUMENT, "unknown selection header");
    bad = f.view;
    --bad.h.size;
    Check(send(&bad, MMS_SELECTION_ADD, key, 1) == MMS_E_ARGUMENT, "short selection header");
    bad = f.view;
    bad.selectionRevision = 0;
    Check(send(&bad, MMS_SELECTION_ADD, key, 1) == MMS_E_ARGUMENT, "zero selection revision");
    bad = f.view;
    ++bad.projectEpoch;
    Check(send(&bad, MMS_SELECTION_ADD, key, 1) == MMS_E_STALE, "foreign project epoch");
    const auto invalid = [&](F::Key k) {
        Check(send(valid, MMS_SELECTION_REPLACE, &k, 1) == MMS_E_ARGUMENT,
              "invalid timeline domain, identity or flags must fail before preparation");
    };
    invalid({MMS_TIMELINE_CAMERA, UINT32_MAX, UINT32_MAX, 8, 0});
    invalid({MMS_TIMELINE_BONE, 3, 7, 8, 0});
    invalid({MMS_TIMELINE_MORPH, 2, UINT32_MAX, 8, 0});
    invalid({MMS_TIMELINE_DISPLAY, 2, 0, 8, 0});
    invalid(f.selected.back());
    invalid({MMS_TIMELINE_BONE, 2, 7, INT32_MIN, 0});
    invalid({MMS_TIMELINE_BONE, 2, 7, INT32_MAX, 0});
    invalid({MMS_UI_TIMELINE_GROUP, 2, 0, 8, 0});
    Check(!f.prepares && !f.publications, "invalid selections never reach the provider");
    const F::Key mixed[]{f.selected.front(), f.selected[1], {MMS_TIMELINE_DISPLAY, 2, UINT32_MAX, 0, 0}};
    Check(send(valid, MMS_SELECTION_REPLACE, mixed, 3) == MMS_OK && f.operation == MMS_SELECTION_REPLACE &&
          f.received.size() == 3 && f.accepted == 1, "different tracks at one signed frame and fixed roots are selectable");
    f.view.modelSlot = UINT32_MAX;
    invalid(*key);
    invalid({MMS_TIMELINE_LIGHT, 1, UINT32_MAX, 8, 0});
    invalid({MMS_TIMELINE_GRAVITY, UINT32_MAX, 2, 8, 0});
    invalid({MMS_TIMELINE_ACCESSORY, UINT32_MAX, UINT32_MAX, 8, 0});
    const F::Key global[]{{MMS_TIMELINE_CAMERA, UINT32_MAX, UINT32_MAX, 0, 0},
                          {MMS_TIMELINE_SHADOW, UINT32_MAX, UINT32_MAX, -2, 0},
                          {MMS_TIMELINE_ACCESSORY, 3, UINT32_MAX, -2, 0},
                          {MMS_TIMELINE_ACCESSORY, 9, UINT32_MAX, -2, 0}};
    Check(send(valid, MMS_SELECTION_REMOVE, global, 4) == MMS_OK && f.operation == MMS_SELECTION_REMOVE &&
          f.received.size() == 4 && send(valid, MMS_SELECTION_CLEAR, nullptr, 0) == MMS_OK &&
          f.operation == MMS_SELECTION_CLEAR && f.received.empty() && f.accepted == 3 && !f.live,
          "global tracks, distinct accessory owners and CLEAR reach the provider independently");
}

void TimelineSelectionCommands() {
    using F = SelectionFixture;
    F f;
    const auto queue = [&] {
        const auto& other = f.otherSelection;
        Check(other.applyTimeline(other.context, &f.view, MMS_SELECTION_ADD, &f.addition, 1) == MMS_E_NOT_READY &&
              f.registry.WithReadOnlyCallback([&] { return f.Add(); }) == MMS_E_NOT_READY,
              "same-name peers and nested callbacks cannot borrow selection authority");
        auto source = f.view;
        auto requested = f.addition;
        Check(f.selection.applyTimeline(f.selection.context, &source, MMS_SELECTION_ADD, &requested, 1) == MMS_OK,
              "queue a complete selection operation");
        requested.frame = -8;
        ++source.sceneRevision;
        Check(f.Add() == MMS_E_CONFLICT && f.Submit() == MMS_E_CONFLICT && f.Apply() == MMS_E_CONFLICT &&
              f.live == 1 && f.received.size() == 1 && SameBytes(f.received.front(), f.addition),
              "selection owns a single copied request and excludes curve settings and edits");
        return MMS_OK;
    };
    for (bool settings : {false, true}) {
        Check(f.Run([&] {
            Check((settings ? f.Submit() : f.Apply()) == MMS_OK && f.Add() == MMS_E_CONFLICT,
                  "a curve command excludes a second selection change");
            return MMS_E_CANCELLED;
        }) == MMS_E_CANCELLED && !f.prepares && !f.attempts && !f.settingsAttempts,
              "a conflict does not force publication of an abandoned curve command");
    }
    Check(f.Run([&] { queue(); return MMS_E_CANCELLED; }) == MMS_E_CANCELLED && !f.live &&
          f.Run([&]() -> MmsResult { queue(); throw std::bad_alloc(); }) == MMS_E_MEMORY && !f.live &&
          f.Run([] { return MMS_OK; }) == MMS_OK && !f.publications,
          "failed commands discard the pending selection before the next invocation");
    f.duringPrepare = [&] {
        auto nested = OutputMarker<F::View>();
        const auto saved = nested;
        Check(f.Query(nested) == MMS_E_BUSY && SameBytes(nested, saved) && f.Add() == MMS_E_BUSY &&
              f.Apply() == MMS_E_BUSY && f.Submit() == MMS_E_BUSY,
              "preparation blocks recursive selection and curve calls");
        f.router.Retire(f.owner);
    };
    Check(f.Run([&] { return f.Add(); }) == MMS_E_STALE && !f.live && !f.publications,
          "retirement during preparation revokes the in-flight candidate");
    f.duringPrepare = {};
    f.prepareStatus = MMS_E_NOT_FOUND;
    Check(f.Run([&] { return f.Add(); }) == MMS_E_NOT_FOUND && !f.live && !f.publications,
          "a missing participant discards even a partially prepared change");
    f.prepareStatus = MMS_OK;
    const auto invalidate = [&](auto action, MmsResult expected) {
        Check(f.Run([&] { queue(); action(); return MMS_OK; }) == expected &&
              !f.live && !f.publications && !f.accepted && !f.refreshed,
              "revalidate the pending command, owner, source and project before accepting a selection");
    };
    invalidate([&] { ++f.view.selectionRevision; }, MMS_E_STALE);
    invalidate([&] { ++f.view.sceneRevision; }, MMS_E_STALE);
    invalidate([&] { f.router.Retire(f.owner); }, MMS_E_STALE);
    invalidate([&] { f.owner.selectionEditAllowed = false; }, MMS_E_STALE);
    f.owner.selectionEditAllowed = true;
    invalidate([&] { f.commandAllowed = false; }, MMS_E_BUSY);
    Check(f.Run([&] { return f.Add(); }) == MMS_E_BUSY, "the command gate also applies before preparation");
    f.commandAllowed = true;
    invalidate([&] { f.refresh.AdvanceProjectEpoch(); }, MMS_E_STALE);
    f.view.projectEpoch = f.refresh.ProjectEpoch();
    f.duringPublish = [&] {
        auto nested = OutputMarker<F::View>();
        const auto saved = nested;
        Check(f.Query(nested) == MMS_E_BUSY && SameBytes(nested, saved) &&
              f.ui.invoke(f.ui.context, S("example.catalog.parameter"), {}, {}) == MMS_E_BUSY,
              "selection publication cannot call back into a second command or expose a partial snapshot");
    };
    f.publishStatus = MMS_E_BUSY;
    Check(f.Run(queue) == MMS_E_BUSY && f.publications == 1 && !f.live && !f.accepted && !f.refreshed,
          "propagate publication failure without accepting or refreshing the selection");
    f.publishStatus = MMS_OK;
    Check(f.Run(queue) == MMS_OK && f.operation == MMS_SELECTION_ADD && f.publications == 2 &&
          f.accepted == 1 && f.refreshed == 1 && !f.live && !f.writes && !f.settingsWrites,
          "successful direct command accepts and refreshes exactly one selection after callback exit");
    f.duringPublish = [&] { f.router.Retire(f.owner); };
    Check(f.Run(queue) == MMS_E_STALE && f.publications == 3 && f.accepted == 1 && f.refreshed == 1 && !f.live,
          "retirement during publication releases the unaccepted change");
}
