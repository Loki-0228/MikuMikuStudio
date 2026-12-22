#include "scene_store.hpp"
#include <climits>
#include <numeric>
#include <set>

namespace mikumikustudio::plugins {
namespace {
constexpr uint64_t SceneChannels = 511u | MMS_CHANNEL_DRAW_ORDER;

template<class View, class Row>
bool ValidTimelineBuffers(View* out, Row* rows, uint32_t capacity) {
    const auto metadata = reinterpret_cast<uintptr_t>(out);
    const auto data = reinterpret_cast<uintptr_t>(rows);
    if (!out || metadata > UINTPTR_MAX - sizeof(*out) || (!rows && capacity) ||
        capacity > (UINTPTR_MAX - data) / sizeof(*rows)) return false;
    if (capacity && data < metadata + sizeof(*out) &&
        metadata < data + size_t(capacity) * sizeof(*rows)) return false;
    return out->h.size == sizeof(*out) && out->h.major == 1 && !out->h.minor;
}

template<class View, class A, class B>
bool ValidTimelineBuffers(View* out, A* first, uint32_t n, B* second, uint32_t m) {
    if (!ValidTimelineBuffers(out, first, n) || !ValidTimelineBuffers(out, second, m)) return false;
    const auto a = reinterpret_cast<uintptr_t>(first), b = reinterpret_cast<uintptr_t>(second);
    return !n || !m || a + sizeof(A) * n <= b || b + sizeof(B) * m <= a;
}

bool ValidModelTrackLabels(uint32_t format, uint32_t groups, const std::vector<MmsModelTrackLabelV1>& rows,
                           const std::string& bytes) {
    if (groups > rows.size() || rows.size() > UINT32_MAX || bytes.size() > UINT32_MAX ||
        bytes.find('\0') != std::string::npos) return false;
    const bool stored = format == MMS_TIMELINE_TEXT_STORED;
    // Validate the packed UTF-8 in bulk. Each boundary must also be a
    // character boundary, even for two otherwise valid adjacent slots.
    const auto boundary = [&](size_t pos) { return pos == bytes.size() || (bytes[pos] & 0xc0) != 0x80; };
    const auto validUtf8 = [&](size_t pos, size_t size) {
        return !size || MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data() + pos, int(size), nullptr, 0);
    };
    size_t offset = 0, chunk = 0;
    bool bones = false;
    for (size_t i = 0; i < rows.size(); ++i) {
        const auto& item = rows[i];
        if (i < groups) {
            const auto flags = MMS_TIMELINE_LABEL_EXPANDED | (i == 0 ? MMS_TIMELINE_LABEL_SELECTED : 0u);
            if (item.group != i || (item.flags & ~flags) ||
                (i == 0 && (item.kind != MMS_TIMELINE_BONE || item.index == UINT32_MAX)) ||
                (i == 1 && (item.kind != MMS_TIMELINE_DISPLAY || item.index != UINT32_MAX)) ||
                (i >= 2 && (item.kind != MMS_TIMELINE_GROUP || item.index != i))) return false;
        } else {
            if (item.group < 2 || item.group >= groups || item.index == UINT32_MAX ||
                (item.flags & ~(MMS_TIMELINE_LABEL_MARKED | MMS_TIMELINE_LABEL_SELECTED))) return false;
            if (item.kind == MMS_TIMELINE_BONE) bones = true;
            else if (bones || item.kind != MMS_TIMELINE_MORPH) return false;
        }
        const auto limit = stored ? (i < groups ? 50u : 20u) : MMS_SCENE_NAME_MAX_UTF8_BYTES;
        if (item.offset != offset || item.primaryBytes > limit || item.alternateBytes > limit ||
            uint64_t(item.primaryBytes) + item.alternateBytes > bytes.size() - offset) return false;
        const size_t end = offset + item.primaryBytes + item.alternateBytes;
        if (!stored) {
            if (!boundary(offset + item.primaryBytes) || !boundary(end)) return false;
            if (end - chunk > INT_MAX) {
                if (!validUtf8(chunk, offset - chunk)) return false;
                chunk = offset;
            }
        }
        offset = end;
    }
    return offset == bytes.size() && (stored || validUtf8(chunk, offset - chunk));
}
}
MmsTime Normalize(MmsTime t) {
    if (!t.denominator) throw std::invalid_argument("zero time denominator");
    const uint64_t magnitude = t.numerator < 0 ? uint64_t(-(t.numerator + 1)) + 1 : uint64_t(t.numerator);
    const auto divisor = std::gcd(magnitude, t.denominator);
    const auto reduced = magnitude / divisor;
    if (t.numerator < 0) t.numerator = reduced == (uint64_t(1) << 63) ? INT64_MIN : -int64_t(reduced);
    else t.numerator = int64_t(reduced);
    t.denominator /= divisor; return t;
}
std::shared_ptr<SceneStore::Lease> SceneStore::Find(SceneClient& client, MmsHandle handle) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = leases_.find(handle);
    return it != leases_.end() && it->second->owner == &client ? it->second : nullptr;
}
bool SceneStore::HasLeases(SceneClient& client) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& item : leases_) if (item.second->owner == &client) return true;
    return false;
}
MmsResult SceneStore::Acquire(SceneClient& client, const MmsSceneQueryV1* query, MmsSnapshotV1* out) {
    if (GetCurrentThreadId() != thread_) return MMS_E_THREAD;
    if (client.stopping) return MMS_E_NOT_READY;
    if (acquiring_) return MMS_E_BUSY;
    if (!Valid(query) || !out || (query->flags & ~MMS_SCENE_CURRENT_TIME) || query->stage > MMS_STAGE_LAYER ||
        (query->channels & ~SceneChannels) || (query->stage == MMS_STAGE_LAYER ? Empty(query->layerId) : !Empty(query->layerId))) return MMS_E_ARGUMENT;
    const bool currentTime = (query->flags & MMS_SCENE_CURRENT_TIME) != 0;
    const auto time = currentTime ? MmsTime{} : Normalize(query->time);
    const auto& span = query->objects;
    if (span.count && (!span.data || span.count > 65536 || span.recordVersion != 1 ||
        span.stride < sizeof(MmsObjectRef) || span.stride > 65536 || span.count > SIZE_MAX / span.stride)) return MMS_E_ARGUMENT;
    acquiring_ = true;
    struct Guard { bool& value; ~Guard() { value = false; } } guard{acquiring_};
    std::shared_ptr<const SceneData> data;
    auto result = capture_(*query, data);
    if (result != MMS_OK) return result;
    if (!data || data->stage != query->stage || !Same(data->layer, query->layerId)) return MMS_E_FAILED;
    const auto publishedTime = Normalize(data->time);
    if (!currentTime && (time.numerator != publishedTime.numerator || time.denominator != publishedTime.denominator)) return MMS_E_NOT_READY;
    if ((query->channels & data->supported) != query->channels) return MMS_E_UNSUPPORTED;
    auto lease = std::make_shared<Lease>(); lease->owner = &client; lease->data = std::move(data); lease->channels = query->channels;
    std::set<MmsId, IdLess> requested;
    if (span.count) for (size_t n = 0; n < span.count; ++n) {
        MmsObjectRef object; std::memcpy(&object, static_cast<const unsigned char*>(span.data) + n * span.stride, sizeof(object));
        if (Empty(object.id) || !object.generation || !requested.insert(object.id).second) return MMS_E_ARGUMENT;
        auto it = std::find_if(lease->data->objects.begin(), lease->data->objects.end(), [&](const auto& record) { return Same(record.object.object.id, object.id); });
        if (it == lease->data->objects.end()) return known_ && known_(object.id) ? MMS_E_STALE : MMS_E_NOT_FOUND;
        if (!Same(it->object.object, object)) return MMS_E_STALE;
    }
    for (const auto& record : lease->data->objects)
        if (!span.count || requested.count(record.object.object.id)) lease->objects.push_back(record.object);
    std::lock_guard<std::mutex> lock(mutex_);
    if (leases_.size() >= 4096) return MMS_E_BUSY;
    const auto handle = next_++;
    leases_.emplace(handle, lease);
    if (lease->data->publication) lease->data->publication->Commit();
    *out = {Header<MmsSnapshotV1>(), handle, lease->data->revision, lease->data->structure, lease->data->pose};
    return MMS_OK;
}
MmsResult SceneStore::Bind(SceneClient& client) {
    SceneStore* expected = nullptr;
    if (!client.store.compare_exchange_strong(expected, this, std::memory_order_acq_rel) && expected != this)
        return MMS_E_CONFLICT;
    return MMS_OK;
}

MmsResult SceneStore::TimelineApi(SceneClient& client, MmsTimelineApiV1& out) {
    if (!live_.timeline || !live_.accessoryTracks || !live_.modelTracks || !live_.modelTrackLabels)
        return MMS_E_NOT_FOUND;
    if (client.stopping) return MMS_E_NOT_READY;
    if (GetCurrentThreadId() != thread_) return MMS_E_THREAD;
    if (auto result = Bind(client)) return result;
    out = {Header<MmsTimelineApiV1>(), &client,
        [](void* context, MmsTimelineViewV1* view, MmsTimelineKeyV1* keys, uint32_t capacity) {
            return Boundary([&]() -> MmsResult {
                if (!context) return MMS_E_ARGUMENT;
                auto& client = *static_cast<SceneClient*>(context);
                auto* store = client.store.load(std::memory_order_acquire);
                return store ? store->ReadTimeline(client, view, keys, capacity) : MMS_E_NOT_READY;
            });
        },
        [](void* context, MmsAccessoryTracksV1* out, MmsAccessoryTrackV1* tracks, uint32_t capacity) {
            return Boundary([&]() -> MmsResult {
                if (!context) return MMS_E_ARGUMENT;
                auto& client = *static_cast<SceneClient*>(context);
                auto* store = client.store.load(std::memory_order_acquire);
                return store ? store->ReadAccessoryTracks(client, out, tracks, capacity) : MMS_E_NOT_READY;
            });
        },
        [](void* context, MmsModelTracksV1* out, MmsModelTrackV1* tracks, uint32_t capacity,
           MmsModelTimelineKeyV1* keys, uint32_t keyCapacity) {
            return Boundary([&]() -> MmsResult {
                if (!context) return MMS_E_ARGUMENT;
                auto& client = *static_cast<SceneClient*>(context);
                auto* store = client.store.load(std::memory_order_acquire);
                return store ? store->ReadModelTracks(client, out, tracks, capacity, keys, keyCapacity) : MMS_E_NOT_READY;
            });
        },
        [](void* context, MmsModelTrackLabelsV1* out, MmsModelTrackLabelV1* labels, uint32_t capacity,
           char* text, uint32_t textCapacity) {
            return Boundary([&]() -> MmsResult {
                if (!context) return MMS_E_ARGUMENT;
                auto& client = *static_cast<SceneClient*>(context);
                auto* store = client.store.load(std::memory_order_acquire);
                return store ? store->ReadModelTrackLabels(client, out, labels, capacity, text, textCapacity)
                             : MMS_E_NOT_READY;
            });
        }};
    return MMS_OK;
}

MmsResult SceneStore::ReadModelTracks(SceneClient& client, MmsModelTracksV1* out, MmsModelTrackV1* tracks,
                                     uint32_t capacity, MmsModelTimelineKeyV1* keys, uint32_t keyCapacity) {
    if (client.stopping) return MMS_E_NOT_READY;
    if (GetCurrentThreadId() != thread_) return MMS_E_THREAD;
    if (acquiring_) return MMS_E_BUSY;
    if (!ValidTimelineBuffers(out, tracks, capacity, keys, keyCapacity)) return MMS_E_ARGUMENT;

    acquiring_ = true;
    struct Guard { bool& busy; ~Guard() { busy = false; } } guard{acquiring_};
    MmsModelTracksV1 sample{Header<MmsModelTracksV1>()};
    sample.view.h = Header<MmsTimelineViewV1>();
    std::vector<MmsModelTrackV1> rows;
    std::vector<MmsModelTimelineKeyV1> points;
    if (auto r = live_.modelTracks(sample, tracks ? &rows : nullptr, keys ? &points : nullptr)) return r;
    if (client.stopping || client.store.load(std::memory_order_acquire) != this) return MMS_E_NOT_READY;
    auto& view = sample.view;
    constexpr auto drag = MMS_TIMELINE_DRAG_EXISTING | MMS_TIMELINE_DRAG_NEW;
    if (!Valid(&sample) || sample.h.size != sizeof(sample) || !Valid(&view) || view.h.size != sizeof(view) ||
        Empty(sample.object.id) || !sample.object.generation || view.modelSlot >= 255 || view.listScroll < 0 ||
        (view.globalRowMask & ~MMS_TIMELINE_GLOBAL_ROW_MASK) ||
        (view.flags & ~(MMS_TIMELINE_MARQUEE | drag)) || (view.flags & drag) == drag ||
        (view.previewDelta && !(view.flags & drag)) || sample.groupCount > sample.count ||
        (tracks && rows.size() != sample.count) || points.size() > UINT32_MAX) return MMS_E_FAILED;
    const auto validIndex = [&](uint32_t kind, uint32_t index) {
        return kind == MMS_TIMELINE_BONE ? index < sample.boneCount :
               kind == MMS_TIMELINE_MORPH ? index < sample.morphCount :
               kind == MMS_TIMELINE_DISPLAY && index == UINT32_MAX;
    };
    bool facial = false, boneMembers = false;
    for (uint32_t i = 0; i < rows.size(); ++i) {
        const auto& row = rows[i];
        if (row.group >= sample.groupCount || (row.row != UINT32_MAX && row.row >= 200) ||
            (row.flags & ~(MMS_TIMELINE_COLLAPSED | MMS_TIMELINE_TRACK_FACIAL))) return MMS_E_FAILED;
        if (i < sample.groupCount && i >= 2) {
            if (row.kind != MMS_TIMELINE_GROUP || row.group != i || row.index != i) return MMS_E_FAILED;
            if (row.flags & MMS_TIMELINE_TRACK_FACIAL) {
                if (facial) return MMS_E_FAILED;
                facial = true;
            }
        } else if (!validIndex(row.kind, row.index) || (row.flags & MMS_TIMELINE_TRACK_FACIAL) ||
                   (i == 0 && (row.kind != MMS_TIMELINE_BONE || row.group || row.row || row.flags)) ||
                   (i == 1 && (row.kind != MMS_TIMELINE_DISPLAY || row.group != 1 || row.flags)) ||
                   (i >= 2 && (row.kind == MMS_TIMELINE_DISPLAY || row.group < 2))) return MMS_E_FAILED;
        if (i >= sample.groupCount) {
            const auto& parent = rows[row.group];
            if (row.flags != (parent.flags & MMS_TIMELINE_COLLAPSED) ||
                (row.flags && row.row != parent.row) ||
                (boneMembers && row.kind == MMS_TIMELINE_MORPH)) return MMS_E_FAILED;
            if (row.kind == MMS_TIMELINE_BONE) boneMembers = true;
        }
    }
    for (const auto& key : points) {
        if (!validIndex(key.kind, key.index) || (key.frame < 0) != (key.slot == UINT32_MAX) ||
            (key.flags && key.flags != MMS_TIMELINE_SELECTED &&
             !(key.frame < 0 && key.kind == MMS_TIMELINE_DISPLAY && key.flags == MMS_TIMELINE_KEY_PARTIAL)))
            return MMS_E_FAILED;
    }
    view.keyCount = static_cast<uint32_t>(points.size());
    if ((tracks && sample.count > capacity) || view.keyCount > keyCapacity) {
        out->count = sample.count;
        out->view.keyCount = view.keyCount;
        return MMS_E_MEMORY;
    }
    if (!rows.empty()) std::memcpy(tracks, rows.data(), sizeof(*tracks) * rows.size());
    if (!points.empty()) std::memcpy(keys, points.data(), sizeof(*keys) * points.size());
    *out = sample;
    return MMS_OK;
}

MmsResult SceneStore::ReadModelTrackLabels(SceneClient& client, MmsModelTrackLabelsV1* out,
                                           MmsModelTrackLabelV1* labels, uint32_t capacity,
                                           char* text, uint32_t textCapacity) {
    if (client.stopping) return MMS_E_NOT_READY;
    if (GetCurrentThreadId() != thread_) return MMS_E_THREAD;
    if (acquiring_) return MMS_E_BUSY;
    if (!ValidTimelineBuffers(out, labels, capacity, text, textCapacity) || (!labels != !text) ||
        Empty(out->object.id) || !out->object.generation ||
        (out->format != MMS_TIMELINE_TEXT_UTF8 && out->format != MMS_TIMELINE_TEXT_STORED)) return MMS_E_ARGUMENT;

    acquiring_ = true;
    struct Guard { bool& busy; ~Guard() { busy = false; } } guard{acquiring_};
    const MmsModelTrackLabelsV1 request{out->h, out->object, out->rowsRevision, out->format};
    uint32_t groups = 0;
    std::vector<MmsModelTrackLabelV1> rows;
    std::string bytes;
    if (auto r = live_.modelTrackLabels(request, groups, rows, bytes)) return r;
    if (client.stopping || client.store.load(std::memory_order_acquire) != this) return MMS_E_NOT_READY;
    if (!ValidModelTrackLabels(request.format, groups, rows, bytes)) return MMS_E_FAILED;
    out->count = static_cast<uint32_t>(rows.size());
    out->byteCount = static_cast<uint32_t>(bytes.size());
    if (labels) {
        if (rows.size() > capacity || bytes.size() > textCapacity) return MMS_E_MEMORY;
        if (!rows.empty()) std::memcpy(labels, rows.data(), sizeof(*labels) * rows.size());
        if (!bytes.empty()) std::memcpy(text, bytes.data(), bytes.size());
    }
    out->groupCount = groups;
    return MMS_OK;
}

MmsResult SceneStore::ReadTimeline(SceneClient& client, MmsTimelineViewV1* out,
                                   MmsTimelineKeyV1* keys, uint32_t capacity) {
    if (client.stopping) return MMS_E_NOT_READY;
    if (GetCurrentThreadId() != thread_) return MMS_E_THREAD;
    if (acquiring_) return MMS_E_BUSY;
    if (!ValidTimelineBuffers(out, keys, capacity)) return MMS_E_ARGUMENT;

    acquiring_ = true;
    struct Guard { bool& busy; ~Guard() { busy = false; } } guard{acquiring_};
    MmsTimelineViewV1 view{Header<MmsTimelineViewV1>()};
    std::vector<MmsTimelineKeyV1> rows;
    if (auto result = live_.timeline(view, keys ? &rows : nullptr)) return result;
    if (client.stopping || client.store.load(std::memory_order_acquire) != this) return MMS_E_NOT_READY;
    constexpr auto drag = MMS_TIMELINE_DRAG_EXISTING | MMS_TIMELINE_DRAG_NEW;
    if (!Valid(&view) || view.h.size != sizeof(view) || (view.globalRowMask & ~MMS_TIMELINE_GLOBAL_ROW_MASK) ||
        (view.flags & ~(MMS_TIMELINE_MARQUEE | drag)) || (view.flags & drag) == drag ||
        rows.size() > UINT32_MAX) return MMS_E_FAILED;
    view.keyCount = static_cast<uint32_t>(rows.size());
    if (view.keyCount > capacity) {
        // The required count is the sole published field on a short buffer.
        out->keyCount = view.keyCount;
        return MMS_E_MEMORY;
    }
    if (!rows.empty()) std::memcpy(keys, rows.data(), rows.size() * sizeof(*keys));
    *out = view;
    return MMS_OK;
}

MmsResult SceneStore::ReadAccessoryTracks(SceneClient& client, MmsAccessoryTracksV1* out,
                                          MmsAccessoryTrackV1* tracks, uint32_t capacity) {
    if (client.stopping) return MMS_E_NOT_READY;
    if (GetCurrentThreadId() != thread_) return MMS_E_THREAD;
    if (acquiring_) return MMS_E_BUSY;
    if (!ValidTimelineBuffers(out, tracks, capacity)) return MMS_E_ARGUMENT;

    acquiring_ = true;
    struct Guard { bool& busy; ~Guard() { busy = false; } } guard{acquiring_};
    MmsAccessoryTracksV1 view{Header<MmsAccessoryTracksV1>(), 0, UINT32_MAX};
    constexpr uint32_t slots = 255;
    MmsAccessoryTrackV1 rows[slots];
    if (tracks) std::memset(rows, 0, sizeof(rows));
    if (auto result = live_.accessoryTracks(view, tracks ? rows : nullptr)) return result;
    if (client.stopping || client.store.load(std::memory_order_acquire) != this) return MMS_E_NOT_READY;
    if (!Valid(&view) || view.h.size != sizeof(view) || view.reserved || view.count > slots ||
        (view.selectedSlot != UINT32_MAX && (!view.count || view.selectedSlot >= slots)) ||
        view.listScroll < 0 || uint32_t(view.listScroll) >= (std::max)(1u, view.count)) return MMS_E_FAILED;

    if (tracks) {
        // Validate the whole sample before publishing either output, including
        // the count returned to a caller that supplied a short buffer.
        bool seen[slots]{};
        for (uint32_t i = 0; i < view.count; ++i) {
            const auto& row = rows[i];
            if (Empty(row.object.id) || !row.object.generation || row.ownerSlot >= slots ||
                seen[row.ownerSlot] || row.order >= slots ||
                (row.flags & ~(MMS_TIMELINE_ACCESSORY_SELECTED | MMS_TIMELINE_ACCESSORY_ACTIVE)))
                return MMS_E_FAILED;
            if (i && (row.order < rows[i-1].order ||
                      (row.order == rows[i-1].order && row.ownerSlot < rows[i-1].ownerSlot)))
                return MMS_E_FAILED;
            seen[row.ownerSlot] = true;
        }
        if (view.selectedSlot != UINT32_MAX && !seen[view.selectedSlot]) return MMS_E_FAILED;
        if (view.count > capacity) {
            out->count = view.count;
            return MMS_E_MEMORY;
        }
        if (view.count) std::memcpy(tracks, rows, view.count * sizeof(*tracks));
    }
    *out = view;
    return MMS_OK;
}

MmsResult SceneStore::Api(SceneClient& client, MmsSceneApiV1& out) {
    if (auto result = Bind(client)) return result;
    MmsSceneApiV1 api{}; api.h = Header<MmsSceneApiV1>(); api.context = &client;
    api.acquire = [](void* p, const MmsSceneQueryV1* q, MmsSnapshotV1* out) { return Boundary([&] { auto& c = *static_cast<SceneClient*>(p); auto* s=c.store.load(std::memory_order_acquire); return s ? s->Acquire(c, q, out) : MMS_E_NOT_READY; }); };
    api.release = [](void* p, MmsHandle h) {
        auto& c = *static_cast<SceneClient*>(p); auto* s=c.store.load(std::memory_order_acquire); if (!s) return;
        std::lock_guard<std::mutex> lock(s->mutex_);
        auto it = s->leases_.find(h); if (it != s->leases_.end() && it->second->owner == &c) s->leases_.erase(it);
    };
    api.objects = [](void* p, MmsHandle h, MmsSpan* out) { return Boundary([&]() -> MmsResult {
        auto& c = *static_cast<SceneClient*>(p); if (!out) return MMS_E_ARGUMENT;
        auto* s=c.store.load(std::memory_order_acquire); if (!s) return MMS_E_NOT_READY;
        auto lease = s->Find(c, h); if (!lease) return MMS_E_STALE;
        *out = {lease->objects.data(), lease->objects.size(), sizeof(MmsObjectV1), 1}; return MMS_OK;
    }); };
    api.readChannel = [](void* p, MmsHandle h, MmsObjectRef object, uint32_t channel, MmsSpan* out) { return Boundary([&]() -> MmsResult {
        auto& c = *static_cast<SceneClient*>(p);
        if (!out || !channel || (channel & (channel - 1)) || (channel & ~SceneChannels)) return MMS_E_ARGUMENT;
        auto* s=c.store.load(std::memory_order_acquire); if (!s) return MMS_E_NOT_READY;
        auto lease = s->Find(c, h); if (!lease) return MMS_E_STALE;
        return Read(*lease, object, channel, *out);
    }); };
    if (texture_ && client.textureImages.createCpu && client.textureImages.release &&
        client.textureImages.getCapabilities) {
        api.acquireTextureImage = [](void* context, MmsHandle snapshot, MmsObjectRef object, MmsId texture, MmsHandle* image) {
            return Boundary([&]() -> MmsResult {
                auto& client = *static_cast<SceneClient*>(context);
                auto* store = client.store.load(std::memory_order_acquire);
                return store ? store->AcquireTextureImage(client, snapshot, object, texture, image) : MMS_E_NOT_READY;
            });
        };
    }
    if (editorFlags_) {
        api.readEditorFlags = [](void* context, MmsSceneEditorFlagsV1* out) {
            return Boundary([&]() -> MmsResult {
                if (!context || !Valid(out)) return MMS_E_ARGUMENT;
                auto& client = *static_cast<SceneClient*>(context);
                auto* store = client.store.load(std::memory_order_acquire);
                if (!store || client.stopping) return MMS_E_NOT_READY;
                if (GetCurrentThreadId() != store->thread_) return MMS_E_THREAD;
                MmsSceneEditorFlagsV1 flags{Header<MmsSceneEditorFlagsV1>()};
                if (const auto result = store->editorFlags_(flags)) return result;
                *out = flags;
                return MMS_OK;
            });
        };
    }
    if (live_.describe && live_.read && live_.attachment) {
        api.describeLiveObjects = [](void* context, MmsSceneObjectListV1* out) {
            return Boundary([&]() -> MmsResult {
                if (!context) return MMS_E_ARGUMENT;
                auto& client = *static_cast<SceneClient*>(context);
                auto* store = client.store.load(std::memory_order_acquire);
                if (!store || client.stopping) return MMS_E_NOT_READY;
                if (GetCurrentThreadId() != store->thread_) return MMS_E_THREAD;
                if (!Valid(out)) return MMS_E_ARGUMENT;
                MmsSceneObjectListV1 value{Header<MmsSceneObjectListV1>()};
                if (const auto result = store->live_.describe(value)) return result;
                if (client.stopping || client.store.load(std::memory_order_acquire) != store) return MMS_E_NOT_READY;
                if (!Valid(&value) || !value.revision) return MMS_E_FAILED;
                *out = value;
                return MMS_OK;
            });
        };
        api.readLiveObjects = [](void* context, uint64_t revision, uint32_t kind,
                                 uint32_t first, uint32_t count, MmsSceneLiveObjectV1* out) {
            return Boundary([&]() -> MmsResult {
                if (!context) return MMS_E_ARGUMENT;
                auto& client = *static_cast<SceneClient*>(context);
                auto* store = client.store.load(std::memory_order_acquire);
                if (!store || client.stopping) return MMS_E_NOT_READY;
                if (GetCurrentThreadId() != store->thread_) return MMS_E_THREAD;
                if (!revision || (kind != MMS_OBJECT_MODEL && kind != MMS_OBJECT_ACCESSORY) ||
                    (count && !out) || first > UINT32_MAX - count) return MMS_E_ARGUMENT;
                // The provider owns the immutable cached rows and performs all
                // fallible validation before its single output publication.
                return store->live_.read(revision, kind, first, count, out);
            });
        };
        api.readAccessoryAttachment = [](void* context, MmsObjectRef object, MmsSceneAttachmentV1* out) {
            return Boundary([&]() -> MmsResult {
                if (!context) return MMS_E_ARGUMENT;
                auto& client = *static_cast<SceneClient*>(context);
                auto* store = client.store.load(std::memory_order_acquire);
                if (!store || client.stopping) return MMS_E_NOT_READY;
                if (GetCurrentThreadId() != store->thread_) return MMS_E_THREAD;
                if (!Valid(out) || Empty(object.id) || !object.generation) return MMS_E_ARGUMENT;
                MmsSceneAttachmentV1 value{Header<MmsSceneAttachmentV1>(), {}, {}, UINT32_MAX, 0};
                if (const auto result = store->live_.attachment(object, value)) return result;
                if (client.stopping || client.store.load(std::memory_order_acquire) != store) return MMS_E_NOT_READY;
                if (!Valid(&value) || value.reserved) return MMS_E_FAILED;
                if (Empty(value.parentObject.id)) {
                    if (value.parentObject.generation || !Empty(value.parentBone) || value.parentBoneIndex != UINT32_MAX)
                        return MMS_E_FAILED;
                } else if (!value.parentObject.generation || Empty(value.parentBone) || value.parentBoneIndex == UINT32_MAX)
                    return MMS_E_FAILED;
                *out = value;
                return MMS_OK;
            });
        };
    }
    if (live_.revisions) {
        api.queryRevisions = [](void* context, MmsObjectRef object, uint32_t kind, uint32_t slot,
                                MmsSceneRevisionsV1* out) {
            return Boundary([&]() -> MmsResult {
                if (!context) return MMS_E_ARGUMENT;
                auto& client = *static_cast<SceneClient*>(context);
                auto* store = client.store.load(std::memory_order_acquire);
                if (!store || client.stopping) return MMS_E_NOT_READY;
                if (GetCurrentThreadId() != store->thread_) return MMS_E_THREAD;
                if (store->acquiring_) return MMS_E_BUSY;
                if (!out || out->h.size != sizeof(*out) || out->h.major != 1 || out->h.minor ||
                    Empty(object.id) || !object.generation || slot >= 255 ||
                    (kind != MMS_OBJECT_MODEL && kind != MMS_OBJECT_ACCESSORY)) return MMS_E_ARGUMENT;
                store->acquiring_ = true;
                struct Guard { bool& busy; ~Guard() { busy = false; } } guard{store->acquiring_};
                MmsSceneRevisionsV1 value{Header<MmsSceneRevisionsV1>()};
                if (auto status = store->live_.revisions(object, kind, slot, value)) return status;
                if (client.stopping || client.store.load(std::memory_order_acquire) != store) return MMS_E_NOT_READY;
                if (value.h.size != sizeof(value) || value.h.major != 1 || value.h.minor ||
                    (value.observedChannels & ~SceneChannels) || (value.dirtyChannels & ~value.observedChannels) ||
                    !value.structureRevision || !value.meshRevision || !value.materialRevision || !value.poseRevision)
                    return MMS_E_FAILED;
                *out = value;
                return MMS_OK;
            });
        };
    }
    if (live_.name) {
        api.readName = [](void* context, const MmsSceneNameQueryV1* query,
                          MmsSceneNameInfoV1* info, char* utf8, uint64_t capacity) {
            return Boundary([&]() -> MmsResult {
                if (!context) return MMS_E_ARGUMENT;
                auto& client = *static_cast<SceneClient*>(context);
                auto* store = client.store.load(std::memory_order_acquire);
                return store ? store->ReadName(client, query, info, utf8, capacity) : MMS_E_NOT_READY;
            });
        };
    }
    if (live_.path) {
        api.readSourcePath = [](void* context, MmsObjectRef object,
                                MmsSceneSourcePathInfoV1* info, char* utf8, uint64_t capacity) {
            return Boundary([&]() -> MmsResult {
                if (!context) return MMS_E_ARGUMENT;
                auto& client = *static_cast<SceneClient*>(context);
                auto* store = client.store.load(std::memory_order_acquire);
                return store ? store->ReadSourcePath(client, object, info, utf8, capacity) : MMS_E_NOT_READY;
            });
        };
    }
    out = api; return MMS_OK;
}

MmsResult SceneStore::ReadName(SceneClient& client, const MmsSceneNameQueryV1* query,
                              MmsSceneNameInfoV1* out, char* utf8, uint64_t capacity) {
    if (client.stopping || client.store.load(std::memory_order_acquire) != this) return MMS_E_NOT_READY;
    if (GetCurrentThreadId() != thread_) return MMS_E_THREAD;
    if (naming_) return MMS_E_BUSY;
    if (!query || !out) return MMS_E_ARGUMENT;
    const auto request = *query;
    const auto exact = [](MmsHeader h, uint32_t size) {
        return h.size == size && h.major == 1 && h.minor == 0;
    };
    if (!exact(request.h, sizeof(request)) || !exact(out->h, sizeof(*out)) ||
        Empty(request.object.id) || !request.object.generation ||
        request.kind > MMS_SCENE_NAME_RENDER_MATERIAL || request.language > MMS_SCENE_NAME_UI ||
        request.form > MMS_SCENE_NAME_DISPLAY || (request.kind == MMS_SCENE_NAME_OBJECT && request.index) ||
        (!utf8 && capacity)) return MMS_E_ARGUMENT;
    if (utf8 && !capacity) return MMS_E_MEMORY;
    if (request.kind == MMS_SCENE_NAME_RENDER_MATERIAL && !Empty(request.expectedElement))
        return MMS_E_UNSUPPORTED;
    naming_ = true;
    struct Guard { bool& value; ~Guard() { value = false; } } guard{naming_};
    MmsSceneNameInfoV1 value{Header<MmsSceneNameInfoV1>()};
    std::string text;
    MmsResult result = MMS_E_FAILED;
    try { result = live_.name(request, value, text); }
    catch (const std::bad_alloc&) { return MMS_E_MEMORY; }
    catch (...) { return MMS_E_FAILED; }
    if (result != MMS_OK) return result;
    if (client.stopping || client.store.load(std::memory_order_acquire) != this) return MMS_E_NOT_READY;
    if (!exact(value.h, sizeof(value)) || value.utf8Bytes != text.size()) return MMS_E_FAILED;
    if (request.kind == MMS_SCENE_NAME_RENDER_MATERIAL) {
        if (!Empty(value.element)) return MMS_E_FAILED;
    } else if (Empty(value.element) ||
        (request.kind == MMS_SCENE_NAME_OBJECT && !Same(value.element, request.object.id))) return MMS_E_FAILED;
    if (!Empty(request.expectedElement) && !Same(value.element, request.expectedElement)) return MMS_E_STALE;
    if (text.size() > MMS_SCENE_NAME_MAX_UTF8_BYTES) return MMS_E_MEMORY;
    if (text.find('\0') != std::string::npos || (!text.empty() &&
        !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), int(text.size()), nullptr, 0)))
        return MMS_E_FAILED;
    if (utf8) {
        if (capacity <= text.size()) return MMS_E_MEMORY;
        const auto start = reinterpret_cast<uintptr_t>(utf8), metadata = reinterpret_cast<uintptr_t>(out);
        const auto bytes = text.size() + 1;
        if (start > UINTPTR_MAX - bytes || metadata > UINTPTR_MAX - sizeof(*out) ||
            (start < metadata + sizeof(*out) && metadata < start + bytes)) return MMS_E_ARGUMENT;
        std::memcpy(utf8, text.c_str(), bytes);
    }
    *out = value;
    return MMS_OK;
}

MmsResult SceneStore::ReadSourcePath(SceneClient& client, MmsObjectRef object,
                                    MmsSceneSourcePathInfoV1* out, char* utf8, uint64_t capacity) {
    if (client.stopping || client.store.load(std::memory_order_acquire) != this) return MMS_E_NOT_READY;
    if (GetCurrentThreadId() != thread_) return MMS_E_THREAD;
    if (naming_) return MMS_E_BUSY;
    const auto metadata = reinterpret_cast<uintptr_t>(out);
    if (!out || metadata > UINTPTR_MAX - sizeof(*out) || Empty(object.id) || !object.generation ||
        (!utf8 && capacity)) return MMS_E_ARGUMENT;
    const auto header = out->h;
    if (header.size != sizeof(*out) || header.major != 1 || header.minor != 0) return MMS_E_ARGUMENT;
    if (utf8 && !capacity) return MMS_E_MEMORY;
    naming_ = true;
    struct Guard { bool& value; ~Guard() { value = false; } } guard{naming_};
    std::string text;
    MmsResult result = MMS_E_FAILED;
    try { result = live_.path(object, text); }
    catch (const std::bad_alloc&) { return MMS_E_MEMORY; }
    catch (...) { return MMS_E_FAILED; }
    if (result != MMS_OK) return result;
    if (client.stopping || client.store.load(std::memory_order_acquire) != this) return MMS_E_NOT_READY;
    if (text.size() > MMS_SCENE_SOURCE_PATH_MAX_UTF8_BYTES) return MMS_E_MEMORY;
    if (text.find('\0') != std::string::npos || (!text.empty() &&
        !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), int(text.size()), nullptr, 0)))
        return MMS_E_FAILED;
    const MmsSceneSourcePathInfoV1 value{Header<MmsSceneSourcePathInfoV1>(), uint64_t(text.size())};
    if (utf8) {
        if (capacity <= text.size()) return MMS_E_MEMORY;
        const auto start = reinterpret_cast<uintptr_t>(utf8);
        const auto bytes = text.size() + 1;
        if (start > UINTPTR_MAX - bytes ||
            (start < metadata + sizeof(*out) && metadata < start + bytes)) return MMS_E_ARGUMENT;
        std::memcpy(utf8, text.c_str(), bytes);
    }
    *out = value;
    return MMS_OK;
}

MmsResult SceneStore::Read(const Lease& lease, MmsObjectRef object, uint32_t channel, MmsSpan& out) {
    if (!(lease.channels & channel)) return MMS_E_NOT_READY;
    auto selected = std::find_if(lease.objects.begin(), lease.objects.end(),
        [&](const auto& row) { return Same(row.object.id, object.id); });
    if (selected == lease.objects.end()) return MMS_E_NOT_FOUND;
    if (!Same(selected->object, object)) return MMS_E_STALE;
    auto record = std::find_if(lease.data->objects.begin(), lease.data->objects.end(),
        [&](const auto& row) { return Same(row.object.object, object); });
    auto value = record->values.find(channel);
    if (value == record->values.end()) return MMS_E_UNSUPPORTED;
    out = value->second;
    return MMS_OK;
}

MmsResult SceneStore::AcquireTextureImage(SceneClient& client, MmsHandle snapshot, MmsObjectRef object,
                                         MmsId texture, MmsHandle* out) {
    if (GetCurrentThreadId() != thread_) return MMS_E_THREAD;
    if (client.stopping) return MMS_E_NOT_READY;
    if (!out || Empty(texture)) return MMS_E_ARGUMENT;
    auto lease = Find(client, snapshot);
    if (!lease) return MMS_E_STALE;
    if (lease->data->stage != MMS_STAGE_BIND) return MMS_E_UNSUPPORTED;
    MmsSpan rows{};
    if (const auto status = Read(*lease, object, MMS_CHANNEL_TEXTURES, rows)) return status;
    if (!rows.count) return MMS_E_NOT_FOUND;
    if (!rows.data || rows.stride != sizeof(MmsTextureV1) || rows.recordVersion != 1) return MMS_E_FAILED;
    const auto* first = static_cast<const MmsTextureV1*>(rows.data);
    const auto* last = first + rows.count;
    const auto* match = std::find_if(first, last, [&](const auto& row) { return Same(row.id, texture); });
    if (match == last) return MMS_E_NOT_FOUND;
    if (lease->data->virtualTextures.count(texture)) return MMS_E_UNSUPPORTED;
    MmsHandle image = 0;
    const auto result = Boundary([&] { return texture_(lease->data->sceneGeneration, *match, client.textureImages, &image); });
    if (result != MMS_OK) {
        if (image) client.textureImages.release(client.textureImages.context, image);
        return result;
    }
    if (!image) return MMS_E_FAILED;
    *out = image;
    return MMS_OK;
}
}
