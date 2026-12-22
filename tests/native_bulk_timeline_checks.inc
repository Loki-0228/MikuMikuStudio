// Opt-in pressure test for the ordinary model timeline. No render or synthetic
// history binding is needed to exercise the real mouse gesture and command 423.
#include <chrono>

namespace bulk_timeline_checks {
using Clock = std::chrono::steady_clock;
namespace nf = negative_frames;

unsigned KeyCount() {
    const char* value = std::getenv("MMS_BULK_TIMELINE_KEYS");
    if (!value) return 300000;
    char* end = nullptr;
    const auto count = std::strtoul(value, &end, 10);
    Check(value != end && !*end && count > 0 && count <= mdl::kBoneKeyCapacityLimit - 16,
        "MMS_BULK_TIMELINE_KEYS must fit the native bone key pool");
    return static_cast<unsigned>(count);
}

void Run() {
    const unsigned count = KeyCount();
    negative_model_delete_target_checks::Fixture f;
    auto& model = *f.first.m;
    auto* app = f.app.get();
    f.firstOrder[0].boneIndex = f.secondOrder[0].boneIndex = -1;
    const auto example = model.boneKeys[2];
    mdl::BoneKeyPoolDestroy(model.boneKeys);
    model.boneKeys = mdl::BoneKeyPoolCreate(count + 2);
    model.boneKeys[0].rotation[3] = model.boneKeys[1].rotation[3] = 1;
    model.boneKeys[0].next = 2;
    for (unsigned i = 0; i < count; ++i) {
        auto& key = model.boneKeys[i + 2];
        key = example;
        key.frame = i + 1;
        key.previous = i ? i + 1 : 0;
        key.next = i + 1 == count ? 0 : i + 3;
        key.position[0] = float(i % 97);
        key.allocated = 1;
    }
    app->CurrentFrame() = 1;
    app->state.lastRegisteredFrame = model.maxFrame = count;
    model.searchCursor = 2;
    struct Runtime { ~Runtime() { plugins::Shutdown(); } } runtime;
    plugins::Initialize(app);
    auto* history = plugins::NativeHistory(app);
    Check(history && !plugins::BoundNativePoseHistory(app) && !history->UndoCount(),
        "bulk timeline uses the ordinary native history");
    std::printf("BULK_TIMELINE selected=%u pool=%zu budget=%llu\n", count,
        mdl::BoneKeyCapacity(model.boneKeys), static_cast<unsigned long long>(history->MaxBytes()));

    const auto matches = [&](unsigned offset, bool deleted = false) {
        const auto* keys = model.boneKeys;
        if (keys[0].frame || keys[1].frame || keys[1].next || keys[0].next != (deleted ? 0u : 2u)) return false;
        for (unsigned i = 0; i < count; ++i) {
            const auto& key = keys[i + 2];
            if (deleted) {
                if (key.frame || key.allocated) return false;
            } else if (key.frame != i + 1 + offset || key.allocated != 1 ||
                key.previous != (i ? i + 1 : 0) || key.next != (i + 1 == count ? 0 : i + 3) ||
                key.position[0] != float(i % 97) ||
                std::memcmp(key.interpolation, example.interpolation, sizeof(key.interpolation))) return false;
        }
        return true;
    };
    auto start = Clock::now();
    const auto elapsed = [&](const char* stage) {
        const double ms = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
        std::printf("BULK_TIMELINE stage=%s ms=%.3f offset=%d undo=%zu redo=%zu\n", stage, ms,
            nf::NativeDragOffset(app), std::size_t(history->UndoCount()), std::size_t(history->RedoCount()));
    };
    const auto command = [&](unsigned id, const char* stage) {
        start = Clock::now();
        CmdControl400(app, app->MainWindow(), static_cast<std::uint16_t>(id), BN_CLICKED);
        elapsed(stage);
    };
    {
        using View = MmsTimelineSelectionV1;
        using Keys = std::vector<MmsSelectionKeyV1>;
        auto service=plugins::CreateTimelineSelectionProvider(*app,[]{return MMS_OK;});
        const auto read=[&](const char* label,unsigned size) {
            View view{{sizeof(View),1,0},1};
            const Keys* keys=nullptr;
            start=Clock::now();
            const auto result=service->Read(view,keys);
            elapsed(label);
            Check(result==MMS_OK && keys && view.keyCount==size && keys->size()==size,
                  "the selection provider returns every marked key independently of the visible grid");
            return view;
        };
        const auto source=read("selection-cold",count);
        read("selection-warmup",count);
        const auto current=read("selection-reuse",count);
        const auto scene=app->SceneRevision();
        Check(source.selectionRevision==current.selectionRevision,"repeated bulk reads observe a stable selection");
        plugins::TimelineSelectionBaseline baseline;
        auto observation=source;
        bool changed=false;
        start=Clock::now();
        Check(service->Observe(observation,baseline,changed)==MMS_OK && changed && baseline.keys.size()==count,
              "initialize one baseline for every observer of a dense timeline");
        elapsed("selection-baseline");
        start=Clock::now();
        Check(service->Observe(observation,baseline,changed)==MMS_OK && !changed,
              "a repeated observation needs no delivery");
        elapsed("selection-unchanged");
        std::unique_ptr<plugins::TimelineSelectionChange> change;
        start=Clock::now();
        Check(service->Prepare(source,MMS_SELECTION_CLEAR,{},nullptr,change)==MMS_OK && change &&
              change->Publish()==MMS_OK,"clear a high density selection in one publication");
        elapsed("selection-clear");
        read("selection-empty",0);
        start=Clock::now();
        change.reset();
        elapsed("selection-rollback");
        Check(matches(0) && read("selection-restored",count).selectionRevision!=source.selectionRevision &&
              app->SceneRevision()==scene && !history->UndoCount() && !history->RedoCount(),
              "bulk rollback restores every mark without scene or journal effects");
        start=Clock::now();
        Check(service->Observe(observation,baseline,changed)==MMS_OK && !changed,
              "a rolled-back dense selection does not notify observers");
        elapsed("selection-rollback-observe");
    }
    if (count >= 300) {
        // A fixed neighbour clamps the whole run. Direct pool changes during
        // a preview must invalidate release even without a revision bump.
        model.boneKeys[count + 1].allocated = 0;
        nf::BeginDrag(app);
        nf::Drag(app, 7);
        Check(!nf::NativeDragOffset(app), "bulk move cannot cross a stationary neighbour");
        nf::CancelDrag(app);
        model.boneKeys[count + 1].allocated = 1;
        nf::BeginDrag(app);
        nf::Drag(app, 7);
        Check(nf::NativeDragOffset(app) == 7, "bulk move starts a private preview");
        model.boneKeys[count].position[1] += 1;
        nf::EndDrag(app);
        model.boneKeys[count].position[1] -= 1;
        Check(matches(0) && !history->UndoCount(), "release refuses a stale drag without publishing any offset");
    }
    start = Clock::now();
    nf::BeginDrag(app);
    elapsed("press");
    start = Clock::now();
    bool preview = nf::BoundDragActive(app);
    for (int offset : {1, 2, 7, 2, 0, -1, 4}) {
        nf::Drag(app, offset);
        preview &= nf::NativeDragOffset(app) == (offset < 0 ? 0 : offset);
    }
    elapsed("preview-7");
    Check(matches(0) && !history->UndoCount(), "bulk preview leaves every key and mark intact");
    start = Clock::now();
    nf::EndDrag(app);
    elapsed("release");
    const bool moved = history->UndoCount() == 1 && matches(4);
    if (!preview || !moved) std::fprintf(stderr, "BULK_TIMELINE preview=%d moved=%d\n", int(preview), int(moved));
    if (moved) {
        command(400, "move-undo");
        Check(matches(0) && history->RedoCount() == 1, "bulk move undo restores frames and marks");
        command(401, "move-redo");
        Check(matches(4) && history->UndoCount() == 1, "bulk move redo restores the exact offset");
    } else {
        Check(matches(0) && !history->UndoCount(), "failed move does not partially publish");
    }
    // Exercise deletion even if the original press-time budget rejected the drag.
    f.Automatic(std::getenv("MMS_BULK_TIMELINE_AUTO") != nullptr);
    const auto moveBytes = history->RetainedBytes();
    command(423, "delete");
    Check(matches(0, true), "button 423 deletes every selected key and preserves both frame-zero heads");
    // A very large second edit may evict the first under the ordinary undo limit.
    const bool evicted = moved && history->UndoCount() == 1 && moveBytes + history->RetainedBytes() > history->MaxBytes();
    Check(history->RetainedBytes() <= history->MaxBytes() && (evicted || history->UndoCount() == (moved ? 2u : 1u)),
        "bulk edits preserve undo records up to the configured byte limit");
    command(400, "delete-undo");
    Check(matches(moved ? 4 : 0) && history->RedoCount() == 1, "bulk delete undo restores all selected keys");
    command(401, "delete-redo");
    Check(matches(0, true) && !history->RedoCount(), "bulk delete redo clears the selected keys");
    Check(preview && moved && app->CurrentFrame() == 1, "bulk preview and release keep one offset and a fixed playhead");
}
}
