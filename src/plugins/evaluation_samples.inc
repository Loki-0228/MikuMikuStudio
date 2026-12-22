// Included after EvaluationStore::Payload. The worker uses the same immutable
// scene evaluator and accounting as evaluateFrame, never a live editing model.
namespace {
constexpr uint32_t kMaxSampleTimes = 64, kMaxClientSampleJobs = 4, kMaxSampleJobs = 32;

template<class F>
MmsResult WithSampleClient(void* context, F&& callback) noexcept {
    return Gateway([&]() -> MmsResult {
        auto* client = static_cast<EvaluationStore::Client*>(context);
        if (!client || !client->owner) return MMS_E_ARGUMENT;
        return callback(*client);
    });
}
}

struct EvaluationStore::SampleJob {
    struct Item {
        uint64_t id;
        MmsTime time;
        uint32_t canonical;
        MmsResult status = MMS_E_NOT_READY;
        std::shared_ptr<const Payload> frame;
    };
    Client* owner = nullptr;
    std::shared_ptr<const Payload> source;
    std::vector<Item> items;
    MmsSampleJobInfoV1 info{};
    uint64_t limit = 0, workspace = 0, metadata = 0;
    bool running = false, released = false;
};

MmsResult EvaluationStore::SampleCapabilities(Client& client, MmsSampleCapsV1* out) {
    if (!out) return MMS_E_ARGUMENT;
    std::lock_guard<std::mutex> lock(mutex_);
    if (client.retired) return MMS_E_NOT_READY;
    if (!captureScene_ && !captureSignedScene_) return MMS_E_UNSUPPORTED;
    *out = {Header<MmsSampleCapsV1>(), kMaxClientBytes, kMaxWorkspaceBytes, kMaxSampleTimes,
            kMaxClientSampleJobs, MMS_EVALUATION_SCENE_SKELETON, MMS_SAMPLE_STAGE_ANIMATION,
            MMS_SAMPLE_NO_PHYSICS, 0};
    return MMS_OK;
}

MmsResult EvaluationStore::RequestSamples(Client& client, const MmsSampleRequestV1* request, MmsHandle* out) {
    if (!out || !Valid(request)) return MMS_E_ARGUMENT;
    const auto q = *request;
    if (!q.source || !q.requestId || q.flags || !q.times.data || !q.times.count ||
        q.times.stride != sizeof(MmsSampleTimeV1) || q.times.recordVersion != 1 ||
        q.maximumBytes > kMaxClientBytes || q.maxWorkspaceBytes > kMaxWorkspaceBytes) return MMS_E_ARGUMENT;
    if (q.channels != MMS_EVALUATION_SCENE_SKELETON || q.stage != MMS_SAMPLE_STAGE_ANIMATION ||
        q.physicsPolicy != MMS_SAMPLE_NO_PHYSICS) return MMS_E_UNSUPPORTED;
    if (q.times.count > kMaxSampleTimes) return MMS_E_MEMORY;
    const auto* rows = static_cast<const unsigned char*>(q.times.data);
    if (reinterpret_cast<uintptr_t>(rows) > UINTPTR_MAX - q.times.count * q.times.stride) return MMS_E_ARGUMENT;

    auto job = std::make_unique<SampleJob>();
    job->items.reserve(static_cast<size_t>(q.times.count));
    for (uint32_t i = 0; i < q.times.count; ++i) {
        MmsSampleTimeV1 row{};
        std::memcpy(&row, rows + i * sizeof(row), sizeof(row));
        if (!Valid(&row) || !row.sampleId || !row.time.denominator) return MMS_E_ARGUMENT;
        const auto time = Normalize(row.time);
        uint32_t canonical = i;
        for (const auto& previous : job->items) {
            if (previous.id == row.sampleId) return MMS_E_ARGUMENT;
            if (previous.time.numerator == time.numerator && previous.time.denominator == time.denominator)
                canonical = previous.canonical;
        }
        job->items.push_back({row.sampleId, time, canonical});
    }
    job->limit = q.maximumBytes ? q.maximumBytes : kMaxClientBytes;
    job->workspace = q.maxWorkspaceBytes;
    const uint64_t bytes = sizeof(SampleJob) + kIndexNodeBytes + job->items.capacity() * sizeof(SampleJob::Item);
    job->metadata = bytes;

    std::lock_guard<std::mutex> lock(mutex_);
    if (client.retired || sampleStopping_) return MMS_E_NOT_READY;
    const auto found = sources_.find(q.source);
    if (found == sources_.end() || found->second.owner != &client) return MMS_E_NOT_FOUND;
    const auto& source = found->second.data;
    if (source->kind != Payload::Kind::SceneSource) return MMS_E_UNSUPPORTED;
    if (source->hostRevision != q.expectedSourceRevision) return MMS_E_STALE;
    if (sampleJobs_.size() >= kMaxSampleJobs || client.sampleJobs >= kMaxClientSampleJobs ||
        next_ >= kHandleLimit) return MMS_E_BUSY;
    if (client.bytes > kMaxClientBytes - bytes || totalBytes_ > kMaxTotalBytes - bytes) return MMS_E_MEMORY;
    job->owner = &client;
    job->info = {Header<MmsSampleJobInfoV1>(), q.requestId, source->captureId, source->hostRevision,
                 0, MMS_SAMPLE_QUEUED, static_cast<uint32_t>(q.times.count), 0, 0};
    if (!sampleWorker_.joinable()) sampleWorker_ = std::thread(&EvaluationStore::SampleWorker, this);
    const auto inserted = sampleJobs_.emplace(next_, std::move(job));
    if (!inserted.second) return MMS_E_FAILED;
    // Acquire the charged reference only after all fallible allocations.
    inserted.first->second->source = source;
    ++client.sampleJobs;
    ++client.active; // The source stays pinned even when its original handle is released.
    client.bytes += bytes;
    totalBytes_ += bytes;
    *out = next_++;
    sampleWake_.notify_one();
    return MMS_OK;
}

EvaluationStore::SampleJob* EvaluationStore::FindSamples(Client& client, MmsHandle handle) {
    const auto it = sampleJobs_.find(handle);
    return it != sampleJobs_.end() && it->second->owner == &client && !it->second->released
        ? it->second.get() : nullptr;
}

MmsResult EvaluationStore::QuerySamples(Client& client, MmsHandle handle, MmsSampleJobInfoV1* out) {
    if (!out) return MMS_E_ARGUMENT;
    std::lock_guard<std::mutex> lock(mutex_);
    if (client.retired) return MMS_E_NOT_READY;
    const auto* job = FindSamples(client, handle);
    if (!job) return MMS_E_NOT_FOUND;
    *out = job->info;
    return MMS_OK;
}

MmsResult EvaluationStore::ReadSample(Client& client, MmsHandle handle, uint32_t index, MmsSampleResultV1* out) {
    if (!out) return MMS_E_ARGUMENT;
    std::lock_guard<std::mutex> lock(mutex_);
    if (client.retired) return MMS_E_NOT_READY;
    const auto* job = FindSamples(client, handle);
    if (!job) return MMS_E_NOT_FOUND;
    if (index >= job->info.count) return MMS_E_ARGUMENT;
    if (job->info.state == MMS_SAMPLE_CANCELLED) return MMS_E_CANCELLED;
    if (index >= job->info.completed) return MMS_E_NOT_READY;
    const auto& item = job->items[index];
    MmsSampleResultV1 result{Header<MmsSampleResultV1>(), item.id, item.time, 0, item.status, MMS_SAMPLE_NO_PHYSICS};
    if (item.status == MMS_OK) {
        if (client.handles >= kMaxHandlesPerClient || sources_.size() >= kMaxTotalHandles ||
            next_ >= kHandleLimit) return MMS_E_BUSY;
        const auto& frame = job->items[item.canonical].frame;
        if (!frame || !sources_.emplace(next_, Entry{&client, frame}).second) return MMS_E_FAILED;
        result.frame = next_++;
        ++client.handles;
    }
    *out = result;
    return MMS_OK;
}

// Drop the last host closure outside the mutex. The job count keeps the owner
// alive while a concurrent release and client retirement finish in either order.
void EvaluationStore::DestroySamples(std::unique_ptr<SampleJob> job) {
    auto& client = *job->owner;
    const auto bytes = job->metadata;
    if (job->source) FinishMeshRead(job->source, client, 0);
    for (auto& item : job->items)
        if (item.frame) FinishMeshRead(item.frame, client, 0);
    job.reset();
    std::lock_guard<std::mutex> lock(mutex_);
    client.bytes -= bytes;
    totalBytes_ -= bytes;
    --client.sampleJobs;
}

MmsResult EvaluationStore::StopSamples(Client& client, MmsHandle handle, bool release) {
    std::unique_lock<std::mutex> lock(mutex_);
    if (client.retired) return MMS_E_NOT_READY;
    auto* job = FindSamples(client, handle);
    if (!job) return MMS_E_NOT_FOUND;
    job->info.state = MMS_SAMPLE_CANCELLED;
    if (release) {
        job->released = true;
        if (!job->running) {
            auto node = sampleJobs_.extract(handle);
            lock.unlock();
            DestroySamples(std::move(node.mapped()));
        }
    }
    return MMS_OK;
}

void EvaluationStore::RetireSamples(Client& client, std::unique_lock<std::mutex>& lock) {
    for (auto& [id, job] : sampleJobs_) {
        if (job->owner != &client) continue;
        job->info.state = MMS_SAMPLE_CANCELLED;
        job->released = true;
    }
    while (client.sampleJobs) {
        const auto it = std::find_if(sampleJobs_.begin(), sampleJobs_.end(), [&](const auto& entry) {
            return entry.second->owner == &client && !entry.second->running;
        });
        // Manager::Stop checks HasLeases before unloading a DLL. Never wait
        // on the UI thread for an evaluation that is still inside a sample.
        if (it == sampleJobs_.end()) return;
        auto node = sampleJobs_.extract(it);
        lock.unlock();
        DestroySamples(std::move(node.mapped()));
        lock.lock();
    }
}

void EvaluationStore::SampleWorker() {
    std::unique_lock<std::mutex> lock(mutex_);
    for (;;) {
        const auto pending = std::find_if(sampleJobs_.begin(), sampleJobs_.end(), [](const auto& entry) {
            return entry.second->info.state == MMS_SAMPLE_QUEUED;
        });
        if (sampleStopping_) return;
        if (pending == sampleJobs_.end()) {
            sampleWake_.wait(lock);
            continue;
        }
        auto& job = *pending->second;
        auto& info = job.info;
        job.running = true;
        info.state = MMS_SAMPLE_RUNNING;
        while (!sampleStopping_ && info.state == MMS_SAMPLE_RUNNING && info.completed < info.count) {
            auto& item = job.items[info.completed];
            if (item.canonical != info.completed) {
                item.status = job.items[item.canonical].status;
            } else if (info.retainedBytes >= job.limit) {
                item.status = MMS_E_MEMORY;
            } else {
                const auto remaining = std::min(kMaxSourceBytes, job.limit - info.retainedBytes);
                const MmsEvaluationFrameQueryV1 q{Header<MmsEvaluationFrameQueryV1>(), 0, item.time,
                                                   remaining, job.workspace, 0, 0};
                lock.unlock();
                const auto status = Gateway([&] {
                    return EvaluateFrame(*job.owner, &q, nullptr, job.source->signedScene, nullptr, &job);
                });
                lock.lock();
                if (info.state == MMS_SAMPLE_CANCELLED) {
                    if (item.frame) {
                        lock.unlock();
                        FinishMeshRead(item.frame, *job.owner, 0);
                        lock.lock();
                    }
                    break;
                }
                item.status = status;
                if (item.frame) info.retainedBytes += item.frame->bytes;
            }
            if (item.status == MMS_OK) ++info.succeeded;
            ++info.completed;
        }
        lock.unlock();
        FinishMeshRead(job.source, *job.owner, 0);
        lock.lock();
        if (info.state == MMS_SAMPLE_RUNNING) info.state = MMS_SAMPLE_COMPLETE;
        job.running = false;
        if (job.released) {
            auto node = sampleJobs_.extract(pending);
            lock.unlock();
            DestroySamples(std::move(node.mapped()));
            lock.lock();
        }
    }
}
