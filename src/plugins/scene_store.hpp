#pragma once
#include "common.hpp"
#include <mms/scene.h>
#include <mms/timeline.h>
#include <mms/render_image.h>
#include <atomic>
#include <deque>
#include <map>
#include <mutex>
#include <set>

namespace mikumikustudio::plugins {
struct IdLess { bool operator()(MmsId a, MmsId b) const noexcept { return a.hi < b.hi || (a.hi == b.hi && a.lo < b.lo); } };
inline bool Same(MmsId a, MmsId b) { return a.lo == b.lo && a.hi == b.hi; }
inline bool Empty(MmsId a) { return !a.lo && !a.hi; }
inline bool Same(MmsObjectRef a, MmsObjectRef b) { return Same(a.id, b.id) && a.generation == b.generation; }
MmsTime Normalize(MmsTime);
// Built on the UI thread, frozen before publication, owned through leases.
// No native pointers or callbacks occur in the public records.
struct SceneData {
    // Commit host-side observation state only once the lease is guaranteed.
    // A failed query destroys its candidate without affecting the next read.
    struct Publication {
        virtual ~Publication() = default;
        virtual void Commit() noexcept = 0;
    };
    std::unique_ptr<Publication> publication;
    struct Channels { MmsObjectV1 object{}; std::map<uint32_t, MmsSpan> values; };
    uint32_t stage = 0;
    MmsId layer{};
    MmsTime time{0,1};
    uint64_t revision = 1, structure = 1, pose = 1, supported = 0;
    uint64_t sceneGeneration = 0;
    std::vector<Channels> objects;
    std::set<MmsId, IdLess> virtualTextures;
    std::deque<std::string> strings;
    std::vector<std::shared_ptr<void>> arrays;
    MmsString Keep(std::string value) { strings.push_back(std::move(value)); return Text(strings.back()); }
    template<class T> MmsSpan Keep(std::vector<T> value) {
        auto array = std::make_shared<std::vector<T>>(std::move(value));
        MmsSpan span{array->data(), array->size(), sizeof(T), 1}; arrays.push_back(array); return span;
    }
};
class SceneStore;
// Querying a table may coincide with worker-thread reads/releases. Atomic
// binding removes that pointer race; it does not own or extend either object.
struct SceneClient {
    std::atomic<SceneStore*> store{nullptr};
    std::atomic<bool> stopping{false};
    MmsRenderImageApiV1 textureImages{};
};
// Trusted owner-thread providers. The read callback validates the complete
// range and every record before writing any caller bytes; on every failure,
// including an exception, it leaves the destination unchanged. It must not
// allocate a staging array or dispatch callbacks while copying cached rows.
struct SceneLiveAccess {
    std::function<MmsResult(MmsSceneObjectListV1&)> describe;
    std::function<MmsResult(uint64_t, uint32_t, uint32_t, uint32_t, MmsSceneLiveObjectV1*)> read;
    std::function<MmsResult(MmsObjectRef, MmsSceneAttachmentV1&)> attachment;
    // Unlike cached range reads, names return an owned UTF-8 candidate. The
    // store validates it before publishing either text or metadata.
    std::function<MmsResult(const MmsSceneNameQueryV1&, MmsSceneNameInfoV1&, std::string&)> name;
    // The original source path is independently optional and returned as owned
    // UTF-8. No snapshot or filesystem resolution is needed for this read.
    std::function<MmsResult(MmsObjectRef, std::string&)> path;
    std::function<MmsResult(MmsObjectRef, uint32_t, uint32_t, MmsSceneRevisionsV1&)> revisions;
    // A null vector requests only the current editor viewport. A full
    // capture returns owned key records from the same UI-thread sample.
    std::function<MmsResult(MmsTimelineViewV1&, std::vector<MmsTimelineKeyV1>*)> timeline;
    // Null for metadata, otherwise temporary storage for all 255 slots.
    std::function<MmsResult(MmsAccessoryTracksV1&, MmsAccessoryTrackV1*)> accessoryTracks;
    std::function<MmsResult(MmsModelTracksV1&, std::vector<MmsModelTrackV1>*,
                            std::vector<MmsModelTimelineKeyV1>*)> modelTracks;
    std::function<MmsResult(const MmsModelTrackLabelsV1&, uint32_t& groupCount,
                            std::vector<MmsModelTrackLabelV1>&, std::string&)> modelTrackLabels;
};
class SceneStore {
    struct Lease { SceneClient* owner; std::shared_ptr<const SceneData> data; uint64_t channels; std::vector<MmsObjectV1> objects; };
    DWORD thread_ = GetCurrentThreadId();
    std::mutex mutex_;
    std::map<MmsHandle, std::shared_ptr<Lease>> leases_;
    MmsHandle next_ = 1;
    bool acquiring_ = false;
    bool naming_ = false;
    std::shared_ptr<Lease> Find(SceneClient&, MmsHandle);
    MmsResult Acquire(SceneClient&, const MmsSceneQueryV1*, MmsSnapshotV1*);
    static MmsResult Read(const Lease&, MmsObjectRef, uint32_t channel, MmsSpan&);
    MmsResult AcquireTextureImage(SceneClient&, MmsHandle, MmsObjectRef, MmsId, MmsHandle*);
    MmsResult ReadName(SceneClient&, const MmsSceneNameQueryV1*, MmsSceneNameInfoV1*, char*, uint64_t);
    MmsResult ReadSourcePath(SceneClient&, MmsObjectRef, MmsSceneSourcePathInfoV1*, char*, uint64_t);
public:
    using Capture = std::function<MmsResult(const MmsSceneQueryV1&, std::shared_ptr<const SceneData>&)>;
    using TextureCapture = std::function<MmsResult(uint64_t, const MmsTextureV1&, const MmsRenderImageApiV1&, MmsHandle*)>;
    using EditorFlagCapture = std::function<MmsResult(MmsSceneEditorFlagsV1&)>;
    explicit SceneStore(Capture capture, std::function<bool(MmsId)> known = {}, TextureCapture texture = {},
                        EditorFlagCapture editorFlags = {}, SceneLiveAccess live = {})
        : capture_(std::move(capture)), known_(std::move(known)), texture_(std::move(texture)),
          editorFlags_(std::move(editorFlags)), live_(std::move(live)) {}
    MmsResult Api(SceneClient&, MmsSceneApiV1&);
    MmsResult TimelineApi(SceneClient&, MmsTimelineApiV1&);
    bool HasLeases(SceneClient&);
private:
    MmsResult Bind(SceneClient&);
    MmsResult ReadTimeline(SceneClient&, MmsTimelineViewV1*, MmsTimelineKeyV1*, uint32_t);
    MmsResult ReadAccessoryTracks(SceneClient&, MmsAccessoryTracksV1*, MmsAccessoryTrackV1*, uint32_t);
    MmsResult ReadModelTracks(SceneClient&, MmsModelTracksV1*, MmsModelTrackV1*, uint32_t,
                              MmsModelTimelineKeyV1*, uint32_t);
    MmsResult ReadModelTrackLabels(SceneClient&, MmsModelTrackLabelsV1*, MmsModelTrackLabelV1*, uint32_t,
                                  char*, uint32_t);
    Capture capture_;
    std::function<bool(MmsId)> known_;
    TextureCapture texture_;
    EditorFlagCapture editorFlags_;
    SceneLiveAccess live_;
};
}
