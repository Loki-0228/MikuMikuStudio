#pragma once
#include "common.hpp"
#include <mms/storage.h>
#include <map>
#include <atomic>

namespace mikumikustudio::plugins {
struct StoredData { uint32_t schema = 0; std::vector<unsigned char> bytes; };
using StoredRecords = std::map<std::string, StoredData>;
struct StorageSaveBatch {
    std::wstring destination;
    std::vector<MmsHandle> participants;
    uint64_t requestId = 0, generation = 0;
    uint32_t kind = 0;
    MmsProjectSaveRequestV1 Request() const noexcept {
        return {Header<MmsProjectSaveRequestV1>(), requestId, generation, destination.c_str(), kind, 0};
    }
};
class StorageStore;
struct StorageClient { StorageStore* store = nullptr; std::string id; std::atomic<bool> stopping{false}; uint64_t savedLeaseBytes = 0; };
// All operations and callbacks are serialized on the creating UI thread.
class StorageStore {
    friend struct StorageStoreTestAccess;
    struct Provider {
        StorageClient* owner;
        MmsSerializerV1 table;
        decltype(MmsSerializerV1_1::captureProject) captureProject;
        decltype(MmsSerializerV1_1::finished) finished;
    };
    struct Lease { StorageClient* owner; std::shared_ptr<const StoredData> data; };
    struct Candidate { MmsSerializerV1 table; MmsHandle value; };
    DWORD thread_ = GetCurrentThreadId();
    MmsHandle next_ = 1;
    bool busy_ = false, poisoned_ = false, prepared_ = false, restoreOnly_ = false;
    StoredRecords records_, pending_;
    std::map<MmsHandle, Provider> providers_;
    std::map<MmsHandle, Lease> leases_;
    // Weak entries identify the current record version for each client; only
    // outstanding leases keep a snapshot and its byte charge alive.
    std::map<StorageClient*, std::weak_ptr<const StoredData>> savedSnapshots_;
    uint64_t savedLeaseBytes_ = 0;
    std::vector<Candidate> candidates_;
    MmsResult Ready() const;
    void CancelCandidates() noexcept;
    MmsResult PrepareImpl(StoredRecords, bool restoreOnly);
public:
    MmsStorageApiV1 Api(StorageClient&);
    MmsResult Register(StorageClient&, MmsString id, const void*, uint32_t, MmsHandle*);
    MmsResult Unregister(StorageClient&, MmsHandle);
    bool HasLeases(StorageClient&) const;
    bool Retire(StorageClient&);
    bool InCallback() const { return busy_; }
    bool Poisoned() const noexcept { return poisoned_; }
    bool Prepared() const noexcept { return prepared_; }
    bool CanRestore(const std::string&) const;
    MmsHandle RestoreToken(const std::string&) const;
    const StoredRecords& Records() const { return records_; }
    MmsResult Capture(StoredRecords&);
    MmsResult Capture(StoredRecords&, StorageSaveBatch*);
    void FinishSave(StorageSaveBatch&, MmsResult) noexcept;
    MmsResult Prepare(StoredRecords);
    // Undo/redo restores only the recorded participants. Every serializer must
    // be available; the disk/last-saved record remains unchanged.
    MmsResult PrepareRestore(StoredRecords);
    bool Commit() noexcept;
    void Cancel() noexcept;
    // The caller has already durably published the file pair. No allocation.
    void Saved(StoredRecords& data) noexcept;
};
}
