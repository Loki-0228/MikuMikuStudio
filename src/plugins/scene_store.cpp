#include "scene_store.hpp"
#include <numeric>
#include <set>

namespace mikumikustudio::plugins {
namespace { constexpr uint64_t SceneChannels = 511u | MMS_CHANNEL_DRAW_ORDER; }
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
    *out = {Header<MmsSnapshotV1>(), handle, lease->data->revision, lease->data->structure, lease->data->pose};
    return MMS_OK;
}
MmsResult SceneStore::Api(SceneClient& client, MmsSceneApiV1& out) {
    SceneStore* expected = nullptr;
    if (!client.store.compare_exchange_strong(expected, this, std::memory_order_acq_rel) && expected != this)
        return MMS_E_CONFLICT;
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
