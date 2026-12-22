// Round 16K: controlled write-back for 22 MMDMainData editor/mode scalars and
// 12 MMDMainData wide-char directory/media paths, with full V926/V932 offset
// support and undo/redo history.

struct EditorStateScalars {
    std::array<uint8_t, 15> flags{};
    float kinectSavedValue = 0.f;
    std::array<int32_t, 6> ints{};
};

std::array<std::pair<size_t, size_t>, 22> EditorStateFieldRanges(LegacyMmdLayout layout) noexcept {
    return {{
        {layout.Offset(0x9FCC1), 1},
        {layout.Offset(0x9FCC2), 1},
        {layout.Offset(0x9FCDC), 1},
        {layout.Offset(0xA1370), 1},
        {layout.Offset(0xA1371), 1},
        {layout.Offset(0xA1372), 1},
        {layout.Offset(0xA1373), 1},
        {layout.Offset(0xA137D), 1},
        {layout.Offset(0xA148C), 1},
        {layout.Offset(0xA15D8), 1},
        {layout.Offset(0xA16EC), 1},
        {layout.Offset(0xA1B31), 1},
        {layout.Offset(0xA1BB4), 1},
        {layout.Offset(0xA1E14), 1},
        {layout.Offset(0xA54D8), 1},
        {layout.Offset(0xA1374), sizeof(float)},
        {layout.Offset(0x9FA80), sizeof(int32_t)},
        {layout.Offset(0x9FCA4), sizeof(int32_t)},
        {layout.Offset(0xA11E0), sizeof(int32_t)},
        {layout.Offset(0xA1B34), sizeof(int32_t)},
        {layout.Offset(0xA1B50), sizeof(int32_t)},
        {layout.Offset(0xA1E18), sizeof(int32_t)},
    }};
}

bool EditorStateByte(size_t byte, LegacyMmdLayout layout) noexcept {
    for (const auto& [offset, size] : EditorStateFieldRanges(layout))
        if (byte >= offset && byte < offset + size) return true;
    return false;
}

EditorStateScalars ReadEditorStateScalars(const MMDApp& app) noexcept {
    EditorStateScalars s{};
    s.flags[0] = app.state.physicsResetPending ? 1u : 0u;
    s.flags[1] = app.state.playbackFrameChanged ? 1u : 0u;
    s.flags[2] = app.state.timelineAdvanceDue ? 1u : 0u;
    s.flags[3] = app.state.kinectMirrorEnabled ? 1u : 0u;
    s.flags[4] = app.state.kinectInitLostBone ? 1u : 0u;
    s.flags[5] = app.state.depthTextureCompositionEnabled ? 1u : 0u;
    s.flags[6] = app.state.kinectCaptureActive ? 1u : 0u;
    s.flags[7] = app.state.automaticFrameAdvanceEnabled ? 1u : 0u;
    s.flags[8] = app.state.modelReloadPending ? 1u : 0u;
    s.flags[9] = app.state.timelineRangeApplyEnabled ? 1u : 0u;
    s.flags[10] = app.state.waveEnabled ? 1u : 0u;
    s.flags[11] = app.state.sceneModified ? 1u : 0u;
    s.flags[12] = app.state.enhancedModelDirty ? 1u : 0u;
    s.flags[13] = app.state.autoRepeat;
    s.flags[14] = app.state.windowLayoutReady ? 1u : 0u;
    s.kinectSavedValue = app.state.fpsLimitSaved;
    s.ints[0] = static_cast<int32_t>(app.state.captureMode);
    s.ints[1] = app.state.coordinateSystem;
    s.ints[2] = app.state.activeRenderPass;
    s.ints[3] = static_cast<int32_t>(app.state.a0B10);
    s.ints[4] = app.state.accessoryRenderSplitOrder;
    s.ints[5] = static_cast<int32_t>(app.state.messageSeen);
    return s;
}

EditorStateScalars LoadEditorStateScalars(const std::vector<unsigned char>& bytes, LegacyMmdLayout layout) noexcept {
    EditorStateScalars s{};
    const auto fields = EditorStateFieldRanges(layout);
    for (unsigned i = 0; i < 15; ++i) s.flags[i] = Load<uint8_t>(bytes, fields[i].first);
    s.kinectSavedValue = Load<float>(bytes, fields[15].first);
    for (unsigned i = 0; i < 6; ++i) s.ints[i] = Load<int32_t>(bytes, fields[16 + i].first);
    return s;
}

bool SameEditorStateMasked(const EditorStateScalars& a, const EditorStateScalars& b, uint32_t mask) noexcept {
    for (unsigned i = 0; i < 15; ++i)
        if ((mask & (1u << i)) && a.flags[i] != b.flags[i]) return false;
    if ((mask & (1u << 15)) && std::memcmp(&a.kinectSavedValue, &b.kinectSavedValue, sizeof(float)) != 0)
        return false;
    for (unsigned i = 0; i < 6; ++i)
        if ((mask & (1u << (16 + i))) && a.ints[i] != b.ints[i]) return false;
    return true;
}

bool ValidEditorStateScalars(const EditorStateScalars& s, uint32_t mask) noexcept {
    for (unsigned i = 0; i < 15; ++i) {
        if (i == 13) continue; // menu124_timer_flag is full uint8_t
        if ((mask & (1u << i)) && s.flags[i] > 1) return false;
    }
    if ((mask & (1u << 15)) && (!std::isfinite(s.kinectSavedValue) || s.kinectSavedValue < 0.f || s.kinectSavedValue > 1000.f))
        return false;
    if ((mask & (1u << 16)) && (s.ints[0] < 0 || s.ints[0] > 3)) return false;
    if ((mask & (1u << 17)) && (s.ints[1] < 0 || s.ints[1] > 2)) return false;
    if ((mask & (1u << 18)) && (s.ints[2] < 0 || s.ints[2] > 64)) return false;
    if ((mask & (1u << 19)) && s.ints[3] < 0) return false;
    if ((mask & (1u << 20)) && (s.ints[4] < 0 || s.ints[4] > 255)) return false;
    if ((mask & (1u << 21)) && s.ints[5] < 0) return false;
    return true;
}

void WriteEditorStateScalars(MMDApp& app, const EditorStateScalars& s, uint32_t mask) noexcept {
    if (mask & (1u << 0)) app.state.physicsResetPending = s.flags[0];
    if (mask & (1u << 1)) app.state.playbackFrameChanged = s.flags[1];
    if (mask & (1u << 2)) app.state.timelineAdvanceDue = s.flags[2];
    if (mask & (1u << 3)) app.state.kinectMirrorEnabled = s.flags[3];
    if (mask & (1u << 4)) app.state.kinectInitLostBone = s.flags[4];
    if (mask & (1u << 5)) app.state.depthTextureCompositionEnabled = s.flags[5];
    if (mask & (1u << 6)) app.state.kinectCaptureActive = s.flags[6];
    if (mask & (1u << 7)) app.state.automaticFrameAdvanceEnabled = s.flags[7];
    if (mask & (1u << 8)) app.state.modelReloadPending = s.flags[8];
    if (mask & (1u << 9)) app.state.timelineRangeApplyEnabled = s.flags[9];
    if (mask & (1u << 10)) app.state.waveEnabled = s.flags[10];
    if (mask & (1u << 11)) app.state.sceneModified = s.flags[11];
    if (mask & (1u << 12)) app.state.enhancedModelDirty = s.flags[12];
    if (mask & (1u << 13)) app.state.autoRepeat = s.flags[13];
    if (mask & (1u << 14)) app.state.windowLayoutReady = s.flags[14];
    if (mask & (1u << 15)) app.state.fpsLimitSaved = s.kinectSavedValue;
    if (mask & (1u << 16)) app.state.captureMode = static_cast<std::uint32_t>(s.ints[0]);
    if (mask & (1u << 17)) app.state.coordinateSystem = s.ints[1];
    if (mask & (1u << 18)) app.state.activeRenderPass = s.ints[2];
    if (mask & (1u << 19)) app.state.a0B10 = static_cast<std::uint32_t>(s.ints[3]);
    if (mask & (1u << 20)) app.state.accessoryRenderSplitOrder = s.ints[4];
    if (mask & (1u << 21)) app.state.messageSeen = static_cast<std::uint32_t>(s.ints[5]);
}

struct LegacyEditorStateChange final : HistoryChange, std::enable_shared_from_this<LegacyEditorStateChange> {
    MMDApp& app;
    SharedHistory& history;
    const DWORD thread = GetCurrentThreadId();
    const uint64_t scene;
    const EditorStateScalars before, after;
    const uint32_t mask;
    const bool ordinary;
    uint64_t serial = 1;
    bool applied = false;

    LegacyEditorStateChange(MMDApp& a, SharedHistory& h, EditorStateScalars b, EditorStateScalars n, uint32_t m, bool normal)
        : app(a), history(h), scene(a.SceneGeneration()), before(b), after(n), mask(m), ordinary(normal) {}

    bool Structure() const noexcept {
        return thread == GetCurrentThreadId() &&
            (ordinary ? NativeHistory(&app) : BoundNativePoseHistory(&app)) == &history &&
            app.SceneGeneration() == scene;
    }
    bool Current() const noexcept {
        return Structure() && SameEditorStateMasked(ReadEditorStateScalars(app), applied ? after : before, mask);
    }
    struct Candidate final : PreparedHistoryChange {
        std::shared_ptr<LegacyEditorStateChange> source;
        const bool forward;
        const uint64_t serial;
        bool consumed = false;
        Candidate(std::shared_ptr<LegacyEditorStateChange> s, bool f)
            : source(std::move(s)), forward(f), serial(source->serial) {}
        bool IsCurrent() const noexcept override {
            return !consumed && source->serial == serial && source->applied != forward &&
                source->Current() && Ready(source->app, true);
        }
        void Publish() noexcept override {
            if (!IsCurrent()) std::terminate();
            consumed = true;
            WriteEditorStateScalars(source->app, forward ? source->after : source->before, source->mask);
            source->applied = forward;
            ++source->serial;
        }
    };
    MmsResult Prepare(bool forward, std::unique_ptr<PreparedHistoryChange>& out) noexcept override {
        out.reset();
        if (applied == forward || !Current() || !Ready(app, true)) return MMS_E_STALE;
        try {
            out = std::make_unique<Candidate>(this->shared_from_this(), forward);
            return MMS_OK;
        } catch (...) { return MMS_E_MEMORY; }
    }
    uint64_t RetainedBytes() const noexcept override { return sizeof(*this); }
    bool RequiresPhysicsReset() const noexcept override { return false; }
    HistoryEffects Effects() const noexcept override { return HistoryEffects::All; }
};

MmsResult PlanEditorStateBlock(MMDApp& app, SharedHistory& history,
        const std::shared_ptr<LegacySceneMemoryView>& view,
        const LegacySceneMemoryEdits::Block& block, std::shared_ptr<HistoryChange>& out, bool ordinary = false) {
    if (block.allocationIndex || !block.changedPointers.empty()) return MMS_E_UNSUPPORTED;
    if (block.sourceIdentity != reinterpret_cast<uintptr_t>(&app.state) || !block.storageType ||
        *block.storageType != typeid(MMDAppState) || block.snapshotCount != 1 ||
        block.elementBytes != sizeof(MMDAppState) || block.sourceCapacityBytes != sizeof(MMDAppState) ||
        block.before.size() != sizeof(MMDAppState) || block.after.size() != sizeof(MMDAppState))
        return MMS_E_STALE;
    const auto layout = view->Layout();
    const auto fields = EditorStateFieldRanges(layout);
    uint32_t mask = 0;
    for (const auto& span : block.changed) {
        for (size_t byte = span.offset; byte < span.offset + span.bytes; ++byte) {
            for (unsigned i = 0; i < fields.size(); ++i) {
                if (byte >= fields[i].first && byte < fields[i].first + fields[i].second) {
                    mask |= 1u << i;
                    break;
                }
            }
        }
    }
    if (!mask) return MMS_OK;
    const auto before = LoadEditorStateScalars(block.before, layout);
    const auto after = LoadEditorStateScalars(block.after, layout);
    if (!SameEditorStateMasked(ReadEditorStateScalars(app), before, mask)) return MMS_E_STALE;
    if (SameEditorStateMasked(before, after, mask)) return MMS_OK;
    if (!ValidEditorStateScalars(after, mask)) return MMS_E_ARGUMENT;
    out = std::make_shared<LegacyEditorStateChange>(app, history, before, after, mask, ordinary);
    return MMS_OK;
}

// ---------------------------------------------------------------------------
// 12 MMDMainData wide-char path fields controlled write-back
// ---------------------------------------------------------------------------
struct PathSlotSpec {
    size_t offset;
    size_t capacity; // wchar_t count
};

std::array<PathSlotSpec, 12> PathFieldSpecs(LegacyMmdLayout layout) noexcept {
    return {{
        {layout.Offset(0x000D8), 256},
        {layout.Offset(0x9F0B8), 256},
        {layout.Offset(offsetof(MMDAppState, pictureBackgroundPath)), 256},
        {layout.Offset(0xA16EE), 256},
        {layout.Offset(0xA1924), 256},
        {layout.Offset(0xA1E1C), 1000},
        {layout.Offset(0xA25EC), 1000},
        {layout.Offset(0xA2DBC), 1000},
        {layout.Offset(0xA358C), 1000},
        {layout.Offset(0xA3D5C), 1000},
        {layout.Offset(0xA452C), 1000},
        {layout.Offset(0xA4CFC), 1000},
    }};
}

bool PathBlockByte(size_t byte, LegacyMmdLayout layout) noexcept {
    for (const auto& spec : PathFieldSpecs(layout))
        if (byte >= spec.offset && byte < spec.offset + spec.capacity * sizeof(wchar_t)) return true;
    return false;
}

wchar_t* AppPathSlot(MMDApp& app, unsigned slot, size_t& capacity) noexcept {
    switch (slot) {
        case 0: capacity = 256; return app.state.wavPath;
        case 1: capacity = 256; return app.state.aviBackgroundPath;
        case 2: capacity = 256; return app.state.pictureBackgroundPath;
        case 3: capacity = 256; return app.state.exeDir;
        case 4: capacity = 256; return app.state.envFileName;
        case 5: capacity = 1000; return app.state.dirModel;
        case 6: capacity = 1000; return app.state.dirUser;
        case 7: capacity = 1000; return app.state.dirAccs;
        case 8: capacity = 1000; return app.state.dirMotion;
        case 9: capacity = 1000; return app.state.dirPose;
        case 10: capacity = 1000; return app.state.dirWave;
        case 11: capacity = 1000; return app.state.dirBg;
        default: capacity = 0; return nullptr;
    }
}

bool LoadWideStringBounded(const std::vector<unsigned char>& bytes, size_t offset, size_t capacity, std::wstring& out) {
    if (offset + capacity * sizeof(wchar_t) > bytes.size()) return false;
    std::vector<wchar_t> tmp(capacity);
    std::memcpy(tmp.data(), bytes.data() + offset, capacity * sizeof(wchar_t));
    const size_t len = wcsnlen_s(tmp.data(), capacity);
    if (len >= capacity) return false; // must be NUL-terminated within buffer
    out.assign(tmp.data(), len);
    return true;
}

std::wstring ReadAppPath(MMDApp& app, unsigned slot) {
    size_t cap = 0;
    const wchar_t* src = AppPathSlot(app, slot, cap);
    if (!src || !cap) return {};
    const size_t len = wcsnlen_s(src, cap - 1);
    return std::wstring(src, len);
}

void WriteAppPath(MMDApp& app, unsigned slot, const std::wstring& value) noexcept {
    size_t cap = 0;
    wchar_t* dst = AppPathSlot(app, slot, cap);
    if (!dst || !cap) return;
    std::wmemset(dst, L'\0', cap);
    const size_t copyLen = (std::min)(value.size(), cap - 1);
    if (copyLen) std::wmemcpy(dst, value.data(), copyLen);
}

struct LegacyPathEdit {
    unsigned slot = 0;
    std::wstring before;
    std::wstring after;
};

struct LegacyPathBlockChange final : HistoryChange, std::enable_shared_from_this<LegacyPathBlockChange> {
    MMDApp& app;
    SharedHistory& history;
    const DWORD thread = GetCurrentThreadId();
    const uint64_t scene;
    const std::vector<LegacyPathEdit> edits;
    const bool ordinary;
    uint64_t serial = 1;
    bool applied = false;

    LegacyPathBlockChange(MMDApp& a, SharedHistory& h, std::vector<LegacyPathEdit> e, bool normal)
        : app(a), history(h), scene(a.SceneGeneration()), edits(std::move(e)), ordinary(normal) {}

    bool Structure() const noexcept {
        return thread == GetCurrentThreadId() &&
            (ordinary ? NativeHistory(&app) : BoundNativePoseHistory(&app)) == &history &&
            app.SceneGeneration() == scene;
    }
    bool Current() const noexcept {
        if (!Structure()) return false;
        for (const auto& edit : edits)
            if (ReadAppPath(app, edit.slot) != (applied ? edit.after : edit.before)) return false;
        return true;
    }
    struct Candidate final : PreparedHistoryChange {
        std::shared_ptr<LegacyPathBlockChange> source;
        const bool forward;
        const uint64_t serial;
        bool consumed = false;
        Candidate(std::shared_ptr<LegacyPathBlockChange> s, bool f)
            : source(std::move(s)), forward(f), serial(source->serial) {}
        bool IsCurrent() const noexcept override {
            return !consumed && source->serial == serial && source->applied != forward &&
                source->Current() && Ready(source->app, true);
        }
        void Publish() noexcept override {
            if (!IsCurrent()) std::terminate();
            consumed = true;
            for (const auto& edit : source->edits)
                WriteAppPath(source->app, edit.slot, forward ? edit.after : edit.before);
            source->applied = forward;
            ++source->serial;
        }
    };
    MmsResult Prepare(bool forward, std::unique_ptr<PreparedHistoryChange>& out) noexcept override {
        out.reset();
        if (applied == forward || !Current() || !Ready(app, true)) return MMS_E_STALE;
        try {
            out = std::make_unique<Candidate>(this->shared_from_this(), forward);
            return MMS_OK;
        } catch (...) { return MMS_E_MEMORY; }
    }
    uint64_t RetainedBytes() const noexcept override {
        uint64_t total = sizeof(*this);
        for (const auto& e : edits) total += (e.before.size() + e.after.size()) * sizeof(wchar_t);
        return total;
    }
    bool RequiresPhysicsReset() const noexcept override { return false; }
    HistoryEffects Effects() const noexcept override { return HistoryEffects::All; }
};

MmsResult PlanPathBlock(MMDApp& app, SharedHistory& history,
        const std::shared_ptr<LegacySceneMemoryView>& view,
        const LegacySceneMemoryEdits::Block& block, std::shared_ptr<HistoryChange>& out, bool ordinary = false) {
    if (block.allocationIndex || !block.changedPointers.empty()) return MMS_E_UNSUPPORTED;
    if (block.sourceIdentity != reinterpret_cast<uintptr_t>(&app.state) || !block.storageType ||
        *block.storageType != typeid(MMDAppState) || block.snapshotCount != 1 ||
        block.elementBytes != sizeof(MMDAppState) || block.sourceCapacityBytes != sizeof(MMDAppState) ||
        block.before.size() != sizeof(MMDAppState) || block.after.size() != sizeof(MMDAppState))
        return MMS_E_STALE;
    const auto layout = view->Layout();
    const auto specs = PathFieldSpecs(layout);
    uint32_t mask = 0;
    for (const auto& span : block.changed) {
        const size_t spanEnd = span.offset + span.bytes;
        for (unsigned i = 0; i < specs.size(); ++i) {
            const size_t fieldEnd = specs[i].offset + specs[i].capacity * sizeof(wchar_t);
            if (span.offset < fieldEnd && spanEnd > specs[i].offset) mask |= 1u << i;
        }
    }
    if (!mask) return MMS_OK;
    std::vector<LegacyPathEdit> edits;
    for (unsigned i = 0; i < specs.size(); ++i) {
        if (!(mask & (1u << i))) continue;
        std::wstring before, after;
        if (!LoadWideStringBounded(block.before, specs[i].offset, specs[i].capacity, before)) return MMS_E_STALE;
        if (!LoadWideStringBounded(block.after, specs[i].offset, specs[i].capacity, after)) return MMS_E_ARGUMENT;
        if (ReadAppPath(app, i) != before) return MMS_E_STALE;
        if (before != after) edits.push_back({i, std::move(before), std::move(after)});
    }
    if (edits.empty()) return MMS_OK;
    out = std::make_shared<LegacyPathBlockChange>(app, history, std::move(edits), ordinary);
    return MMS_OK;
}

// ---------------------------------------------------------------------------
// Round 16M: 27 MMDMainData window/display/timing/media-size runtime fields
// ---------------------------------------------------------------------------
struct WindowUiStateScalars {
    std::array<uint8_t, 12> flags{};
    std::array<float, 5> floats{};
    std::array<int32_t, 8> ints{};
    RECT clientRect{};
    RECT windowRectNormal{};
};

std::array<std::pair<size_t, size_t>, 27> WindowUiStateFieldRanges(LegacyMmdLayout layout) noexcept {
    return {{
        {layout.Offset(0x9FCC0), 1},
        {layout.Offset(0xA121C), 1},
        {layout.Offset(0xA1228), 1},
        {layout.Offset(0xA1229), 1},
        {layout.Offset(0xA122A), 1},
        {layout.Offset(0xA132B), 1},
        {layout.Offset(0xA132C), 1},
        {layout.Offset(0xA137E), 1},
        {layout.Offset(0xA144C), 1},
        {layout.Offset(0xA1678), 1},
        {layout.Offset(0xA1E0C), 1},
        {layout.Offset(0x9FA73), 1},
        {layout.Offset(0x9F540), sizeof(float)},
        {layout.Offset(0x9F544), sizeof(float)},
        {layout.Offset(0x9FCD8), sizeof(float)},
        {layout.Offset(0xA16D0), sizeof(float)},
        {layout.Offset(0xA1BC0), sizeof(float)},
        {layout.Offset(0x9FC9C), sizeof(int32_t)},
        {layout.Offset(0x9FCEC), sizeof(int32_t)},
        {layout.Offset(0xA1220), sizeof(int32_t)},
        {layout.Offset(0xA1224), sizeof(int32_t)},
        {layout.Offset(offsetof(MMDAppState, aviFrameWidth)), sizeof(int32_t)},
        {layout.Offset(offsetof(MMDAppState, aviFrameHeight)), sizeof(int32_t)},
        {layout.Offset(offsetof(MMDAppState, pictureWidth)), sizeof(int32_t)},
        {layout.Offset(offsetof(MMDAppState, pictureHeight)), sizeof(int32_t)},
        {layout.Offset(0xA1DEC), sizeof(RECT)},
        {layout.Offset(0xA1DFC), sizeof(RECT)},
    }};
}

bool WindowUiStateByte(size_t byte, LegacyMmdLayout layout) noexcept {
    for (const auto& [offset, size] : WindowUiStateFieldRanges(layout))
        if (byte >= offset && byte < offset + size) return true;
    return false;
}

WindowUiStateScalars ReadWindowUiStateScalars(const MMDApp& app) noexcept {
    WindowUiStateScalars w{};
    w.flags[0] = app.state.physicsEditorJointPage ? 1u : 0u;
    w.flags[1] = app.state.fullscreenFlagsSaved ? 1u : 0u;
    w.flags[2] = app.state.recordFullscreenActive ? 1u : 0u;
    w.flags[3] = app.state.stereoActivated ? 1u : 0u;
    w.flags[4] = app.state.a02B6 ? 1u : 0u;
    w.flags[5] = app.state.timelineAdvanceRequested ? 1u : 0u;
    w.flags[6] = app.state.depthDeviceEnabled ? 1u : 0u;
    w.flags[7] = app.state.openniVersion;
    w.flags[8] = app.state.cameraAttachmentTransformSuppressed ? 1u : 0u;
    w.flags[9] = app.state.physicsBodiesMoved ? 1u : 0u;
    w.flags[10] = app.state.separateWindowMaximized ? 1u : 0u;
    w.flags[11] = app.state.blinkPhase;
    w.floats[0] = app.state.playbackCursorSeconds;
    w.floats[1] = app.state.keyRepeatTimer;
    w.floats[2] = app.state.gravityNoiseTimer;
    w.floats[3] = app.state.deltaTime;
    w.floats[4] = app.state.milliToSec;
    w.ints[0] = app.state.recordedFrameCount;
    w.ints[1] = app.state.recordSavedFrame;
    w.ints[2] = app.state.recRTW;
    w.ints[3] = app.state.recRTH;
    w.ints[4] = app.state.aviFrameWidth;
    w.ints[5] = app.state.aviFrameHeight;
    w.ints[6] = app.state.pictureWidth;
    w.ints[7] = app.state.pictureHeight;
    w.clientRect = {app.state.hideRight, app.state.hideTop, app.state.hideLeft, app.state.hideBottom};
    w.windowRectNormal = {app.state.separateWindowX, app.state.separateWindowY,
                          app.state.separateWindowWidth, app.state.separateWindowHeight};
    return w;
}

WindowUiStateScalars LoadWindowUiStateScalars(const std::vector<unsigned char>& bytes, LegacyMmdLayout layout) noexcept {
    WindowUiStateScalars w{};
    const auto fields = WindowUiStateFieldRanges(layout);
    for (unsigned i = 0; i < 12; ++i) w.flags[i] = Load<uint8_t>(bytes, fields[i].first);
    for (unsigned i = 0; i < 5; ++i) w.floats[i] = Load<float>(bytes, fields[12 + i].first);
    for (unsigned i = 0; i < 8; ++i) w.ints[i] = Load<int32_t>(bytes, fields[17 + i].first);
    w.clientRect = Load<RECT>(bytes, fields[25].first);
    w.windowRectNormal = Load<RECT>(bytes, fields[26].first);
    return w;
}

bool SameWindowUiStateMasked(const WindowUiStateScalars& a, const WindowUiStateScalars& b, uint32_t mask) noexcept {
    for (unsigned i = 0; i < 12; ++i)
        if ((mask & (1u << i)) && a.flags[i] != b.flags[i]) return false;
    for (unsigned i = 0; i < 5; ++i)
        if ((mask & (1u << (12 + i))) && std::memcmp(&a.floats[i], &b.floats[i], sizeof(float)) != 0) return false;
    for (unsigned i = 0; i < 8; ++i)
        if ((mask & (1u << (17 + i))) && a.ints[i] != b.ints[i]) return false;
    if ((mask & (1u << 25)) && std::memcmp(&a.clientRect, &b.clientRect, sizeof(RECT)) != 0) return false;
    if ((mask & (1u << 26)) && std::memcmp(&a.windowRectNormal, &b.windowRectNormal, sizeof(RECT)) != 0) return false;
    return true;
}

bool ValidWindowUiStateScalars(const WindowUiStateScalars& w, uint32_t mask) noexcept {
    for (unsigned i = 0; i < 12; ++i) {
        if (i == 7 || i == 11) continue; // openni_version_code & blink_interval_guard are full uint8_t
        if ((mask & (1u << i)) && w.flags[i] > 1) return false;
    }
    if ((mask & (1u << 12)) && (!std::isfinite(w.floats[0]) || w.floats[0] < 0.f)) return false;
    if ((mask & (1u << 13)) && (!std::isfinite(w.floats[1]) || w.floats[1] < 0.f)) return false;
    if ((mask & (1u << 14)) && (!std::isfinite(w.floats[2]) || w.floats[2] < 0.f)) return false;
    if ((mask & (1u << 15)) && (!std::isfinite(w.floats[3]) || w.floats[3] < 0.f || w.floats[3] > 10.f)) return false;
    if ((mask & (1u << 16)) && (!std::isfinite(w.floats[4]) || w.floats[4] <= 0.f || w.floats[4] > 1.f)) return false;
    if ((mask & (1u << 17)) && w.ints[0] < 0) return false;
    if ((mask & (1u << 18)) && w.ints[1] < 0) return false;
    for (unsigned i = 2; i < 8; ++i)
        if ((mask & (1u << (17 + i))) && (w.ints[i] < 0 || w.ints[i] > 16384)) return false;
    return true;
}

void WriteWindowUiStateScalars(MMDApp& app, const WindowUiStateScalars& w, uint32_t mask) noexcept {
    if (mask & (1u << 0)) app.state.physicsEditorJointPage = w.flags[0];
    if (mask & (1u << 1)) app.state.fullscreenFlagsSaved = w.flags[1];
    if (mask & (1u << 2)) app.state.recordFullscreenActive = w.flags[2];
    if (mask & (1u << 3)) app.state.stereoActivated = w.flags[3];
    if (mask & (1u << 4)) app.state.a02B6 = w.flags[4];
    if (mask & (1u << 5)) app.state.timelineAdvanceRequested = w.flags[5];
    if (mask & (1u << 6)) app.state.depthDeviceEnabled = w.flags[6];
    if (mask & (1u << 7)) app.state.openniVersion = w.flags[7];
    if (mask & (1u << 8)) app.state.cameraAttachmentTransformSuppressed = w.flags[8];
    if (mask & (1u << 9)) app.state.physicsBodiesMoved = w.flags[9];
    if (mask & (1u << 10)) app.state.separateWindowMaximized = w.flags[10];
    if (mask & (1u << 11)) app.state.blinkPhase = w.flags[11];
    if (mask & (1u << 12)) app.state.playbackCursorSeconds = w.floats[0];
    if (mask & (1u << 13)) app.state.keyRepeatTimer = w.floats[1];
    if (mask & (1u << 14)) app.state.gravityNoiseTimer = w.floats[2];
    if (mask & (1u << 15)) app.state.deltaTime = w.floats[3];
    if (mask & (1u << 16)) app.state.milliToSec = w.floats[4];
    if (mask & (1u << 17)) app.state.recordedFrameCount = w.ints[0];
    if (mask & (1u << 18)) app.state.recordSavedFrame = w.ints[1];
    if (mask & (1u << 19)) app.state.recRTW = w.ints[2];
    if (mask & (1u << 20)) app.state.recRTH = w.ints[3];
    if (mask & (1u << 21)) app.state.aviFrameWidth = w.ints[4];
    if (mask & (1u << 22)) app.state.aviFrameHeight = w.ints[5];
    if (mask & (1u << 23)) app.state.pictureWidth = w.ints[6];
    if (mask & (1u << 24)) app.state.pictureHeight = w.ints[7];
    if (mask & (1u << 25)) {
        app.state.hideRight = w.clientRect.left;
        app.state.hideTop = w.clientRect.top;
        app.state.hideLeft = w.clientRect.right;
        app.state.hideBottom = w.clientRect.bottom;
    }
    if (mask & (1u << 26)) {
        app.state.separateWindowX = w.windowRectNormal.left;
        app.state.separateWindowY = w.windowRectNormal.top;
        app.state.separateWindowWidth = w.windowRectNormal.right;
        app.state.separateWindowHeight = w.windowRectNormal.bottom;
    }
}

struct LegacyWindowUiStateChange final : HistoryChange, std::enable_shared_from_this<LegacyWindowUiStateChange> {
    MMDApp& app;
    SharedHistory& history;
    const DWORD thread = GetCurrentThreadId();
    const uint64_t scene;
    const WindowUiStateScalars before, after;
    const uint32_t mask;
    const bool ordinary;
    uint64_t serial = 1;
    bool applied = false;

    LegacyWindowUiStateChange(MMDApp& a, SharedHistory& h, WindowUiStateScalars b, WindowUiStateScalars n, uint32_t m, bool normal)
        : app(a), history(h), scene(a.SceneGeneration()), before(b), after(n), mask(m), ordinary(normal) {}

    bool Structure() const noexcept {
        return thread == GetCurrentThreadId() &&
            (ordinary ? NativeHistory(&app) : BoundNativePoseHistory(&app)) == &history &&
            app.SceneGeneration() == scene;
    }
    bool Current() const noexcept {
        return Structure() && SameWindowUiStateMasked(ReadWindowUiStateScalars(app), applied ? after : before, mask);
    }
    struct Candidate final : PreparedHistoryChange {
        std::shared_ptr<LegacyWindowUiStateChange> source;
        const bool forward;
        const uint64_t serial;
        bool consumed = false;
        Candidate(std::shared_ptr<LegacyWindowUiStateChange> s, bool f)
            : source(std::move(s)), forward(f), serial(source->serial) {}
        bool IsCurrent() const noexcept override {
            return !consumed && source->serial == serial && source->applied != forward &&
                source->Current() && Ready(source->app, true);
        }
        void Publish() noexcept override {
            if (!IsCurrent()) std::terminate();
            consumed = true;
            WriteWindowUiStateScalars(source->app, forward ? source->after : source->before, source->mask);
            source->applied = forward;
            ++source->serial;
        }
    };
    MmsResult Prepare(bool forward, std::unique_ptr<PreparedHistoryChange>& out) noexcept override {
        out.reset();
        if (applied == forward || !Current() || !Ready(app, true)) return MMS_E_STALE;
        try {
            out = std::make_unique<Candidate>(this->shared_from_this(), forward);
            return MMS_OK;
        } catch (...) { return MMS_E_MEMORY; }
    }
    uint64_t RetainedBytes() const noexcept override { return sizeof(*this); }
    bool RequiresPhysicsReset() const noexcept override { return false; }
    HistoryEffects Effects() const noexcept override { return HistoryEffects::All; }
};

MmsResult PlanWindowUiStateBlock(MMDApp& app, SharedHistory& history,
        const std::shared_ptr<LegacySceneMemoryView>& view,
        const LegacySceneMemoryEdits::Block& block, std::shared_ptr<HistoryChange>& out, bool ordinary = false) {
    if (block.allocationIndex || !block.changedPointers.empty()) return MMS_E_UNSUPPORTED;
    if (block.sourceIdentity != reinterpret_cast<uintptr_t>(&app.state) || !block.storageType ||
        *block.storageType != typeid(MMDAppState) || block.snapshotCount != 1 ||
        block.elementBytes != sizeof(MMDAppState) || block.sourceCapacityBytes != sizeof(MMDAppState) ||
        block.before.size() != sizeof(MMDAppState) || block.after.size() != sizeof(MMDAppState))
        return MMS_E_STALE;
    const auto layout = view->Layout();
    const auto fields = WindowUiStateFieldRanges(layout);
    uint32_t mask = 0;
    for (const auto& span : block.changed) {
        for (size_t byte = span.offset; byte < span.offset + span.bytes; ++byte) {
            for (unsigned i = 0; i < fields.size(); ++i) {
                if (byte >= fields[i].first && byte < fields[i].first + fields[i].second) {
                    mask |= 1u << i;
                    break;
                }
            }
        }
    }
    if (!mask) return MMS_OK;
    const auto before = LoadWindowUiStateScalars(block.before, layout);
    const auto after = LoadWindowUiStateScalars(block.after, layout);
    if (!SameWindowUiStateMasked(ReadWindowUiStateScalars(app), before, mask)) return MMS_E_STALE;
    if (SameWindowUiStateMasked(before, after, mask)) return MMS_OK;
    if (!ValidWindowUiStateScalars(after, mask)) return MMS_E_ARGUMENT;
    out = std::make_shared<LegacyWindowUiStateChange>(app, history, before, after, mask, ordinary);
    return MMS_OK;
}

// ---------------------------------------------------------------------------
// Round 16N: MMDMaterialData (mdl::ModelMaterialRecord) controlled write-back
// ---------------------------------------------------------------------------
bool MaterialEditableByte(size_t byte) noexcept {
    using M = mdl::ModelMaterialRecord;
    auto in = [byte](size_t off, size_t sz) noexcept { return byte >= off && byte < off + sz; };
    return in(0, 68) ||                                                     // D3DMATERIAL9 material
           in(offsetof(M, texturePath), sizeof(M::texturePath)) ||          // texture_path[280]
           in(offsetof(M, spherePath), sizeof(M::spherePath)) ||            // sphere_path[280]
           in(offsetof(M, toonReference), sizeof(M::toonReference)) ||      // toon_index
           in(offsetof(M, doubleSided), sizeof(M::doubleSided)) ||          // edge_enabled
           in(offsetof(M, edgeColor), sizeof(M::edgeColor)) ||              // edge_color[4]
           in(offsetof(M, edgeSize), sizeof(M::edgeSize)) ||                // edge_size
           in(offsetof(M, toonPath), 256 * sizeof(wchar_t)) ||              // toon_path[256]
           in(offsetof(M, flags), sizeof(M::flags)) ||                      // material_flag
           in(offsetof(M, sphereMode), sizeof(M::sphereMode));              // sphere_mode
}

bool ValidMaterialRecord(const mdl::ModelMaterialRecord& m) noexcept {
    auto finiteArr = [](const float* p, size_t n) noexcept {
        for (size_t i = 0; i < n; ++i) if (!std::isfinite(p[i])) return false;
        return true;
    };
    if (!finiteArr(m.diffuse, 4) || !finiteArr(m.diffuseMirror, 4) ||
        !finiteArr(m.specular, 3) || !finiteArr(m.ambient, 3) ||
        !std::isfinite(m.specularPower) || m.specularPower < 0.0f)
        return false;
    if (!finiteArr(m.edgeColor, 4) || !std::isfinite(m.edgeSize) || m.edgeSize < 0.0f || m.edgeSize > 100.0f)
        return false;
    if (m.doubleSided > 1 || m.sphereMode > 3 || (m.flags & ~0x1Fu)) return false;
    if (wcsnlen_s(m.texturePath, 280) >= 280) return false;
    if (wcsnlen_s(m.spherePath, 280) >= 280) return false;
    if (wcsnlen_s(m.toonPath, 256) >= 256) return false;
    return true;
}

void CopyEditableMaterialFields(mdl::ModelMaterialRecord& dst, const mdl::ModelMaterialRecord& src) noexcept {
    std::memcpy(&dst, &src, 68);
    std::memcpy(dst.texturePath, src.texturePath, sizeof(dst.texturePath));
    std::memcpy(dst.spherePath, src.spherePath, sizeof(dst.spherePath));
    dst.toonReference = src.toonReference;
    dst.doubleSided = src.doubleSided;
    std::memcpy(dst.edgeColor, src.edgeColor, sizeof(dst.edgeColor));
    dst.edgeSize = src.edgeSize;
    std::memcpy(dst.toonPath, src.toonPath, 256 * sizeof(wchar_t));
    dst.flags = src.flags;
    dst.sphereMode = src.sphereMode;
}

bool SameEditableMaterialFields(const mdl::ModelMaterialRecord& a, const mdl::ModelMaterialRecord& b) noexcept {
    return std::memcmp(&a, &b, 68) == 0 &&
           std::memcmp(a.texturePath, b.texturePath, sizeof(a.texturePath)) == 0 &&
           std::memcmp(a.spherePath, b.spherePath, sizeof(a.spherePath)) == 0 &&
           a.toonReference == b.toonReference &&
           a.doubleSided == b.doubleSided &&
           std::memcmp(a.edgeColor, b.edgeColor, sizeof(a.edgeColor)) == 0 &&
           std::memcmp(&a.edgeSize, &b.edgeSize, sizeof(a.edgeSize)) == 0 &&
           std::memcmp(a.toonPath, b.toonPath, 256 * sizeof(wchar_t)) == 0 &&
           a.flags == b.flags &&
           a.sphereMode == b.sphereMode;
}

struct LegacyMaterialEdit {
    uint32_t index = 0;
    mdl::ModelMaterialRecord before{};
    mdl::ModelMaterialRecord after{};
};

struct LegacyMaterialRecordChange final : HistoryChange, std::enable_shared_from_this<LegacyMaterialRecordChange> {
    MMDApp& app;
    SharedHistory& history;
    const DWORD thread = GetCurrentThreadId();
    const uint64_t scene;
    const int modelSlot;
    const mdl::ModelRecord* const rawModel;
    const void* const rawMaterials;
    const uint32_t materialCount;
    const std::vector<LegacyMaterialEdit> edits;
    const bool ordinary;
    uint64_t serial = 1;
    bool applied = false;

    LegacyMaterialRecordChange(MMDApp& a, SharedHistory& h, int slot, const mdl::ModelRecord* m,
                               std::vector<LegacyMaterialEdit> e, bool normal)
        : app(a), history(h), scene(a.SceneGeneration()), modelSlot(slot), rawModel(m),
          rawMaterials(m->materials), materialCount(m->materialCount), edits(std::move(e)), ordinary(normal) {}

    bool Structure() const noexcept {
        auto* slotPtr = (modelSlot >= 0 && modelSlot < static_cast<int>(kModelSlotCount)) ? app.ModelSlot(modelSlot) : nullptr;
        const auto* live = slotPtr ? mdl::Mdl(slotPtr) : nullptr;
        return thread == GetCurrentThreadId() &&
            (ordinary ? NativeHistory(&app) : BoundNativePoseHistory(&app)) == &history &&
            app.SceneGeneration() == scene && live == rawModel &&
            live->materials == rawMaterials && live->materialCount == materialCount;
    }
    bool Current() const noexcept {
        if (!Structure()) return false;
        const auto* mats = static_cast<const mdl::ModelMaterialRecord*>(mdl::Mdl(app.ModelSlot(modelSlot))->materials);
        for (const auto& e : edits)
            if (!SameEditableMaterialFields(mats[e.index], applied ? e.after : e.before)) return false;
        return true;
    }
    struct Candidate final : PreparedHistoryChange {
        std::shared_ptr<LegacyMaterialRecordChange> source;
        const bool forward;
        const uint64_t serial;
        bool consumed = false;
        Candidate(std::shared_ptr<LegacyMaterialRecordChange> s, bool f)
            : source(std::move(s)), forward(f), serial(source->serial) {}
        bool IsCurrent() const noexcept override {
            return !consumed && source->serial == serial && source->applied != forward &&
                source->Current() && Ready(source->app, true);
        }
        void Publish() noexcept override {
            if (!IsCurrent()) std::terminate();
            consumed = true;
            auto* mats = static_cast<mdl::ModelMaterialRecord*>(mdl::Mdl(source->app.ModelSlot(source->modelSlot))->materials);
            for (const auto& e : source->edits)
                CopyEditableMaterialFields(mats[e.index], forward ? e.after : e.before);
            source->applied = forward;
            ++source->serial;
        }
    };
    MmsResult Prepare(bool forward, std::unique_ptr<PreparedHistoryChange>& out) noexcept override {
        out.reset();
        if (applied == forward || !Current() || !Ready(app, true)) return MMS_E_STALE;
        try {
            out = std::make_unique<Candidate>(this->shared_from_this(), forward);
            return MMS_OK;
        } catch (...) { return MMS_E_MEMORY; }
    }
    uint64_t RetainedBytes() const noexcept override {
        return sizeof(*this) + edits.size() * sizeof(LegacyMaterialEdit);
    }
    bool RequiresPhysicsReset() const noexcept override { return false; }
    HistoryEffects Effects() const noexcept override { return HistoryEffects::All; }
};

MmsResult PlanOrdinaryMaterialRecords(MMDApp& app, SharedHistory& history,
        const LegacySceneMemoryEdits::Block& block, std::shared_ptr<HistoryChange>& out, bool ordinary = true) {
    if (!block.changedPointers.empty()) return MMS_E_UNSUPPORTED;
    int modelSlot = -1;
    const mdl::ModelRecord* live = nullptr;
    for (unsigned i = 0; i < kModelSlotCount; ++i) {
        if (auto* p = app.ModelSlot(static_cast<int>(i))) {
            const auto* m = mdl::Mdl(p);
            if (m && m->materials && reinterpret_cast<uintptr_t>(m->materials) == block.sourceIdentity) {
                modelSlot = static_cast<int>(i);
                live = m;
                break;
            }
        }
    }
    if (modelSlot < 0 || !live) return MMS_E_STALE;
    using M = mdl::ModelMaterialRecord;
    const size_t count = live->materialCount;
    if (!count || block.elementBytes != sizeof(M) || block.snapshotCount != count ||
        block.before.size() != count * sizeof(M) || block.after.size() != count * sizeof(M))
        return MMS_E_STALE;
    std::vector<uint8_t> touched(count, 0);
    for (const auto& span : block.changed) {
        for (size_t byte = span.offset; byte < span.offset + span.bytes; ++byte) {
            const size_t idx = byte / sizeof(M);
            const size_t field = byte % sizeof(M);
            if (idx >= count) return MMS_E_STALE;
            if (!MaterialEditableByte(field)) return MMS_E_UNSUPPORTED;
            touched[idx] = 1;
        }
    }
    const auto* liveMats = static_cast<const M*>(live->materials);
    const auto* beforeMats = reinterpret_cast<const M*>(block.before.data());
    const auto* afterMats = reinterpret_cast<const M*>(block.after.data());
    std::vector<LegacyMaterialEdit> edits;
    for (size_t i = 0; i < count; ++i) {
        if (!touched[i]) continue;
        if (!SameEditableMaterialFields(liveMats[i], beforeMats[i])) return MMS_E_STALE;
        if (SameEditableMaterialFields(beforeMats[i], afterMats[i])) continue;
        if (!ValidMaterialRecord(afterMats[i])) return MMS_E_ARGUMENT;
        edits.push_back({static_cast<uint32_t>(i), beforeMats[i], afterMats[i]});
    }
    if (edits.empty()) return MMS_OK;
    out = std::make_shared<LegacyMaterialRecordChange>(app, history, modelSlot, live, std::move(edits), ordinary);
    return MMS_OK;
}

// ---------------------------------------------------------------------------
// Round 16O: MMDRigidBodyData (17 fields) & MMDJointData (12 fields) write-back
// ---------------------------------------------------------------------------
struct RigidEditableValues {
    char name[20]{};
    int32_t boneIndex = -1;
    uint8_t group = 0;
    uint16_t noCollapse = 0;
    uint8_t shape = 0;
    float size[3]{};
    float position[3]{};
    float rotation[3]{};
    float mass = 0.f;
    uint8_t mode = 0;
    uint8_t kinematicFlag = 0;
    uint8_t staticFlag = 0;
    float linearDamping = 0.f;
    float angularDamping = 0.f;
    float restitution = 0.f;
    float friction = 0.f;
    float invTransform[16]{};
};

bool RigidEditableByte(size_t byte) noexcept {
    auto in = [byte](size_t off, size_t sz) noexcept { return byte >= off && byte < off + sz; };
    return in(0x00, 20) ||   // name[20]
           in(0x28, 4) ||    // bone_index
           in(0x2C, 1) ||    // group
           in(0x2E, 2) ||    // collision_mask
           in(0x30, 1) ||    // shape
           in(0x34, 12) ||   // size[3]
           in(0x40, 12) ||   // position[3]
           in(0x4C, 12) ||   // rotation[3]
           in(0x58, 4) ||    // mass
           in(0x5C, 1) ||    // mode
           in(0x5D, 1) ||    // physics_with_bone
           in(0x5E, 1) ||    // no_physics
           in(0x64, 16) ||   // linear_damping, angular_damping, restitution, friction (9.32 layout)
           in(0x80, 64);     // world_matrix_inv
}

RigidEditableValues ReadRigidFromHost(const mdl::RigidRecord& r) noexcept {
    RigidEditableValues v{};
    std::memcpy(v.name, r.name, sizeof(v.name));
    v.boneIndex = r.boneIndex;
    v.group = r.group;
    v.noCollapse = r.noCollapse;
    v.shape = r.shape;
    std::memcpy(v.size, r.size, sizeof(v.size));
    std::memcpy(v.position, r.position, sizeof(v.position));
    std::memcpy(v.rotation, r.rotation, sizeof(v.rotation));
    v.mass = r.mass;
    v.mode = r.mode;
    v.kinematicFlag = r.kinematicFlag;
    v.staticFlag = r.staticFlag;
    v.linearDamping = r.linearDamping;
    v.angularDamping = r.angularDamping;
    v.restitution = r.restitution;
    v.friction = r.friction;
    std::memcpy(v.invTransform, r.invTransform, sizeof(v.invTransform));
    return v;
}

RigidEditableValues ReadRigidFromSnapshot(const unsigned char* bytes) noexcept {
    RigidEditableValues v{};
    std::memcpy(v.name, bytes + 0x00, 20);
    std::memcpy(&v.boneIndex, bytes + 0x28, sizeof(v.boneIndex));
    v.group = bytes[0x2C];
    std::memcpy(&v.noCollapse, bytes + 0x2E, sizeof(v.noCollapse));
    v.shape = bytes[0x30];
    std::memcpy(v.size, bytes + 0x34, sizeof(v.size));
    std::memcpy(v.position, bytes + 0x40, sizeof(v.position));
    std::memcpy(v.rotation, bytes + 0x4C, sizeof(v.rotation));
    std::memcpy(&v.mass, bytes + 0x58, sizeof(v.mass));
    v.mode = bytes[0x5C];
    v.kinematicFlag = bytes[0x5D];
    v.staticFlag = bytes[0x5E];
    std::memcpy(&v.linearDamping, bytes + 0x64, sizeof(float));
    std::memcpy(&v.angularDamping, bytes + 0x68, sizeof(float));
    std::memcpy(&v.restitution, bytes + 0x6C, sizeof(float));
    std::memcpy(&v.friction, bytes + 0x70, sizeof(float));
    std::memcpy(v.invTransform, bytes + 0x80, sizeof(v.invTransform));
    return v;
}

void WriteRigidToHost(mdl::RigidRecord& r, const RigidEditableValues& v) noexcept {
    std::memcpy(r.name, v.name, sizeof(v.name));
    r.boneIndex = v.boneIndex;
    r.group = v.group;
    r.noCollapse = v.noCollapse;
    r.shape = v.shape;
    std::memcpy(r.size, v.size, sizeof(v.size));
    std::memcpy(r.position, v.position, sizeof(v.position));
    std::memcpy(r.rotation, v.rotation, sizeof(v.rotation));
    r.mass = v.mass;
    r.mode = v.mode;
    r.kinematicFlag = v.kinematicFlag;
    r.staticFlag = v.staticFlag;
    r.linearDamping = v.linearDamping;
    r.angularDamping = v.angularDamping;
    r.restitution = v.restitution;
    r.friction = v.friction;
    std::memcpy(r.invTransform, v.invTransform, sizeof(v.invTransform));
}

bool SameRigidValues(const RigidEditableValues& a, const RigidEditableValues& b) noexcept {
    return std::memcmp(a.name, b.name, sizeof(a.name)) == 0 &&
           a.boneIndex == b.boneIndex &&
           a.group == b.group &&
           a.noCollapse == b.noCollapse &&
           a.shape == b.shape &&
           std::memcmp(a.size, b.size, sizeof(a.size)) == 0 &&
           std::memcmp(a.position, b.position, sizeof(a.position)) == 0 &&
           std::memcmp(a.rotation, b.rotation, sizeof(a.rotation)) == 0 &&
           std::memcmp(&a.mass, &b.mass, sizeof(a.mass)) == 0 &&
           a.mode == b.mode &&
           a.kinematicFlag == b.kinematicFlag &&
           a.staticFlag == b.staticFlag &&
           std::memcmp(&a.linearDamping, &b.linearDamping, sizeof(a.linearDamping)) == 0 &&
           std::memcmp(&a.angularDamping, &b.angularDamping, sizeof(a.angularDamping)) == 0 &&
           std::memcmp(&a.restitution, &b.restitution, sizeof(a.restitution)) == 0 &&
           std::memcmp(&a.friction, &b.friction, sizeof(a.friction)) == 0 &&
           std::memcmp(a.invTransform, b.invTransform, sizeof(a.invTransform)) == 0;
}

bool ValidRigidValues(const RigidEditableValues& v, uint32_t boneCount) noexcept {
    auto finiteArr = [](const float* p, size_t n) noexcept {
        for (size_t i = 0; i < n; ++i) if (!std::isfinite(p[i])) return false;
        return true;
    };
    if (v.boneIndex < -1 || (v.boneIndex >= 0 && static_cast<uint32_t>(v.boneIndex) >= boneCount)) return false;
    if (v.group > 15 || v.shape > 2 || v.mode > 2 || v.kinematicFlag > 1 || v.staticFlag > 1) return false;
    if (!finiteArr(v.size, 3) || v.size[0] < 0.f || v.size[1] < 0.f || v.size[2] < 0.f) return false;
    if (!finiteArr(v.position, 3) || !finiteArr(v.rotation, 3) || !finiteArr(v.invTransform, 16)) return false;
    if (!std::isfinite(v.mass) || v.mass < 0.f) return false;
    if (!std::isfinite(v.linearDamping) || v.linearDamping < 0.f ||
        !std::isfinite(v.angularDamping) || v.angularDamping < 0.f ||
        !std::isfinite(v.restitution) || v.restitution < 0.f ||
        !std::isfinite(v.friction) || v.friction < 0.f)
        return false;
    return true;
}

struct LegacyRigidEdit {
    uint32_t index = 0;
    RigidEditableValues before{};
    RigidEditableValues after{};
};

struct LegacyRigidRecordChange final : HistoryChange, std::enable_shared_from_this<LegacyRigidRecordChange> {
    MMDApp& app;
    SharedHistory& history;
    const DWORD thread = GetCurrentThreadId();
    const uint64_t scene;
    const int modelSlot;
    const mdl::ModelRecord* const rawModel;
    const mdl::RigidRecord* const rawRigids;
    const uint32_t rigidCount;
    const uint32_t boneCount;
    const std::vector<LegacyRigidEdit> edits;
    const bool ordinary;
    uint64_t serial = 1;
    bool applied = false;

    LegacyRigidRecordChange(MMDApp& a, SharedHistory& h, int slot, const mdl::ModelRecord* m,
                            std::vector<LegacyRigidEdit> e, bool normal)
        : app(a), history(h), scene(a.SceneGeneration()), modelSlot(slot), rawModel(m),
          rawRigids(m->rigidTable), rigidCount(m->rigidCount), boneCount(m->boneCount),
          edits(std::move(e)), ordinary(normal) {}

    bool Structure() const noexcept {
        auto* slotPtr = (modelSlot >= 0 && modelSlot < static_cast<int>(kModelSlotCount)) ? app.ModelSlot(modelSlot) : nullptr;
        const auto* live = slotPtr ? mdl::Mdl(slotPtr) : nullptr;
        return thread == GetCurrentThreadId() &&
            (ordinary ? NativeHistory(&app) : BoundNativePoseHistory(&app)) == &history &&
            app.SceneGeneration() == scene && live == rawModel &&
            live->rigidTable == rawRigids && live->rigidCount == rigidCount && live->boneCount == boneCount;
    }
    bool Current() const noexcept {
        if (!Structure()) return false;
        const auto* rigids = mdl::Mdl(app.ModelSlot(modelSlot))->rigidTable;
        for (const auto& e : edits)
            if (!SameRigidValues(ReadRigidFromHost(rigids[e.index]), applied ? e.after : e.before)) return false;
        return true;
    }
    struct Candidate final : PreparedHistoryChange {
        std::shared_ptr<LegacyRigidRecordChange> source;
        const bool forward;
        const uint64_t serial;
        bool consumed = false;
        Candidate(std::shared_ptr<LegacyRigidRecordChange> s, bool f)
            : source(std::move(s)), forward(f), serial(source->serial) {}
        bool IsCurrent() const noexcept override {
            return !consumed && source->serial == serial && source->applied != forward &&
                source->Current() && Ready(source->app, true);
        }
        void Publish() noexcept override {
            if (!IsCurrent()) std::terminate();
            consumed = true;
            auto* rigids = mdl::Mdl(source->app.ModelSlot(source->modelSlot))->rigidTable;
            for (const auto& e : source->edits)
                WriteRigidToHost(rigids[e.index], forward ? e.after : e.before);
            source->applied = forward;
            ++source->serial;
        }
    };
    MmsResult Prepare(bool forward, std::unique_ptr<PreparedHistoryChange>& out) noexcept override {
        out.reset();
        if (applied == forward || !Current() || !Ready(app, true)) return MMS_E_STALE;
        try {
            out = std::make_unique<Candidate>(this->shared_from_this(), forward);
            return MMS_OK;
        } catch (...) { return MMS_E_MEMORY; }
    }
    uint64_t RetainedBytes() const noexcept override {
        return sizeof(*this) + edits.size() * sizeof(LegacyRigidEdit);
    }
    HistoryEffects Effects() const noexcept override { return HistoryEffects::All; }
};

MmsResult PlanOrdinaryRigidRecords(MMDApp& app, SharedHistory& history,
        const LegacySceneMemoryEdits::Block& block, std::shared_ptr<HistoryChange>& out, bool ordinary = true) {
    if (!block.changedPointers.empty()) return MMS_E_UNSUPPORTED;
    int modelSlot = -1;
    const mdl::ModelRecord* live = nullptr;
    for (unsigned i = 0; i < kModelSlotCount; ++i) {
        if (auto* p = app.ModelSlot(static_cast<int>(i))) {
            const auto* m = mdl::Mdl(p);
            if (m && m->rigidTable && reinterpret_cast<uintptr_t>(m->rigidTable) == block.sourceIdentity) {
                modelSlot = static_cast<int>(i);
                live = m;
                break;
            }
        }
    }
    if (modelSlot < 0 || !live) return MMS_E_STALE;
    using R = mdl::RigidRecord;
    const size_t count = live->rigidCount;
    if (!count || block.elementBytes != sizeof(R) || block.snapshotCount != count ||
        block.before.size() != count * sizeof(R) || block.after.size() != count * sizeof(R))
        return MMS_E_STALE;
    std::vector<uint8_t> touched(count, 0);
    for (const auto& span : block.changed) {
        for (size_t byte = span.offset; byte < span.offset + span.bytes; ++byte) {
            const size_t idx = byte / sizeof(R);
            const size_t field = byte % sizeof(R);
            if (idx >= count) return MMS_E_STALE;
            if (!RigidEditableByte(field)) return MMS_E_UNSUPPORTED;
            touched[idx] = 1;
        }
    }
    std::vector<LegacyRigidEdit> edits;
    for (size_t i = 0; i < count; ++i) {
        if (!touched[i]) continue;
        const auto before = ReadRigidFromSnapshot(block.before.data() + i * sizeof(R));
        const auto after = ReadRigidFromSnapshot(block.after.data() + i * sizeof(R));
        if (!SameRigidValues(ReadRigidFromHost(live->rigidTable[i]), before)) return MMS_E_STALE;
        if (SameRigidValues(before, after)) continue;
        if (!ValidRigidValues(after, live->boneCount)) return MMS_E_ARGUMENT;
        edits.push_back({static_cast<uint32_t>(i), before, after});
    }
    if (edits.empty()) return MMS_OK;
    out = std::make_shared<LegacyRigidRecordChange>(app, history, modelSlot, live, std::move(edits), ordinary);
    return MMS_OK;
}

// --- MMDJointData (mdl::JointRecord, 12 editable fields) ---
bool JointEditableByte(size_t byte) noexcept {
    using J = mdl::JointRecord;
    auto in = [byte](size_t off, size_t sz) noexcept { return byte >= off && byte < off + sz; };
    return in(offsetof(J, name), sizeof(J::name)) ||
           in(offsetof(J, rigidA), sizeof(J::rigidA)) ||
           in(offsetof(J, rigidB), sizeof(J::rigidB)) ||
           in(offsetof(J, position), sizeof(J::position)) ||
           in(offsetof(J, rotation), sizeof(J::rotation)) ||
           in(offsetof(J, limits), sizeof(J::limits)) ||
           in(offsetof(J, springs), sizeof(J::springs)) ||
           in(offsetof(J, radiusBound), sizeof(J::radiusBound));
}

bool ValidJointRecord(const mdl::JointRecord& j, uint32_t rigidCount) noexcept {
    auto finiteArr = [](const float* p, size_t n) noexcept {
        for (size_t i = 0; i < n; ++i) if (!std::isfinite(p[i])) return false;
        return true;
    };
    if (j.rigidA < -1 || (j.rigidA >= 0 && static_cast<uint32_t>(j.rigidA) >= rigidCount)) return false;
    if (j.rigidB < -1 || (j.rigidB >= 0 && static_cast<uint32_t>(j.rigidB) >= rigidCount)) return false;
    if (!finiteArr(j.position, 3) || !finiteArr(j.rotation, 3) ||
        !finiteArr(j.limits, 12) || !finiteArr(j.springs, 6) ||
        !std::isfinite(j.radiusBound) || j.radiusBound < 0.f)
        return false;
    return true;
}

void CopyEditableJointFields(mdl::JointRecord& dst, const mdl::JointRecord& src) noexcept {
    std::memcpy(dst.name, src.name, sizeof(dst.name));
    dst.rigidA = src.rigidA;
    dst.rigidB = src.rigidB;
    std::memcpy(dst.position, src.position, sizeof(dst.position));
    std::memcpy(dst.rotation, src.rotation, sizeof(dst.rotation));
    std::memcpy(dst.limits, src.limits, sizeof(dst.limits));
    std::memcpy(dst.springs, src.springs, sizeof(dst.springs));
    dst.radiusBound = src.radiusBound;
}

bool SameEditableJointFields(const mdl::JointRecord& a, const mdl::JointRecord& b) noexcept {
    return std::memcmp(a.name, b.name, sizeof(a.name)) == 0 &&
           a.rigidA == b.rigidA && a.rigidB == b.rigidB &&
           std::memcmp(a.position, b.position, sizeof(a.position)) == 0 &&
           std::memcmp(a.rotation, b.rotation, sizeof(a.rotation)) == 0 &&
           std::memcmp(a.limits, b.limits, sizeof(a.limits)) == 0 &&
           std::memcmp(a.springs, b.springs, sizeof(a.springs)) == 0 &&
           std::memcmp(&a.radiusBound, &b.radiusBound, sizeof(a.radiusBound)) == 0;
}

struct LegacyJointEdit {
    uint32_t index = 0;
    mdl::JointRecord before{};
    mdl::JointRecord after{};
};

struct LegacyJointRecordChange final : HistoryChange, std::enable_shared_from_this<LegacyJointRecordChange> {
    MMDApp& app;
    SharedHistory& history;
    const DWORD thread = GetCurrentThreadId();
    const uint64_t scene;
    const int modelSlot;
    const mdl::ModelRecord* const rawModel;
    const mdl::JointRecord* const rawJoints;
    const uint32_t jointCount;
    const uint32_t rigidCount;
    const std::vector<LegacyJointEdit> edits;
    const bool ordinary;
    uint64_t serial = 1;
    bool applied = false;

    LegacyJointRecordChange(MMDApp& a, SharedHistory& h, int slot, const mdl::ModelRecord* m,
                            std::vector<LegacyJointEdit> e, bool normal)
        : app(a), history(h), scene(a.SceneGeneration()), modelSlot(slot), rawModel(m),
          rawJoints(m->jointTable), jointCount(m->jointCount), rigidCount(m->rigidCount),
          edits(std::move(e)), ordinary(normal) {}

    bool Structure() const noexcept {
        auto* slotPtr = (modelSlot >= 0 && modelSlot < static_cast<int>(kModelSlotCount)) ? app.ModelSlot(modelSlot) : nullptr;
        const auto* live = slotPtr ? mdl::Mdl(slotPtr) : nullptr;
        return thread == GetCurrentThreadId() &&
            (ordinary ? NativeHistory(&app) : BoundNativePoseHistory(&app)) == &history &&
            app.SceneGeneration() == scene && live == rawModel &&
            live->jointTable == rawJoints && live->jointCount == jointCount && live->rigidCount == rigidCount;
    }
    bool Current() const noexcept {
        if (!Structure()) return false;
        const auto* joints = mdl::Mdl(app.ModelSlot(modelSlot))->jointTable;
        for (const auto& e : edits)
            if (!SameEditableJointFields(joints[e.index], applied ? e.after : e.before)) return false;
        return true;
    }
    struct Candidate final : PreparedHistoryChange {
        std::shared_ptr<LegacyJointRecordChange> source;
        const bool forward;
        const uint64_t serial;
        bool consumed = false;
        Candidate(std::shared_ptr<LegacyJointRecordChange> s, bool f)
            : source(std::move(s)), forward(f), serial(source->serial) {}
        bool IsCurrent() const noexcept override {
            return !consumed && source->serial == serial && source->applied != forward &&
                source->Current() && Ready(source->app, true);
        }
        void Publish() noexcept override {
            if (!IsCurrent()) std::terminate();
            consumed = true;
            auto* joints = mdl::Mdl(source->app.ModelSlot(source->modelSlot))->jointTable;
            for (const auto& e : source->edits)
                CopyEditableJointFields(joints[e.index], forward ? e.after : e.before);
            source->applied = forward;
            ++source->serial;
        }
    };
    MmsResult Prepare(bool forward, std::unique_ptr<PreparedHistoryChange>& out) noexcept override {
        out.reset();
        if (applied == forward || !Current() || !Ready(app, true)) return MMS_E_STALE;
        try {
            out = std::make_unique<Candidate>(this->shared_from_this(), forward);
            return MMS_OK;
        } catch (...) { return MMS_E_MEMORY; }
    }
    uint64_t RetainedBytes() const noexcept override {
        return sizeof(*this) + edits.size() * sizeof(LegacyJointEdit);
    }
    HistoryEffects Effects() const noexcept override { return HistoryEffects::All; }
};

MmsResult PlanOrdinaryJointRecords(MMDApp& app, SharedHistory& history,
        const LegacySceneMemoryEdits::Block& block, std::shared_ptr<HistoryChange>& out, bool ordinary = true) {
    if (!block.changedPointers.empty()) return MMS_E_UNSUPPORTED;
    int modelSlot = -1;
    const mdl::ModelRecord* live = nullptr;
    for (unsigned i = 0; i < kModelSlotCount; ++i) {
        if (auto* p = app.ModelSlot(static_cast<int>(i))) {
            const auto* m = mdl::Mdl(p);
            if (m && m->jointTable && reinterpret_cast<uintptr_t>(m->jointTable) == block.sourceIdentity) {
                modelSlot = static_cast<int>(i);
                live = m;
                break;
            }
        }
    }
    if (modelSlot < 0 || !live) return MMS_E_STALE;
    using J = mdl::JointRecord;
    const size_t count = live->jointCount;
    if (!count || block.elementBytes != sizeof(J) || block.snapshotCount != count ||
        block.before.size() != count * sizeof(J) || block.after.size() != count * sizeof(J))
        return MMS_E_STALE;
    std::vector<uint8_t> touched(count, 0);
    for (const auto& span : block.changed) {
        for (size_t byte = span.offset; byte < span.offset + span.bytes; ++byte) {
            const size_t idx = byte / sizeof(J);
            const size_t field = byte % sizeof(J);
            if (idx >= count) return MMS_E_STALE;
            if (!JointEditableByte(field)) return MMS_E_UNSUPPORTED;
            touched[idx] = 1;
        }
    }
    const auto* beforeJoints = reinterpret_cast<const J*>(block.before.data());
    const auto* afterJoints = reinterpret_cast<const J*>(block.after.data());
    std::vector<LegacyJointEdit> edits;
    for (size_t i = 0; i < count; ++i) {
        if (!touched[i]) continue;
        if (!SameEditableJointFields(live->jointTable[i], beforeJoints[i])) return MMS_E_STALE;
        if (SameEditableJointFields(beforeJoints[i], afterJoints[i])) continue;
        if (!ValidJointRecord(afterJoints[i], live->rigidCount)) return MMS_E_ARGUMENT;
        edits.push_back({static_cast<uint32_t>(i), beforeJoints[i], afterJoints[i]});
    }
    if (edits.empty()) return MMS_OK;
    out = std::make_shared<LegacyJointRecordChange>(app, history, modelSlot, live, std::move(edits), ordinary);
    return MMS_OK;
}

// ---------------------------------------------------------------------------
// Round 16P: 22 MMDMainData array/matrix/struct/x64-mirror fields write-back
// ---------------------------------------------------------------------------
struct RootArrayMirrorValues {
    float toonColor[30]{};
    float cameraBaseMatrix[16]{};
    unsigned char captionFont[60]{};
    unsigned char rowHighlight[200]{};
    uint32_t uiColorTable[36]{};
    D3DMATERIAL9 uiMaterial{};
    char messageText[256]{};
    char ansiFilenameBuffer[256]{};
    D3DMATRIX matLightViewProj{};
    D3DMATRIX matWorldViewProj{};
    D3DMATRIX matRotate{};
    WINDOWPLACEMENT savedPlacement{};
    int32_t marqueeRect[4]{};
    uint8_t opDirty = 0;
    int32_t motionRangeStart = 0;
    int32_t blinkDialogValue = 0;
    int32_t blinkStartFrame = 0;
    int32_t blinkEndFrame = 0;
    float dialogValueCache[7]{};
    int32_t comboIndices[3]{};
    int32_t codecComboSel = 0;
};

std::array<std::pair<size_t, size_t>, 22> RootArrayMirrorRanges(LegacyMmdLayout layout) noexcept {
    return {{
        {layout.Offset(offsetof(MMDAppState, toonEdgeTable)), sizeof(MMDAppState::toonEdgeTable)},
        {layout.Offset(0xA140C), sizeof(MMDAppState::cameraAttachmentBasis)},
        {layout.Offset(offsetof(MMDAppState, logFont)), sizeof(MMDAppState::logFont)},
        {layout.Offset(0xA1500), sizeof(MMDAppState::buf656632)},
        {layout.Offset(0xA15DC), 36 * sizeof(uint32_t)},
        {layout.Offset(0xA1D78), sizeof(D3DMATERIAL9)},
        {layout.Offset(0xA54D9), sizeof(MMDAppState::statusText)},
        {layout.Offset(0xA122B), sizeof(MMDAppState::sjisOut)},
        {layout.Offset(0xA1158), sizeof(D3DMATRIX)},
        {layout.Offset(0xA1198), sizeof(D3DMATRIX)},
        {layout.Offset(0xA1680), sizeof(D3DMATRIX)},
        {layout.Offset(0xA11F0), sizeof(WINDOWPLACEMENT)},
        {layout.Offset(0xA15C8), 4 * sizeof(int32_t)},
        {layout.Offset(0xA166C), 1},
        {layout.Offset(0xA1914), sizeof(int32_t)},
        {layout.Offset(0xA1918), sizeof(int32_t)},
        {layout.Offset(0xA191C), sizeof(int32_t)},
        {layout.Offset(0xA1920), sizeof(int32_t)},
        {layout.Offset(0xA1B60), 7 * sizeof(float)},
        {layout.Offset(0xA1BA8), sizeof(int32_t)},
        {layout.Offset(0xA1BAC), sizeof(int32_t)},
        {layout.Offset(0xA1BB0), sizeof(int32_t)},
    }};
}

size_t CodecComboOffset(LegacyMmdLayout layout) noexcept { return layout.Offset(0xA1D6C); }

bool RootArrayMirrorByte(size_t byte, LegacyMmdLayout layout) noexcept {
    for (const auto& [off, sz] : RootArrayMirrorRanges(layout))
        if (byte >= off && byte < off + sz) return true;
    const size_t cOff = CodecComboOffset(layout);
    return byte >= cOff && byte < cOff + sizeof(int32_t);
}

RootArrayMirrorValues ReadRootArrayMirror(MMDApp& app) noexcept {
    RootArrayMirrorValues v{};
    std::memcpy(v.toonColor, app.state.toonEdgeTable, sizeof(v.toonColor));
    std::memcpy(v.cameraBaseMatrix, app.state.cameraAttachmentBasis, sizeof(v.cameraBaseMatrix));
    std::memcpy(v.captionFont, app.state.logFont, sizeof(v.captionFont));
    std::memcpy(v.rowHighlight, app.state.buf656632, sizeof(v.rowHighlight));
    v.uiColorTable[0] = static_cast<uint32_t>(app.state.uiTextRed) |
                        (static_cast<uint32_t>(app.state.uiTextGreen) << 8) |
                        (static_cast<uint32_t>(app.state.uiTextBlue) << 16);
    std::memcpy(&v.uiColorTable[1], app.state.themeColors, sizeof(app.state.themeColors));
    v.uiMaterial.Diffuse.a = app.state.projectedShadowDiffuseAlpha;
    v.uiMaterial.Ambient.r = app.state.projectedShadowAmbientIntensity;
    v.uiMaterial.Ambient.g = app.state.projectedShadowAmbientG;
    v.uiMaterial.Ambient.b = app.state.projectedShadowAmbientB;
    v.uiMaterial.Ambient.a = app.state.projectedShadowAmbientA;
    v.uiMaterial.Specular.a = app.state.projectedShadowSpecularAlpha;
    std::memcpy(v.messageText, app.state.statusText, sizeof(v.messageText));
    std::memcpy(v.ansiFilenameBuffer, app.state.sjisOut, sizeof(v.ansiFilenameBuffer));
    v.matLightViewProj = app.LightViewProjection();
    v.matWorldViewProj = app.WorldViewProjection();
    v.matRotate = app.ViewRotationTransform();
    v.savedPlacement = app.SavedPlacement();
    v.marqueeRect[0] = app.TimelineRangeFirstOffset();
    v.marqueeRect[1] = app.TimelineRangeFirstBase();
    v.marqueeRect[2] = app.TimelineRangeLastOffset();
    v.marqueeRect[3] = app.TimelineRangeLastBase();
    v.opDirty = app.AccessoryApplyGate() ? 1u : 0u;
    v.motionRangeStart = app.FrameRangeStartFrame();
    v.blinkDialogValue = app.MorphFrameShift();
    v.blinkStartFrame = app.BlinkStartFrame();
    v.blinkEndFrame = app.BlinkEndFrame();
    for (int i = 0; i < 7; ++i) v.dialogValueCache[i] = app.RotationDialogTemp(i);
    for (int i = 0; i < 3; ++i) v.comboIndices[i] = app.ModelEdgeComboCursor(i);
    v.codecComboSel = app.AviCodecSelection();
    return v;
}

RootArrayMirrorValues LoadRootArrayMirror(const std::vector<unsigned char>& bytes, LegacyMmdLayout layout) noexcept {
    RootArrayMirrorValues v{};
    const auto r = RootArrayMirrorRanges(layout);
    auto cp = [&](void* dst, size_t off, size_t sz) noexcept { std::memcpy(dst, bytes.data() + off, sz); };
    cp(v.toonColor, r[0].first, r[0].second);
    cp(v.cameraBaseMatrix, r[1].first, r[1].second);
    cp(v.captionFont, r[2].first, r[2].second);
    cp(v.rowHighlight, r[3].first, r[3].second);
    cp(v.uiColorTable, r[4].first, r[4].second);
    cp(&v.uiMaterial, r[5].first, r[5].second);
    cp(v.messageText, r[6].first, r[6].second);
    cp(v.ansiFilenameBuffer, r[7].first, r[7].second);
    cp(&v.matLightViewProj, r[8].first, r[8].second);
    cp(&v.matWorldViewProj, r[9].first, r[9].second);
    cp(&v.matRotate, r[10].first, r[10].second);
    cp(&v.savedPlacement, r[11].first, r[11].second);
    cp(v.marqueeRect, r[12].first, r[12].second);
    v.opDirty = bytes[r[13].first];
    cp(&v.motionRangeStart, r[14].first, r[14].second);
    cp(&v.blinkDialogValue, r[15].first, r[15].second);
    cp(&v.blinkStartFrame, r[16].first, r[16].second);
    cp(&v.blinkEndFrame, r[17].first, r[17].second);
    cp(v.dialogValueCache, r[18].first, r[18].second);
    cp(&v.comboIndices[0], r[19].first, r[19].second);
    cp(&v.comboIndices[1], r[20].first, r[20].second);
    cp(&v.comboIndices[2], r[21].first, r[21].second);
    cp(&v.codecComboSel, CodecComboOffset(layout), sizeof(int32_t));
    return v;
}

bool SameRootArrayMirrorMasked(const RootArrayMirrorValues& a, const RootArrayMirrorValues& b, uint32_t mask) noexcept {
    if ((mask & (1u << 0)) && std::memcmp(a.toonColor, b.toonColor, sizeof(a.toonColor)) != 0) return false;
    if ((mask & (1u << 1)) && std::memcmp(a.cameraBaseMatrix, b.cameraBaseMatrix, sizeof(a.cameraBaseMatrix)) != 0) return false;
    if ((mask & (1u << 2)) && std::memcmp(a.captionFont, b.captionFont, sizeof(a.captionFont)) != 0) return false;
    if ((mask & (1u << 3)) && std::memcmp(a.rowHighlight, b.rowHighlight, sizeof(a.rowHighlight)) != 0) return false;
    if ((mask & (1u << 4)) && std::memcmp(a.uiColorTable, b.uiColorTable, sizeof(a.uiColorTable)) != 0) return false;
    if ((mask & (1u << 5)) && std::memcmp(&a.uiMaterial, &b.uiMaterial, sizeof(a.uiMaterial)) != 0) return false;
    if ((mask & (1u << 6)) && std::memcmp(a.messageText, b.messageText, sizeof(a.messageText)) != 0) return false;
    if ((mask & (1u << 7)) && std::memcmp(a.ansiFilenameBuffer, b.ansiFilenameBuffer, sizeof(a.ansiFilenameBuffer)) != 0) return false;
    if ((mask & (1u << 8)) && std::memcmp(&a.matLightViewProj, &b.matLightViewProj, sizeof(a.matLightViewProj)) != 0) return false;
    if ((mask & (1u << 9)) && std::memcmp(&a.matWorldViewProj, &b.matWorldViewProj, sizeof(a.matWorldViewProj)) != 0) return false;
    if ((mask & (1u << 10)) && std::memcmp(&a.matRotate, &b.matRotate, sizeof(a.matRotate)) != 0) return false;
    if ((mask & (1u << 11)) && std::memcmp(&a.savedPlacement, &b.savedPlacement, sizeof(a.savedPlacement)) != 0) return false;
    if ((mask & (1u << 12)) && std::memcmp(a.marqueeRect, b.marqueeRect, sizeof(a.marqueeRect)) != 0) return false;
    if ((mask & (1u << 13)) && a.opDirty != b.opDirty) return false;
    if ((mask & (1u << 14)) && a.motionRangeStart != b.motionRangeStart) return false;
    if ((mask & (1u << 15)) && a.blinkDialogValue != b.blinkDialogValue) return false;
    if ((mask & (1u << 16)) && a.blinkStartFrame != b.blinkStartFrame) return false;
    if ((mask & (1u << 17)) && a.blinkEndFrame != b.blinkEndFrame) return false;
    if ((mask & (1u << 18)) && std::memcmp(a.dialogValueCache, b.dialogValueCache, sizeof(a.dialogValueCache)) != 0) return false;
    if ((mask & (1u << 19)) && a.comboIndices[0] != b.comboIndices[0]) return false;
    if ((mask & (1u << 20)) && a.comboIndices[1] != b.comboIndices[1]) return false;
    if ((mask & (1u << 21)) && a.comboIndices[2] != b.comboIndices[2]) return false;
    if ((mask & (1u << 22)) && a.codecComboSel != b.codecComboSel) return false;
    return true;
}

bool ValidRootArrayMirror(const RootArrayMirrorValues& v, uint32_t mask) noexcept {
    auto finiteArr = [](const float* p, size_t n) noexcept {
        for (size_t i = 0; i < n; ++i) if (!std::isfinite(p[i])) return false;
        return true;
    };
    if ((mask & (1u << 0)) && !finiteArr(v.toonColor, 30)) return false;
    if ((mask & (1u << 1)) && !finiteArr(v.cameraBaseMatrix, 16)) return false;
    if ((mask & (1u << 5)) && (!std::isfinite(v.uiMaterial.Diffuse.a) || !std::isfinite(v.uiMaterial.Ambient.r) ||
        !std::isfinite(v.uiMaterial.Ambient.g) || !std::isfinite(v.uiMaterial.Ambient.b) ||
        !std::isfinite(v.uiMaterial.Ambient.a) || !std::isfinite(v.uiMaterial.Specular.a))) return false;
    if ((mask & (1u << 6)) && strnlen(v.messageText, sizeof(v.messageText)) >= sizeof(v.messageText)) return false;
    if ((mask & (1u << 7)) && strnlen(v.ansiFilenameBuffer, sizeof(v.ansiFilenameBuffer)) >= sizeof(v.ansiFilenameBuffer)) return false;
    if ((mask & (1u << 8)) && !finiteArr(reinterpret_cast<const float*>(&v.matLightViewProj), 16)) return false;
    if ((mask & (1u << 9)) && !finiteArr(reinterpret_cast<const float*>(&v.matWorldViewProj), 16)) return false;
    if ((mask & (1u << 10)) && !finiteArr(reinterpret_cast<const float*>(&v.matRotate), 16)) return false;
    if ((mask & (1u << 13)) && v.opDirty > 1) return false;
    if ((mask & (1u << 14)) && v.motionRangeStart < 0) return false;
    if ((mask & (1u << 16)) && v.blinkStartFrame < 0) return false;
    if ((mask & (1u << 17)) && v.blinkEndFrame < 0) return false;
    if ((mask & (1u << 18)) && !finiteArr(v.dialogValueCache, 7)) return false;
    if ((mask & (1u << 19)) && v.comboIndices[0] < -1) return false;
    if ((mask & (1u << 20)) && v.comboIndices[1] < -1) return false;
    if ((mask & (1u << 21)) && v.comboIndices[2] < -1) return false;
    if ((mask & (1u << 22)) && v.codecComboSel < -1) return false;
    return true;
}

void WriteRootArrayMirror(MMDApp& app, const RootArrayMirrorValues& v, uint32_t mask) noexcept {
    if (mask & (1u << 0)) std::memcpy(app.state.toonEdgeTable, v.toonColor, sizeof(v.toonColor));
    if (mask & (1u << 1)) std::memcpy(app.state.cameraAttachmentBasis, v.cameraBaseMatrix, sizeof(v.cameraBaseMatrix));
    if (mask & (1u << 2)) std::memcpy(app.state.logFont, v.captionFont, sizeof(v.captionFont));
    if (mask & (1u << 3)) std::memcpy(app.state.buf656632, v.rowHighlight, sizeof(v.rowHighlight));
    if (mask & (1u << 4)) {
        app.state.uiTextRed = static_cast<unsigned char>(v.uiColorTable[0] & 0xFFu);
        app.state.uiTextGreen = static_cast<unsigned char>((v.uiColorTable[0] >> 8) & 0xFFu);
        app.state.uiTextBlue = static_cast<unsigned char>((v.uiColorTable[0] >> 16) & 0xFFu);
        std::memcpy(app.state.themeColors, &v.uiColorTable[1], sizeof(app.state.themeColors));
    }
    if (mask & (1u << 5)) {
        app.state.projectedShadowDiffuseAlpha = v.uiMaterial.Diffuse.a;
        app.state.projectedShadowAmbientIntensity = v.uiMaterial.Ambient.r;
        app.state.projectedShadowAmbientG = v.uiMaterial.Ambient.g;
        app.state.projectedShadowAmbientB = v.uiMaterial.Ambient.b;
        app.state.projectedShadowAmbientA = v.uiMaterial.Ambient.a;
        app.state.projectedShadowSpecularAlpha = v.uiMaterial.Specular.a;
    }
    if (mask & (1u << 6)) std::memcpy(app.state.statusText, v.messageText, sizeof(v.messageText));
    if (mask & (1u << 7)) std::memcpy(app.state.sjisOut, v.ansiFilenameBuffer, sizeof(v.ansiFilenameBuffer));
    if (mask & (1u << 8)) app.LightViewProjection() = v.matLightViewProj;
    if (mask & (1u << 9)) app.WorldViewProjection() = v.matWorldViewProj;
    if (mask & (1u << 10)) app.ViewRotationTransform() = v.matRotate;
    if (mask & (1u << 11)) app.SavedPlacement() = v.savedPlacement;
    if (mask & (1u << 12)) {
        app.TimelineRangeFirstOffset() = v.marqueeRect[0];
        app.TimelineRangeFirstBase() = v.marqueeRect[1];
        app.TimelineRangeLastOffset() = v.marqueeRect[2];
        app.TimelineRangeLastBase() = v.marqueeRect[3];
    }
    if (mask & (1u << 13)) app.AccessoryApplyGate() = v.opDirty;
    if (mask & (1u << 14)) app.FrameRangeStartFrame() = v.motionRangeStart;
    if (mask & (1u << 15)) app.MorphFrameShift() = v.blinkDialogValue;
    if (mask & (1u << 16)) app.BlinkStartFrame() = v.blinkStartFrame;
    if (mask & (1u << 17)) app.BlinkEndFrame() = v.blinkEndFrame;
    if (mask & (1u << 18)) for (int i = 0; i < 7; ++i) app.RotationDialogTemp(i) = v.dialogValueCache[i];
    if (mask & (1u << 19)) app.ModelEdgeComboCursor(0) = v.comboIndices[0];
    if (mask & (1u << 20)) app.ModelEdgeComboCursor(1) = v.comboIndices[1];
    if (mask & (1u << 21)) app.ModelEdgeComboCursor(2) = v.comboIndices[2];
    if (mask & (1u << 22)) app.AviCodecSelection() = v.codecComboSel;
}

struct LegacyRootArrayMirrorChange final : HistoryChange, std::enable_shared_from_this<LegacyRootArrayMirrorChange> {
    MMDApp& app;
    SharedHistory& history;
    const DWORD thread = GetCurrentThreadId();
    const uint64_t scene;
    const RootArrayMirrorValues before, after;
    const uint32_t mask;
    const bool ordinary;
    uint64_t serial = 1;
    bool applied = false;

    LegacyRootArrayMirrorChange(MMDApp& a, SharedHistory& h, RootArrayMirrorValues b, RootArrayMirrorValues n, uint32_t m, bool normal)
        : app(a), history(h), scene(a.SceneGeneration()), before(b), after(n), mask(m), ordinary(normal) {}

    bool Structure() const noexcept {
        return thread == GetCurrentThreadId() &&
            (ordinary ? NativeHistory(&app) : BoundNativePoseHistory(&app)) == &history &&
            app.SceneGeneration() == scene;
    }
    bool Current() const noexcept {
        return Structure() && SameRootArrayMirrorMasked(ReadRootArrayMirror(app), applied ? after : before, mask);
    }
    struct Candidate final : PreparedHistoryChange {
        std::shared_ptr<LegacyRootArrayMirrorChange> source;
        const bool forward;
        const uint64_t serial;
        bool consumed = false;
        Candidate(std::shared_ptr<LegacyRootArrayMirrorChange> s, bool f)
            : source(std::move(s)), forward(f), serial(source->serial) {}
        bool IsCurrent() const noexcept override {
            return !consumed && source->serial == serial && source->applied != forward &&
                source->Current() && Ready(source->app, true);
        }
        void Publish() noexcept override {
            if (!IsCurrent()) std::terminate();
            consumed = true;
            WriteRootArrayMirror(source->app, forward ? source->after : source->before, source->mask);
            source->applied = forward;
            ++source->serial;
        }
    };
    MmsResult Prepare(bool forward, std::unique_ptr<PreparedHistoryChange>& out) noexcept override {
        out.reset();
        if (applied == forward || !Current() || !Ready(app, true)) return MMS_E_STALE;
        try {
            out = std::make_unique<Candidate>(this->shared_from_this(), forward);
            return MMS_OK;
        } catch (...) { return MMS_E_MEMORY; }
    }
    uint64_t RetainedBytes() const noexcept override { return sizeof(*this); }
    bool RequiresPhysicsReset() const noexcept override { return false; }
    HistoryEffects Effects() const noexcept override { return HistoryEffects::All; }
};

MmsResult PlanRootArrayMirrorBlock(MMDApp& app, SharedHistory& history,
        const std::shared_ptr<LegacySceneMemoryView>& view,
        const LegacySceneMemoryEdits::Block& block, std::shared_ptr<HistoryChange>& out, bool ordinary = false) {
    if (block.allocationIndex || !block.changedPointers.empty()) return MMS_E_UNSUPPORTED;
    if (block.sourceIdentity != reinterpret_cast<uintptr_t>(&app.state) || !block.storageType ||
        *block.storageType != typeid(MMDAppState) || block.snapshotCount != 1 ||
        block.elementBytes != sizeof(MMDAppState) || block.sourceCapacityBytes != sizeof(MMDAppState) ||
        block.before.size() != sizeof(MMDAppState) || block.after.size() != sizeof(MMDAppState))
        return MMS_E_STALE;
    const auto layout = view->Layout();
    const auto fields = RootArrayMirrorRanges(layout);
    const size_t cOff = CodecComboOffset(layout);
    uint32_t mask = 0;
    for (const auto& span : block.changed) {
        const size_t spanEnd = span.offset + span.bytes;
        for (unsigned i = 0; i < fields.size(); ++i) {
            if (span.offset < fields[i].first + fields[i].second && spanEnd > fields[i].first)
                mask |= 1u << i;
        }
        if (span.offset < cOff + sizeof(int32_t) && spanEnd > cOff) mask |= 1u << 22;
    }
    if (!mask) return MMS_OK;
    const auto before = LoadRootArrayMirror(block.before, layout);
    const auto after = LoadRootArrayMirror(block.after, layout);
    if (!SameRootArrayMirrorMasked(ReadRootArrayMirror(app), before, mask)) return MMS_E_STALE;
    if (SameRootArrayMirrorMasked(before, after, mask)) return MMS_OK;
    if (!ValidRootArrayMirror(after, mask)) return MMS_E_ARGUMENT;
    out = std::make_shared<LegacyRootArrayMirrorChange>(app, history, before, after, mask, ordinary);
    return MMS_OK;
}

// ---------------------------------------------------------------------------
// Round 16R: 22 MMDMainData interaction/overlay/runtime scalar fields
// (frame_time_override/playbackActive is a host admission gate in Ready()).
// ---------------------------------------------------------------------------
struct RuntimeMiscValues {
    uint8_t audioInitOk = 0;
    int32_t viewHandleState = 0;
    int32_t mouseOverUi = 0;
    int32_t prevGizmoHover = 0;
    int32_t mouseRegion = 0;
    int32_t selectedBoneScreenX = 0;
    int32_t selectedBoneScreenY = 0;
    float cameraDistanceAbs = 0.0f;
    int32_t gizmoHoverId = 0;
    int32_t boneDragAnchorX = 0;
    int32_t boneDragAnchorY = 0;
    int32_t selectRectX = 0;
    int32_t selectRectY = 0;
    int32_t dragging = 0;
    int32_t spriteVertexCount = 0;
    int32_t hudVertexCount = 0;
    int32_t lineVertexCount = 0;
    uint8_t foregroundOk = 0;
    uint8_t mouseMoved = 0;
    uint8_t openniTrackingPrev = 0;
    uint8_t cameraBoneTraceClicked = 0;
    uint8_t mouseWarpGuard = 0;
};

std::array<std::pair<size_t, size_t>, 22> RuntimeMiscRanges(LegacyMmdLayout layout) noexcept {
    return {{
        {layout.Offset(0x002D8), 1},
        {layout.Offset(0x00364), sizeof(int32_t)},
        {layout.Offset(0x0037C), sizeof(int32_t)},
        {layout.Offset(0x00380), sizeof(int32_t)},
        {layout.Offset(0x00384), sizeof(int32_t)},
        {layout.Offset(0x013F0), sizeof(int32_t)},
        {layout.Offset(0x013F4), sizeof(int32_t)},
        {layout.Offset(0x013F8), sizeof(float)},
        {layout.Offset(0x013FC), sizeof(int32_t)},
        {layout.Offset(0x01400), sizeof(int32_t)},
        {layout.Offset(0x01404), sizeof(int32_t)},
        {layout.Offset(0x01408), sizeof(int32_t)},
        {layout.Offset(0x0140C), sizeof(int32_t)},
        {layout.Offset(0x01410), sizeof(int32_t)},
        {layout.Offset(offsetof(MMDAppState, spriteOverlayPrimitiveCount)), sizeof(int32_t)},
        {layout.Offset(offsetof(MMDAppState, textOverlayPrimitiveCount)), sizeof(int32_t)},
        {layout.Offset(0xA0078), sizeof(int32_t)},
        {layout.Offset(0x9FCDD), 1},
        {layout.Offset(0xA0088), 1},
        {layout.Offset(0xA137C), 1},
        {layout.Offset(0xA15DA), 1},
        {layout.Offset(0xA15DB), 1},
    }};
}

bool RuntimeMiscByte(size_t byte, LegacyMmdLayout layout) noexcept {
    for (const auto& [off, sz] : RuntimeMiscRanges(layout))
        if (byte >= off && byte < off + sz) return true;
    return false;
}

RuntimeMiscValues ReadRuntimeMisc(MMDApp& app) noexcept {
    RuntimeMiscValues v{};
    const auto& s = app.state;
    v.audioInitOk = s.directSoundAvailable ? 1u : 0u;
    v.viewHandleState = s.v32c;
    v.mouseOverUi = s.viewportToolHovered;
    v.prevGizmoHover = s.viewToolDragOperation;
    v.mouseRegion = s.interactionDragMode;
    v.selectedBoneScreenX = s.viewportToolCenterX;
    v.selectedBoneScreenY = s.viewportToolCenterY;
    v.cameraDistanceAbs = s.selectedClipW;
    v.gizmoHoverId = s.viewportToolOperation;
    v.boneDragAnchorX = s.dragOriginX;
    v.boneDragAnchorY = s.dragOriginY;
    v.selectRectX = s.boneBoxStartX;
    v.selectRectY = s.boneBoxStartY;
    v.dragging = s.boneBoxSelectionActive;
    v.spriteVertexCount = s.spriteOverlayPrimitiveCount;
    v.hudVertexCount = s.textOverlayPrimitiveCount;
    v.lineVertexCount = s.lineOverlayPrimitiveCount;
    v.foregroundOk = s.viewportInputActive ? 1u : 0u;
    v.mouseMoved = s.separateWindowMouseSeen ? 1u : 0u;
    v.openniTrackingPrev = s.selectionActiveLatch ? 1u : 0u;
    v.cameraBoneTraceClicked = s.b6568482 ? 1u : 0u;
    v.mouseWarpGuard = s.mouseJumped ? 1u : 0u;
    return v;
}

RuntimeMiscValues LoadRuntimeMisc(const std::vector<unsigned char>& bytes, LegacyMmdLayout layout) noexcept {
    RuntimeMiscValues v{};
    const auto r = RuntimeMiscRanges(layout);
    auto cp = [&](void* dst, size_t off, size_t sz) noexcept { std::memcpy(dst, bytes.data() + off, sz); };
    v.audioInitOk = bytes[r[0].first];
    cp(&v.viewHandleState, r[1].first, r[1].second);
    cp(&v.mouseOverUi, r[2].first, r[2].second);
    cp(&v.prevGizmoHover, r[3].first, r[3].second);
    cp(&v.mouseRegion, r[4].first, r[4].second);
    cp(&v.selectedBoneScreenX, r[5].first, r[5].second);
    cp(&v.selectedBoneScreenY, r[6].first, r[6].second);
    cp(&v.cameraDistanceAbs, r[7].first, r[7].second);
    cp(&v.gizmoHoverId, r[8].first, r[8].second);
    cp(&v.boneDragAnchorX, r[9].first, r[9].second);
    cp(&v.boneDragAnchorY, r[10].first, r[10].second);
    cp(&v.selectRectX, r[11].first, r[11].second);
    cp(&v.selectRectY, r[12].first, r[12].second);
    cp(&v.dragging, r[13].first, r[13].second);
    cp(&v.spriteVertexCount, r[14].first, r[14].second);
    cp(&v.hudVertexCount, r[15].first, r[15].second);
    cp(&v.lineVertexCount, r[16].first, r[16].second);
    v.foregroundOk = bytes[r[17].first];
    v.mouseMoved = bytes[r[18].first];
    v.openniTrackingPrev = bytes[r[19].first];
    v.cameraBoneTraceClicked = bytes[r[20].first];
    v.mouseWarpGuard = bytes[r[21].first];
    return v;
}

bool SameRuntimeMiscMasked(const RuntimeMiscValues& a, const RuntimeMiscValues& b, uint32_t mask) noexcept {
    if ((mask & (1u << 0)) && a.audioInitOk != b.audioInitOk) return false;
    if ((mask & (1u << 1)) && a.viewHandleState != b.viewHandleState) return false;
    if ((mask & (1u << 2)) && a.mouseOverUi != b.mouseOverUi) return false;
    if ((mask & (1u << 3)) && a.prevGizmoHover != b.prevGizmoHover) return false;
    if ((mask & (1u << 4)) && a.mouseRegion != b.mouseRegion) return false;
    if ((mask & (1u << 5)) && a.selectedBoneScreenX != b.selectedBoneScreenX) return false;
    if ((mask & (1u << 6)) && a.selectedBoneScreenY != b.selectedBoneScreenY) return false;
    if ((mask & (1u << 7)) && std::memcmp(&a.cameraDistanceAbs, &b.cameraDistanceAbs, sizeof(float)) != 0) return false;
    if ((mask & (1u << 8)) && a.gizmoHoverId != b.gizmoHoverId) return false;
    if ((mask & (1u << 9)) && a.boneDragAnchorX != b.boneDragAnchorX) return false;
    if ((mask & (1u << 10)) && a.boneDragAnchorY != b.boneDragAnchorY) return false;
    if ((mask & (1u << 11)) && a.selectRectX != b.selectRectX) return false;
    if ((mask & (1u << 12)) && a.selectRectY != b.selectRectY) return false;
    if ((mask & (1u << 13)) && a.dragging != b.dragging) return false;
    if ((mask & (1u << 14)) && a.spriteVertexCount != b.spriteVertexCount) return false;
    if ((mask & (1u << 15)) && a.hudVertexCount != b.hudVertexCount) return false;
    if ((mask & (1u << 16)) && a.lineVertexCount != b.lineVertexCount) return false;
    if ((mask & (1u << 17)) && a.foregroundOk != b.foregroundOk) return false;
    if ((mask & (1u << 18)) && a.mouseMoved != b.mouseMoved) return false;
    if ((mask & (1u << 19)) && a.openniTrackingPrev != b.openniTrackingPrev) return false;
    if ((mask & (1u << 20)) && a.cameraBoneTraceClicked != b.cameraBoneTraceClicked) return false;
    if ((mask & (1u << 21)) && a.mouseWarpGuard != b.mouseWarpGuard) return false;
    return true;
}

bool ValidRuntimeMisc(const RuntimeMiscValues& v, uint32_t mask) noexcept {
    if ((mask & (1u << 0)) && v.audioInitOk > 1) return false;
    if ((mask & (1u << 7)) && !std::isfinite(v.cameraDistanceAbs)) return false;
    if ((mask & (1u << 14)) && v.spriteVertexCount < 0) return false;
    if ((mask & (1u << 15)) && v.hudVertexCount < 0) return false;
    if ((mask & (1u << 16)) && v.lineVertexCount < 0) return false;
    if ((mask & (1u << 17)) && v.foregroundOk > 1) return false;
    if ((mask & (1u << 18)) && v.mouseMoved > 1) return false;
    if ((mask & (1u << 19)) && v.openniTrackingPrev > 1) return false;
    if ((mask & (1u << 20)) && v.cameraBoneTraceClicked > 1) return false;
    if ((mask & (1u << 21)) && v.mouseWarpGuard > 1) return false;
    return true;
}

void WriteRuntimeMisc(MMDApp& app, const RuntimeMiscValues& v, uint32_t mask) noexcept {
    auto& s = app.state;
    if (mask & (1u << 0)) s.directSoundAvailable = v.audioInitOk != 0;
    if (mask & (1u << 1)) s.v32c = v.viewHandleState;
    if (mask & (1u << 2)) s.viewportToolHovered = v.mouseOverUi;
    if (mask & (1u << 3)) s.viewToolDragOperation = v.prevGizmoHover;
    if (mask & (1u << 4)) s.interactionDragMode = v.mouseRegion;
    if (mask & (1u << 5)) s.viewportToolCenterX = v.selectedBoneScreenX;
    if (mask & (1u << 6)) s.viewportToolCenterY = v.selectedBoneScreenY;
    if (mask & (1u << 7)) s.selectedClipW = v.cameraDistanceAbs;
    if (mask & (1u << 8)) s.viewportToolOperation = v.gizmoHoverId;
    if (mask & (1u << 9)) s.dragOriginX = v.boneDragAnchorX;
    if (mask & (1u << 10)) s.dragOriginY = v.boneDragAnchorY;
    if (mask & (1u << 11)) s.boneBoxStartX = v.selectRectX;
    if (mask & (1u << 12)) s.boneBoxStartY = v.selectRectY;
    if (mask & (1u << 13)) s.boneBoxSelectionActive = v.dragging;
    if (mask & (1u << 14)) s.spriteOverlayPrimitiveCount = v.spriteVertexCount;
    if (mask & (1u << 15)) s.textOverlayPrimitiveCount = v.hudVertexCount;
    if (mask & (1u << 16)) s.lineOverlayPrimitiveCount = v.lineVertexCount;
    if (mask & (1u << 17)) s.viewportInputActive = v.foregroundOk != 0;
    if (mask & (1u << 18)) s.separateWindowMouseSeen = v.mouseMoved != 0;
    if (mask & (1u << 19)) s.selectionActiveLatch = v.openniTrackingPrev != 0;
    if (mask & (1u << 20)) s.b6568482 = v.cameraBoneTraceClicked != 0;
    if (mask & (1u << 21)) s.mouseJumped = v.mouseWarpGuard != 0;
}

struct LegacyRuntimeMiscChange final : HistoryChange, std::enable_shared_from_this<LegacyRuntimeMiscChange> {
    MMDApp& app;
    SharedHistory& history;
    const DWORD thread = GetCurrentThreadId();
    const uint64_t scene;
    const RuntimeMiscValues before, after;
    const uint32_t mask;
    const bool ordinary;
    uint64_t serial = 1;
    bool applied = false;

    LegacyRuntimeMiscChange(MMDApp& a, SharedHistory& h, RuntimeMiscValues b, RuntimeMiscValues n, uint32_t m, bool normal)
        : app(a), history(h), scene(a.SceneGeneration()), before(b), after(n), mask(m), ordinary(normal) {}

    bool Structure() const noexcept {
        return thread == GetCurrentThreadId() &&
            (ordinary ? NativeHistory(&app) : BoundNativePoseHistory(&app)) == &history &&
            app.SceneGeneration() == scene;
    }
    bool Current() const noexcept {
        return Structure() && SameRuntimeMiscMasked(ReadRuntimeMisc(app), applied ? after : before, mask);
    }
    struct Candidate final : PreparedHistoryChange {
        std::shared_ptr<LegacyRuntimeMiscChange> source;
        const bool forward;
        const uint64_t serial;
        bool consumed = false;
        Candidate(std::shared_ptr<LegacyRuntimeMiscChange> s, bool f)
            : source(std::move(s)), forward(f), serial(source->serial) {}
        bool IsCurrent() const noexcept override {
            return !consumed && source->serial == serial && source->applied != forward &&
                source->Current() && Ready(source->app, true);
        }
        void Publish() noexcept override {
            if (!IsCurrent()) std::terminate();
            consumed = true;
            WriteRuntimeMisc(source->app, forward ? source->after : source->before, source->mask);
            source->applied = forward;
            ++source->serial;
        }
    };
    MmsResult Prepare(bool forward, std::unique_ptr<PreparedHistoryChange>& out) noexcept override {
        out.reset();
        if (applied == forward || !Current() || !Ready(app, true)) return MMS_E_STALE;
        try {
            out = std::make_unique<Candidate>(this->shared_from_this(), forward);
            return MMS_OK;
        } catch (...) { return MMS_E_MEMORY; }
    }
    uint64_t RetainedBytes() const noexcept override { return sizeof(*this); }
    bool RequiresPhysicsReset() const noexcept override { return false; }
    HistoryEffects Effects() const noexcept override { return HistoryEffects::All; }
};

MmsResult PlanRuntimeMiscBlock(MMDApp& app, SharedHistory& history,
        const std::shared_ptr<LegacySceneMemoryView>& view,
        const LegacySceneMemoryEdits::Block& block, std::shared_ptr<HistoryChange>& out, bool ordinary = false) {
    if (block.allocationIndex || !block.changedPointers.empty()) return MMS_E_UNSUPPORTED;
    if (block.sourceIdentity != reinterpret_cast<uintptr_t>(&app.state) || !block.storageType ||
        *block.storageType != typeid(MMDAppState) || block.snapshotCount != 1 ||
        block.elementBytes != sizeof(MMDAppState) || block.sourceCapacityBytes != sizeof(MMDAppState) ||
        block.before.size() != sizeof(MMDAppState) || block.after.size() != sizeof(MMDAppState))
        return MMS_E_STALE;
    const auto layout = view->Layout();
    const auto fields = RuntimeMiscRanges(layout);
    uint32_t mask = 0;
    for (const auto& span : block.changed) {
        const size_t spanEnd = span.offset + span.bytes;
        for (unsigned i = 0; i < fields.size(); ++i) {
            if (span.offset < fields[i].first + fields[i].second && spanEnd > fields[i].first)
                mask |= 1u << i;
        }
    }
    if (!mask) return MMS_OK;
    const auto before = LoadRuntimeMisc(block.before, layout);
    const auto after = LoadRuntimeMisc(block.after, layout);
    if (!SameRuntimeMiscMasked(ReadRuntimeMisc(app), before, mask)) return MMS_E_STALE;
    if (SameRuntimeMiscMasked(before, after, mask)) return MMS_OK;
    if (!ValidRuntimeMisc(after, mask)) return MMS_E_ARGUMENT;
    out = std::make_shared<LegacyRuntimeMiscChange>(app, history, before, after, mask, ordinary);
    return MMS_OK;
}

// ---------------------------------------------------------------------------
// Round 16S: 16 MMDMainData mirror paths / scrollinfos / clock / recent buffers
// ---------------------------------------------------------------------------
struct RootMirror2Values {
    uint64_t timeMs = 0;
    int64_t recordTimeBaseMs = 0;
    uint8_t uiEnabledCache[7]{};
    char ansiBuf0[256]{};
    char ansiBuf1[256]{};
    char ansiBuf2[256]{};
    uint32_t customColors[16]{};
    SCROLLINFO scrollList{};
    SCROLLINFO scrollFrames{};
    wchar_t aviOutputPath[256]{};
    wchar_t imageOutputPath[256]{};
    wchar_t rootDir[256]{};
    wchar_t workDir[256]{};
    wchar_t lastOutputPath[1000]{};
    wchar_t aviBgFilename[256]{};
    int32_t arrayCounts[9]{};
};

std::array<std::pair<size_t, size_t>, 16> RootMirror2Ranges(LegacyMmdLayout layout) noexcept {
    return {{
        {layout.Offset(0xA1BB8), sizeof(uint64_t)},
        {layout.Offset(0x9FCB0), sizeof(int64_t)},
        {layout.Offset(0x9FA6B), 7},
        {layout.Offset(0x9FD78), 256},
        {layout.Offset(0x9FE78), 256},
        {layout.Offset(0x9FF78), 256},
        {layout.Offset(0xA1114), sizeof(MMDAppState::customColorTable) + sizeof(MMDAppState::pad209)},
        {layout.Offset(0x01414), sizeof(SCROLLINFO)},
        {layout.Offset(0x01430), sizeof(SCROLLINFO)},
        {layout.Offset(0x9FA98), 256 * sizeof(wchar_t)},
        {layout.Offset(0xA0098), 256 * sizeof(wchar_t)},
        {layout.Offset(0xA02A0), 256 * sizeof(wchar_t)},
        {layout.Offset(0xA04A0), 256 * sizeof(wchar_t)},
        {layout.Offset(0xA06A0), 1000 * sizeof(wchar_t)},
        {layout.Offset(0xA0E70), 256 * sizeof(wchar_t)},
        {layout.Offset(0x9E4F4), 9 * sizeof(int32_t)},
    }};
}

bool RootMirror2Byte(size_t byte, LegacyMmdLayout layout) noexcept {
    for (const auto& [off, sz] : RootMirror2Ranges(layout))
        if (byte >= off && byte < off + sz) return true;
    return false;
}

RootMirror2Values ReadRootMirror2(MMDApp& app) noexcept {
    RootMirror2Values v{};
    const auto& s = app.state;
    v.timeMs = static_cast<uint64_t>(s.timeNowLow) | (static_cast<uint64_t>(s.timeNowHigh) << 32);
    v.recordTimeBaseMs = static_cast<int64_t>(
        static_cast<uint64_t>(s.playbackClockAnchorLow) | (static_cast<uint64_t>(s.playbackClockAnchorHigh) << 32));
    for (size_t i = 0; i < 7; ++i) v.uiEnabledCache[i] = s.playbackEnabledSnapshot[i] ? 1u : 0u;
    std::memcpy(v.ansiBuf0, s.recentFile0, sizeof(v.ansiBuf0));
    std::memcpy(v.ansiBuf1, s.recentFile1, sizeof(v.ansiBuf1));
    std::memcpy(v.ansiBuf2, s.recentFile2, sizeof(v.ansiBuf2));
    static_assert(sizeof(s.customColorTable) + sizeof(s.pad209) == sizeof(v.customColors));
    std::memcpy(v.customColors, s.customColorTable, sizeof(s.customColorTable));
    std::memcpy(reinterpret_cast<unsigned char*>(v.customColors) + sizeof(s.customColorTable), &s.pad209, sizeof(s.pad209));
    v.scrollList.cbSize = static_cast<UINT>(s.scrollCbSize);
    v.scrollList.fMask = static_cast<UINT>(s.scrollFMask);
    v.scrollList.nMin = s.scrollNMin;
    v.scrollList.nMax = s.scrollNMax;
    v.scrollList.nPage = static_cast<UINT>(s.scrollNPage);
    v.scrollList.nPos = s.scrollNPos;
    v.scrollFrames.cbSize = sizeof(SCROLLINFO);
    v.scrollFrames.nPage = static_cast<UINT>(s.timelineScrollNPage);
    v.scrollFrames.nPos = s.timelineScrollNPos;
    if (app.AviOutputPath()) std::memcpy(v.aviOutputPath, app.AviOutputPath(), sizeof(v.aviOutputPath));
    if (app.CaptureSavePath()) std::memcpy(v.imageOutputPath, app.CaptureSavePath(), sizeof(v.imageOutputPath));
    const auto& ws = app.PathWorkspace();
    std::memcpy(v.rootDir, ws.projectDirectory, sizeof(v.rootDir));
    std::memcpy(v.workDir, ws.executableDirectory, sizeof(v.workDir));
    std::memcpy(v.lastOutputPath, ws.scratch, sizeof(v.lastOutputPath));
    std::memcpy(v.aviBgFilename, ws.resolvedPath, sizeof(v.aviBgFilename));
    static_assert(sizeof(s.clipboardCounts) == 8 * sizeof(int32_t));
    v.arrayCounts[0] = s.copiedBoneCount;
    std::memcpy(&v.arrayCounts[1], &s.clipboardCounts, 8 * sizeof(int32_t));
    return v;
}

RootMirror2Values LoadRootMirror2(const std::vector<unsigned char>& bytes, LegacyMmdLayout layout) noexcept {
    RootMirror2Values v{};
    const auto r = RootMirror2Ranges(layout);
    auto cp = [&](void* dst, size_t off, size_t sz) noexcept { std::memcpy(dst, bytes.data() + off, sz); };
    cp(&v.timeMs, r[0].first, r[0].second);
    cp(&v.recordTimeBaseMs, r[1].first, r[1].second);
    cp(v.uiEnabledCache, r[2].first, r[2].second);
    cp(v.ansiBuf0, r[3].first, r[3].second);
    cp(v.ansiBuf1, r[4].first, r[4].second);
    cp(v.ansiBuf2, r[5].first, r[5].second);
    cp(v.customColors, r[6].first, r[6].second);
    cp(&v.scrollList, r[7].first, r[7].second);
    cp(&v.scrollFrames, r[8].first, r[8].second);
    cp(v.aviOutputPath, r[9].first, r[9].second);
    cp(v.imageOutputPath, r[10].first, r[10].second);
    cp(v.rootDir, r[11].first, r[11].second);
    cp(v.workDir, r[12].first, r[12].second);
    cp(v.lastOutputPath, r[13].first, r[13].second);
    cp(v.aviBgFilename, r[14].first, r[14].second);
    cp(v.arrayCounts, r[15].first, r[15].second);
    return v;
}

bool SameRootMirror2Masked(const RootMirror2Values& a, const RootMirror2Values& b, uint32_t mask) noexcept {
    if ((mask & (1u << 0)) && a.timeMs != b.timeMs) return false;
    if ((mask & (1u << 1)) && a.recordTimeBaseMs != b.recordTimeBaseMs) return false;
    if ((mask & (1u << 2)) && std::memcmp(a.uiEnabledCache, b.uiEnabledCache, sizeof(a.uiEnabledCache)) != 0) return false;
    if ((mask & (1u << 3)) && std::memcmp(a.ansiBuf0, b.ansiBuf0, sizeof(a.ansiBuf0)) != 0) return false;
    if ((mask & (1u << 4)) && std::memcmp(a.ansiBuf1, b.ansiBuf1, sizeof(a.ansiBuf1)) != 0) return false;
    if ((mask & (1u << 5)) && std::memcmp(a.ansiBuf2, b.ansiBuf2, sizeof(a.ansiBuf2)) != 0) return false;
    if ((mask & (1u << 6)) && std::memcmp(a.customColors, b.customColors, sizeof(a.customColors)) != 0) return false;
    if ((mask & (1u << 7)) && (a.scrollList.cbSize != b.scrollList.cbSize || a.scrollList.fMask != b.scrollList.fMask ||
        a.scrollList.nMin != b.scrollList.nMin || a.scrollList.nMax != b.scrollList.nMax ||
        a.scrollList.nPage != b.scrollList.nPage || a.scrollList.nPos != b.scrollList.nPos)) return false;
    if ((mask & (1u << 8)) && (a.scrollFrames.nPage != b.scrollFrames.nPage || a.scrollFrames.nPos != b.scrollFrames.nPos)) return false;
    if ((mask & (1u << 9)) && std::memcmp(a.aviOutputPath, b.aviOutputPath, sizeof(a.aviOutputPath)) != 0) return false;
    if ((mask & (1u << 10)) && std::memcmp(a.imageOutputPath, b.imageOutputPath, sizeof(a.imageOutputPath)) != 0) return false;
    if ((mask & (1u << 11)) && std::memcmp(a.rootDir, b.rootDir, sizeof(a.rootDir)) != 0) return false;
    if ((mask & (1u << 12)) && std::memcmp(a.workDir, b.workDir, sizeof(a.workDir)) != 0) return false;
    if ((mask & (1u << 13)) && std::memcmp(a.lastOutputPath, b.lastOutputPath, sizeof(a.lastOutputPath)) != 0) return false;
    if ((mask & (1u << 14)) && std::memcmp(a.aviBgFilename, b.aviBgFilename, sizeof(a.aviBgFilename)) != 0) return false;
    if ((mask & (1u << 15)) && std::memcmp(a.arrayCounts, b.arrayCounts, sizeof(a.arrayCounts)) != 0) return false;
    return true;
}

bool ValidRootMirror2(const RootMirror2Values& v, uint32_t mask) noexcept {
    auto ansiOk = [](const char* s, size_t n) noexcept { return strnlen(s, n) < n; };
    auto wideOk = [](const wchar_t* s, size_t n) noexcept { return wcsnlen(s, n) < n; };
    if (mask & (1u << 2)) {
        for (uint8_t b : v.uiEnabledCache) if (b > 1) return false;
    }
    if ((mask & (1u << 3)) && !ansiOk(v.ansiBuf0, 256)) return false;
    if ((mask & (1u << 4)) && !ansiOk(v.ansiBuf1, 256)) return false;
    if ((mask & (1u << 5)) && !ansiOk(v.ansiBuf2, 256)) return false;
    if ((mask & (1u << 9)) && !wideOk(v.aviOutputPath, 256)) return false;
    if ((mask & (1u << 10)) && !wideOk(v.imageOutputPath, 256)) return false;
    if ((mask & (1u << 11)) && !wideOk(v.rootDir, 256)) return false;
    if ((mask & (1u << 12)) && !wideOk(v.workDir, 256)) return false;
    if ((mask & (1u << 13)) && !wideOk(v.lastOutputPath, 1000)) return false;
    if ((mask & (1u << 14)) && !wideOk(v.aviBgFilename, 256)) return false;
    if (mask & (1u << 15)) {
        for (int32_t c : v.arrayCounts) if (c < 0) return false;
    }
    return true;
}

void WriteRootMirror2(MMDApp& app, const RootMirror2Values& v, uint32_t mask) noexcept {
    auto& s = app.state;
    if (mask & (1u << 0)) {
        s.timeNowLow = static_cast<uint32_t>(v.timeMs & 0xFFFFFFFFull);
        s.timeNowHigh = static_cast<uint32_t>(v.timeMs >> 32);
    }
    if (mask & (1u << 1)) {
        const uint64_t u = static_cast<uint64_t>(v.recordTimeBaseMs);
        s.playbackClockAnchorLow = static_cast<uint32_t>(u & 0xFFFFFFFFull);
        s.playbackClockAnchorHigh = static_cast<uint32_t>(u >> 32);
    }
    if (mask & (1u << 2)) for (size_t i = 0; i < 7; ++i) s.playbackEnabledSnapshot[i] = v.uiEnabledCache[i];
    if (mask & (1u << 3)) std::memcpy(s.recentFile0, v.ansiBuf0, sizeof(v.ansiBuf0));
    if (mask & (1u << 4)) std::memcpy(s.recentFile1, v.ansiBuf1, sizeof(v.ansiBuf1));
    if (mask & (1u << 5)) std::memcpy(s.recentFile2, v.ansiBuf2, sizeof(v.ansiBuf2));
    if (mask & (1u << 6)) {
        std::memcpy(s.customColorTable, v.customColors, sizeof(s.customColorTable));
        std::memcpy(&s.pad209, reinterpret_cast<const unsigned char*>(v.customColors) + sizeof(s.customColorTable), sizeof(s.pad209));
    }
    if (mask & (1u << 7)) {
        s.scrollCbSize = static_cast<int32_t>(v.scrollList.cbSize);
        s.scrollFMask = static_cast<int32_t>(v.scrollList.fMask);
        s.scrollNMin = v.scrollList.nMin;
        s.scrollNMax = v.scrollList.nMax;
        s.scrollNPage = static_cast<int32_t>(v.scrollList.nPage);
        s.scrollNPos = v.scrollList.nPos;
    }
    if (mask & (1u << 8)) {
        s.timelineScrollNPage = static_cast<int32_t>(v.scrollFrames.nPage);
        s.timelineScrollNPos = v.scrollFrames.nPos;
    }
    if ((mask & (1u << 9)) && app.AviOutputPath()) std::memcpy(app.AviOutputPath(), v.aviOutputPath, sizeof(v.aviOutputPath));
    if ((mask & (1u << 10)) && app.CaptureSavePath()) std::memcpy(app.CaptureSavePath(), v.imageOutputPath, sizeof(v.imageOutputPath));
    auto& ws = app.PathWorkspace();
    if (mask & (1u << 11)) std::memcpy(ws.projectDirectory, v.rootDir, sizeof(v.rootDir));
    if (mask & (1u << 12)) std::memcpy(ws.executableDirectory, v.workDir, sizeof(v.workDir));
    if (mask & (1u << 13)) std::memcpy(ws.scratch, v.lastOutputPath, sizeof(v.lastOutputPath));
    if (mask & (1u << 14)) std::memcpy(ws.resolvedPath, v.aviBgFilename, sizeof(v.aviBgFilename));
    if (mask & (1u << 15)) {
        s.copiedBoneCount = v.arrayCounts[0];
        std::memcpy(&s.clipboardCounts, &v.arrayCounts[1], 8 * sizeof(int32_t));
    }
}

struct LegacyRootMirror2Change final : HistoryChange, std::enable_shared_from_this<LegacyRootMirror2Change> {
    MMDApp& app;
    SharedHistory& history;
    const DWORD thread = GetCurrentThreadId();
    const uint64_t scene;
    const RootMirror2Values before, after;
    const uint32_t mask;
    const bool ordinary;
    uint64_t serial = 1;
    bool applied = false;

    LegacyRootMirror2Change(MMDApp& a, SharedHistory& h, RootMirror2Values b, RootMirror2Values n, uint32_t m, bool normal)
        : app(a), history(h), scene(a.SceneGeneration()), before(b), after(n), mask(m), ordinary(normal) {}

    bool Structure() const noexcept {
        return thread == GetCurrentThreadId() &&
            (ordinary ? NativeHistory(&app) : BoundNativePoseHistory(&app)) == &history &&
            app.SceneGeneration() == scene;
    }
    bool Current() const noexcept {
        return Structure() && SameRootMirror2Masked(ReadRootMirror2(app), applied ? after : before, mask);
    }
    struct Candidate final : PreparedHistoryChange {
        std::shared_ptr<LegacyRootMirror2Change> source;
        const bool forward;
        const uint64_t serial;
        bool consumed = false;
        Candidate(std::shared_ptr<LegacyRootMirror2Change> s, bool f)
            : source(std::move(s)), forward(f), serial(source->serial) {}
        bool IsCurrent() const noexcept override {
            return !consumed && source->serial == serial && source->applied != forward &&
                source->Current() && Ready(source->app, true);
        }
        void Publish() noexcept override {
            if (!IsCurrent()) std::terminate();
            consumed = true;
            WriteRootMirror2(source->app, forward ? source->after : source->before, source->mask);
            source->applied = forward;
            ++source->serial;
        }
    };
    MmsResult Prepare(bool forward, std::unique_ptr<PreparedHistoryChange>& out) noexcept override {
        out.reset();
        if (applied == forward || !Current() || !Ready(app, true)) return MMS_E_STALE;
        try {
            out = std::make_unique<Candidate>(this->shared_from_this(), forward);
            return MMS_OK;
        } catch (...) { return MMS_E_MEMORY; }
    }
    uint64_t RetainedBytes() const noexcept override { return sizeof(*this); }
    bool RequiresPhysicsReset() const noexcept override { return false; }
    HistoryEffects Effects() const noexcept override { return HistoryEffects::All; }
};

MmsResult PlanRootMirror2Block(MMDApp& app, SharedHistory& history,
        const std::shared_ptr<LegacySceneMemoryView>& view,
        const LegacySceneMemoryEdits::Block& block, std::shared_ptr<HistoryChange>& out, bool ordinary = false) {
    if (block.allocationIndex || !block.changedPointers.empty()) return MMS_E_UNSUPPORTED;
    if (block.sourceIdentity != reinterpret_cast<uintptr_t>(&app.state) || !block.storageType ||
        *block.storageType != typeid(MMDAppState) || block.snapshotCount != 1 ||
        block.elementBytes != sizeof(MMDAppState) || block.sourceCapacityBytes != sizeof(MMDAppState) ||
        block.before.size() != sizeof(MMDAppState) || block.after.size() != sizeof(MMDAppState))
        return MMS_E_STALE;
    const auto layout = view->Layout();
    const auto fields = RootMirror2Ranges(layout);
    uint32_t mask = 0;
    for (const auto& span : block.changed) {
        const size_t spanEnd = span.offset + span.bytes;
        for (unsigned i = 0; i < fields.size(); ++i) {
            if (span.offset < fields[i].first + fields[i].second && spanEnd > fields[i].first)
                mask |= 1u << i;
        }
    }
    if (!mask) return MMS_OK;
    const auto before = LoadRootMirror2(block.before, layout);
    const auto after = LoadRootMirror2(block.after, layout);
    if (!SameRootMirror2Masked(ReadRootMirror2(app), before, mask)) return MMS_E_STALE;
    if (SameRootMirror2Masked(before, after, mask)) return MMS_OK;
    if (!ValidRootMirror2(after, mask)) return MMS_E_ARGUMENT;
    out = std::make_shared<LegacyRootMirror2Change>(app, history, before, after, mask, ordinary);
    return MMS_OK;
}

// ---------------------------------------------------------------------------
// Round 16T: 45 contiguous MMDMainData key_* input state slots (0x00018, 180B)
// ---------------------------------------------------------------------------
constexpr size_t kKeyStateCount = 45;
constexpr size_t kKeyStateBytes = kKeyStateCount * sizeof(int32_t);
using KeyStateValues = std::array<int32_t, kKeyStateCount>;

bool KeyStateByte(size_t byte, LegacyMmdLayout layout) noexcept {
    const size_t base = layout.Offset(0x00018);
    return byte >= base && byte < base + kKeyStateBytes;
}

KeyStateValues ReadKeyStates(const MMDApp& app) noexcept {
    static_assert(offsetof(MMDAppState, menuKeyState) + sizeof(MMDAppState::menuKeyState) -
                  offsetof(MMDAppState, upKeyState) == kKeyStateBytes);
    KeyStateValues v{};
    std::memcpy(v.data(), &app.state.upKeyState, kKeyStateBytes);
    return v;
}

KeyStateValues LoadKeyStates(const std::vector<unsigned char>& bytes, LegacyMmdLayout layout) noexcept {
    KeyStateValues v{};
    std::memcpy(v.data(), bytes.data() + layout.Offset(0x00018), kKeyStateBytes);
    return v;
}

bool SameKeyStatesMasked(const KeyStateValues& a, const KeyStateValues& b, uint64_t mask) noexcept {
    for (size_t i = 0; i < kKeyStateCount; ++i)
        if ((mask & (uint64_t(1) << i)) && a[i] != b[i]) return false;
    return true;
}

bool ValidKeyStatesMasked(const KeyStateValues& v, uint64_t mask) noexcept {
    for (size_t i = 0; i < kKeyStateCount; ++i)
        if ((mask & (uint64_t(1) << i)) && (v[i] < 0 || v[i] > 3)) return false;
    return true;
}

void WriteKeyStatesMasked(MMDApp& app, const KeyStateValues& v, uint64_t mask) noexcept {
    int32_t* live = &app.state.upKeyState;
    for (size_t i = 0; i < kKeyStateCount; ++i)
        if (mask & (uint64_t(1) << i)) live[i] = v[i];
}

struct LegacyKeyStateChange final : HistoryChange, std::enable_shared_from_this<LegacyKeyStateChange> {
    MMDApp& app;
    SharedHistory& history;
    const DWORD thread = GetCurrentThreadId();
    const uint64_t scene;
    const KeyStateValues before, after;
    const uint64_t mask;
    const bool ordinary;
    uint64_t serial = 1;
    bool applied = false;

    LegacyKeyStateChange(MMDApp& a, SharedHistory& h, KeyStateValues b, KeyStateValues n, uint64_t m, bool normal)
        : app(a), history(h), scene(a.SceneGeneration()), before(b), after(n), mask(m), ordinary(normal) {}

    bool Structure() const noexcept {
        return thread == GetCurrentThreadId() &&
            (ordinary ? NativeHistory(&app) : BoundNativePoseHistory(&app)) == &history &&
            app.SceneGeneration() == scene;
    }
    bool Current() const noexcept {
        return Structure() && SameKeyStatesMasked(ReadKeyStates(app), applied ? after : before, mask);
    }
    struct Candidate final : PreparedHistoryChange {
        std::shared_ptr<LegacyKeyStateChange> source;
        const bool forward;
        const uint64_t serial;
        bool consumed = false;
        Candidate(std::shared_ptr<LegacyKeyStateChange> s, bool f)
            : source(std::move(s)), forward(f), serial(source->serial) {}
        bool IsCurrent() const noexcept override {
            return !consumed && source->serial == serial && source->applied != forward &&
                source->Current() && Ready(source->app, true);
        }
        void Publish() noexcept override {
            if (!IsCurrent()) std::terminate();
            consumed = true;
            WriteKeyStatesMasked(source->app, forward ? source->after : source->before, source->mask);
            source->applied = forward;
            ++source->serial;
        }
    };
    MmsResult Prepare(bool forward, std::unique_ptr<PreparedHistoryChange>& out) noexcept override {
        out.reset();
        if (applied == forward || !Current() || !Ready(app, true)) return MMS_E_STALE;
        try {
            out = std::make_unique<Candidate>(this->shared_from_this(), forward);
            return MMS_OK;
        } catch (...) { return MMS_E_MEMORY; }
    }
    uint64_t RetainedBytes() const noexcept override { return sizeof(*this); }
    bool RequiresPhysicsReset() const noexcept override { return false; }
    HistoryEffects Effects() const noexcept override { return HistoryEffects::All; }
};

MmsResult PlanKeyStateBlock(MMDApp& app, SharedHistory& history,
        const std::shared_ptr<LegacySceneMemoryView>& view,
        const LegacySceneMemoryEdits::Block& block, std::shared_ptr<HistoryChange>& out, bool ordinary = false) {
    if (block.allocationIndex || !block.changedPointers.empty()) return MMS_E_UNSUPPORTED;
    if (block.sourceIdentity != reinterpret_cast<uintptr_t>(&app.state) || !block.storageType ||
        *block.storageType != typeid(MMDAppState) || block.snapshotCount != 1 ||
        block.elementBytes != sizeof(MMDAppState) || block.sourceCapacityBytes != sizeof(MMDAppState) ||
        block.before.size() != sizeof(MMDAppState) || block.after.size() != sizeof(MMDAppState))
        return MMS_E_STALE;
    const auto layout = view->Layout();
    const size_t base = layout.Offset(0x00018);
    uint64_t mask = 0;
    for (const auto& span : block.changed) {
        const size_t spanEnd = span.offset + span.bytes;
        for (size_t i = 0; i < kKeyStateCount; ++i) {
            const size_t off = base + i * sizeof(int32_t);
            if (span.offset < off + sizeof(int32_t) && spanEnd > off)
                mask |= uint64_t(1) << i;
        }
    }
    if (!mask) return MMS_OK;
    const auto before = LoadKeyStates(block.before, layout);
    const auto after = LoadKeyStates(block.after, layout);
    if (!SameKeyStatesMasked(ReadKeyStates(app), before, mask)) return MMS_E_STALE;
    if (SameKeyStatesMasked(before, after, mask)) return MMS_OK;
    if (!ValidKeyStatesMasked(after, mask)) return MMS_E_ARGUMENT;
    out = std::make_shared<LegacyKeyStateChange>(app, history, before, after, mask, ordinary);
    return MMS_OK;
}

// ---------------------------------------------------------------------------
// Round 16U: 5 MMDMainData UI/fullscreen/warp latch bool flags
// (record_start_request/recordPlaybackStartPending is a Ready() admission gate.)
// ---------------------------------------------------------------------------
using UiLatchValues = std::array<uint8_t, 5>;

std::array<size_t, 5> UiLatchOffsets(LegacyMmdLayout layout) noexcept {
    return {{
        layout.Offset(0x000CC), // view_splitter_drag / sidebarResizeDragging
        layout.Offset(0xA11E4), // fullscreen_active / fullscreenMode
        layout.Offset(0xA16C0), // warp_ignore_y / a06B4
        layout.Offset(0xA16C1), // warp_ignore_x / a06B5
        layout.Offset(0xA16C2), // warp_ignore_x_rect / a06B6
    }};
}

bool UiLatchByte(size_t byte, LegacyMmdLayout layout) noexcept {
    for (size_t off : UiLatchOffsets(layout)) if (byte == off) return true;
    return false;
}

UiLatchValues ReadUiLatch(const MMDApp& app) noexcept {
    const auto& s = app.state;
    return {{
        static_cast<uint8_t>(s.sidebarResizeDragging ? 1u : 0u),
        static_cast<uint8_t>(s.fullscreenMode ? 1u : 0u),
        static_cast<uint8_t>(s.a06B4 ? 1u : 0u),
        static_cast<uint8_t>(s.a06B5 ? 1u : 0u),
        static_cast<uint8_t>(s.a06B6 ? 1u : 0u),
    }};
}

UiLatchValues LoadUiLatch(const std::vector<unsigned char>& bytes, LegacyMmdLayout layout) noexcept {
    const auto offs = UiLatchOffsets(layout);
    return {{bytes[offs[0]], bytes[offs[1]], bytes[offs[2]], bytes[offs[3]], bytes[offs[4]]}};
}

bool SameUiLatchMasked(const UiLatchValues& a, const UiLatchValues& b, uint32_t mask) noexcept {
    for (unsigned i = 0; i < 5; ++i)
        if ((mask & (1u << i)) && a[i] != b[i]) return false;
    return true;
}

bool ValidUiLatchMasked(const UiLatchValues& v, uint32_t mask) noexcept {
    for (unsigned i = 0; i < 5; ++i)
        if ((mask & (1u << i)) && v[i] > 1) return false;
    return true;
}

void WriteUiLatchMasked(MMDApp& app, const UiLatchValues& v, uint32_t mask) noexcept {
    auto& s = app.state;
    if (mask & (1u << 0)) s.sidebarResizeDragging = v[0] != 0;
    if (mask & (1u << 1)) s.fullscreenMode = v[1] != 0;
    if (mask & (1u << 2)) s.a06B4 = v[2] != 0;
    if (mask & (1u << 3)) s.a06B5 = v[3] != 0;
    if (mask & (1u << 4)) s.a06B6 = v[4] != 0;
}

struct LegacyUiLatchChange final : HistoryChange, std::enable_shared_from_this<LegacyUiLatchChange> {
    MMDApp& app;
    SharedHistory& history;
    const DWORD thread = GetCurrentThreadId();
    const uint64_t scene;
    const UiLatchValues before, after;
    const uint32_t mask;
    const bool ordinary;
    uint64_t serial = 1;
    bool applied = false;

    LegacyUiLatchChange(MMDApp& a, SharedHistory& h, UiLatchValues b, UiLatchValues n, uint32_t m, bool normal)
        : app(a), history(h), scene(a.SceneGeneration()), before(b), after(n), mask(m), ordinary(normal) {}

    bool Structure() const noexcept {
        return thread == GetCurrentThreadId() &&
            (ordinary ? NativeHistory(&app) : BoundNativePoseHistory(&app)) == &history &&
            app.SceneGeneration() == scene;
    }
    bool Current() const noexcept {
        return Structure() && SameUiLatchMasked(ReadUiLatch(app), applied ? after : before, mask);
    }
    struct Candidate final : PreparedHistoryChange {
        std::shared_ptr<LegacyUiLatchChange> source;
        const bool forward;
        const uint64_t serial;
        bool consumed = false;
        Candidate(std::shared_ptr<LegacyUiLatchChange> s, bool f)
            : source(std::move(s)), forward(f), serial(source->serial) {}
        bool IsCurrent() const noexcept override {
            return !consumed && source->serial == serial && source->applied != forward &&
                source->Current() && Ready(source->app, true);
        }
        void Publish() noexcept override {
            if (!IsCurrent()) std::terminate();
            consumed = true;
            WriteUiLatchMasked(source->app, forward ? source->after : source->before, source->mask);
            source->applied = forward;
            ++source->serial;
        }
    };
    MmsResult Prepare(bool forward, std::unique_ptr<PreparedHistoryChange>& out) noexcept override {
        out.reset();
        if (applied == forward || !Current() || !Ready(app, true)) return MMS_E_STALE;
        try {
            out = std::make_unique<Candidate>(this->shared_from_this(), forward);
            return MMS_OK;
        } catch (...) { return MMS_E_MEMORY; }
    }
    uint64_t RetainedBytes() const noexcept override { return sizeof(*this); }
    bool RequiresPhysicsReset() const noexcept override { return false; }
    HistoryEffects Effects() const noexcept override { return HistoryEffects::All; }
};

MmsResult PlanUiLatchBlock(MMDApp& app, SharedHistory& history,
        const std::shared_ptr<LegacySceneMemoryView>& view,
        const LegacySceneMemoryEdits::Block& block, std::shared_ptr<HistoryChange>& out, bool ordinary = false) {
    if (block.allocationIndex || !block.changedPointers.empty()) return MMS_E_UNSUPPORTED;
    if (block.sourceIdentity != reinterpret_cast<uintptr_t>(&app.state) || !block.storageType ||
        *block.storageType != typeid(MMDAppState) || block.snapshotCount != 1 ||
        block.elementBytes != sizeof(MMDAppState) || block.sourceCapacityBytes != sizeof(MMDAppState) ||
        block.before.size() != sizeof(MMDAppState) || block.after.size() != sizeof(MMDAppState))
        return MMS_E_STALE;
    const auto layout = view->Layout();
    const auto offs = UiLatchOffsets(layout);
    uint32_t mask = 0;
    for (const auto& span : block.changed) {
        const size_t spanEnd = span.offset + span.bytes;
        for (unsigned i = 0; i < offs.size(); ++i)
            if (span.offset <= offs[i] && offs[i] < spanEnd) mask |= 1u << i;
    }
    if (!mask) return MMS_OK;
    const auto before = LoadUiLatch(block.before, layout);
    const auto after = LoadUiLatch(block.after, layout);
    if (!SameUiLatchMasked(ReadUiLatch(app), before, mask)) return MMS_E_STALE;
    if (SameUiLatchMasked(before, after, mask)) return MMS_OK;
    if (!ValidUiLatchMasked(after, mask)) return MMS_E_ARGUMENT;
    out = std::make_shared<LegacyUiLatchChange>(app, history, before, after, mask, ordinary);
    return MMS_OK;
}
