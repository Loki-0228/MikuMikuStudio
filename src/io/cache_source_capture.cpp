#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "cache_source_capture.hpp"
#include "mikumikustudio/cache_manager.hpp"
#include <Windows.h>
#include <bcrypt.h>
#include <algorithm>
#include <chrono>
#include <cstring>
#include <cwctype>
#include <fstream>
#include <memory>
#include <vector>

namespace mikumikustudio::cache_manager {
namespace {
namespace b = cache_business;
namespace c = cache_catalog;
namespace f = cache_files;
using AR = SourceAdmissionResult;
using VR = VideoCaptureResult;

VR MapAdmission(AR r) noexcept {
    switch (r) {
    case AR::Ok: return VR::Ok;
    case AR::Limit: return VR::Limit;
    case AR::Missing: return VR::Missing;
    case AR::Busy: return VR::Busy;
    case AR::Invalid: return VR::Invalid;
    case AR::RecoveryRequired: return VR::RecoveryRequired;
    case AR::AllocationFailure: return VR::AllocationFailure;
    default: return VR::Io;
    }
}

bool IsCancelled(const std::atomic_bool* cancelled) noexcept {
    return cancelled && cancelled->load(std::memory_order_acquire);
}

std::uint64_t NowUnixSeconds() noexcept {
    const auto now = std::chrono::system_clock::now().time_since_epoch();
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::seconds>(now).count());
}

bool RandomNonZero16(std::array<std::uint8_t, 16>& out) noexcept {
    for (int attempt = 0; attempt < 8; ++attempt) {
        if (BCryptGenRandom(nullptr, out.data(), ULONG(out.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0)
            return false;
        for (auto byte : out) if (byte != 0) return true;
    }
    return false;
}

bool IsIdUsed(const b::SourceRegistry& reg, const b::OperationId& opId, const b::SourceId& srcId) noexcept {
    for (const auto& s : reg.sources)
        if (s.id == srcId || s.createdBy == opId) return true;
    for (const auto& o : reg.operations)
        if (o.id == opId || o.sourceId == srcId) return true;
    return false;
}

template<class Vec, class Item>
void InsertSortedById(Vec& vec, Item&& item) {
    auto it = std::lower_bound(vec.begin(), vec.end(), item.id,
        [](const auto& existing, const auto& key) { return existing.id < key; });
    vec.insert(it, std::forward<Item>(item));
}

bool RemoveOperationById(b::SourceRegistry& reg, const b::OperationId& opId) noexcept {
    for (auto it = reg.operations.begin(); it != reg.operations.end(); ++it) {
        if (it->id == opId) {
            reg.operations.erase(it);
            return true;
        }
    }
    return false;
}

b::SourceOperation* FindOperation(b::SourceRegistry& reg, const b::OperationId& opId) noexcept {
    for (auto& op : reg.operations)
        if (op.id == opId) return &op;
    return nullptr;
}

const b::DirectoryBinding* FindVideoBinding(const b::SourceRegistry& reg) noexcept {
    for (const auto& d : reg.directories)
        if (d.area == b::SourceArea::Video) return &d;
    return nullptr;
}

AR OpenOrInitializeAdmission(std::unique_ptr<SourceAdmission>& out) noexcept {
    out.reset();
    AR r = SourceAdmission::Open(out);
    if (r == AR::Ok) return AR::Ok;
    if (r == AR::Missing) {
        c::Snapshot initSnap;
        const AR initR = SourceAdmission::Initialize(initSnap);
        if (initR != AR::Ok && initR != AR::Conflict) return initR;
        out.reset();
        return SourceAdmission::Open(out);
    }
    if (r == AR::RecoveryRequired) {
        std::unique_ptr<SourceRecoveryAdmission> rec;
        const AR ro = SourceRecoveryAdmission::Open(rec);
        if (ro != AR::Ok) return ro;
        c::RecoveryReport report;
        const AR re = rec->Execute(report);
        rec.reset();
        if (re != AR::Ok) return re;
        out.reset();
        return SourceAdmission::Open(out);
    }
    return r;
}

bool OpenVerifiedRawDir(const b::DirectoryBinding& binding, f::Directory& rawDir) noexcept {
    const auto root = Root();
    if (root.empty()) return false;
    f::Directory manager, video;
    if (f::Directory::Open(root, false, manager) != f::Result::Ok) return false;
    if (manager.Child(L"Video", false, video) != f::Result::Ok) return false;
    if (video.Child(L"raw", false, rawDir) != f::Result::Ok) return false;
    f::DirectoryIdentity actual{};
    if (rawDir.GetIdentity(actual) != f::Result::Ok) return false;
    return actual.volume == binding.identity.volume && actual.fileIndex == binding.identity.fileIndex;
}

bool MeasureFileBytes(const wchar_t* path, std::uint64_t& bytes) noexcept {
    if (!path || !*path) return false;
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    const BOOL ok = GetFileSizeEx(h, &size);
    CloseHandle(h);
    if (!ok || size.QuadPart <= 0 || static_cast<std::uint64_t>(size.QuadPart) > f::MaximumPayloadBytes)
        return false;
    bytes = static_cast<std::uint64_t>(size.QuadPart);
    return true;
}

// Persisted normalized-path -> SourceId index stored inside cache_manager::Root()
// (ignored as managed video-index metadata by cache_manager::RefreshInventory).
std::wstring NormalizeKeyPath(const wchar_t* path) {
    if (!path || !*path) return {};
    std::error_code ec;
    auto normalized = std::filesystem::weakly_canonical(path, ec);
    std::wstring text = ec ? std::filesystem::path(path).lexically_normal().wstring() : normalized.wstring();
    for (auto& ch : text) {
        if (ch == L'/') ch = L'\\';
        else ch = static_cast<wchar_t>(std::towlower(ch));
    }
    return text;
}

std::filesystem::path PathIndexFile() {
    const auto root = Root();
    if (root.empty()) return {};
    return root / L"video_source_index.dat";
}

std::filesystem::path LegacyPathIndexFile() {
    const auto root = Root();
    if (root.empty() || !root.has_parent_path()) return {};
    return root.parent_path() / L"video_source_index.dat";
}

constexpr char kIndexMagic[8] = {'M','M','S','V','I','D','X','1'};

struct PathIndexEntry {
    std::wstring key;
    b::SourceId sourceId{};
};

std::vector<PathIndexEntry> ReadPathIndex(const std::filesystem::path& file) {
    std::vector<PathIndexEntry> entries;
    std::ifstream in(file, std::ios::binary);
    if (!in) return entries;
    char magic[8]{};
    if (!in.read(magic, 8) || std::memcmp(magic, kIndexMagic, 8) != 0) return entries;
    std::uint32_t count = 0;
    if (!in.read(reinterpret_cast<char*>(&count), sizeof(count)) || count > 4096) return entries;
    for (std::uint32_t i = 0; i < count; ++i) {
        std::uint32_t chars = 0;
        if (!in.read(reinterpret_cast<char*>(&chars), sizeof(chars)) || chars == 0 || chars > 4096) break;
        std::wstring key(chars, L'\0');
        if (!in.read(reinterpret_cast<char*>(key.data()), std::streamsize(chars * sizeof(wchar_t)))) break;
        b::SourceId id{};
        if (!in.read(reinterpret_cast<char*>(id.data()), std::streamsize(id.size()))) break;
        entries.push_back({std::move(key), id});
    }
    return entries;
}

void RecordPathIndex(const wchar_t* originalPath, const b::SourceId& sourceId) noexcept {
    try {
        const auto file = PathIndexFile();
        const auto key = NormalizeKeyPath(originalPath);
        if (file.empty() || key.empty()) return;
        auto entries = ReadPathIndex(file);
        if (entries.empty()) {
            const auto legacy = LegacyPathIndexFile();
            if (!legacy.empty()) entries = ReadPathIndex(legacy);
        }
        bool updated = false;
        for (auto& e : entries) {
            if (e.key == key) {
                e.sourceId = sourceId;
                updated = true;
                break;
            }
        }
        if (!updated) {
            if (entries.size() >= 1024) entries.erase(entries.begin());
            entries.push_back({key, sourceId});
        }
        std::error_code dirEc;
        std::filesystem::create_directories(file.parent_path(), dirEc);
        const auto tmp = file.wstring() + L".tmp";
        {
            std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
            if (!out) return;
            out.write(kIndexMagic, 8);
            const std::uint32_t count = static_cast<std::uint32_t>(entries.size());
            out.write(reinterpret_cast<const char*>(&count), sizeof(count));
            for (const auto& e : entries) {
                const std::uint32_t chars = static_cast<std::uint32_t>(e.key.size());
                out.write(reinterpret_cast<const char*>(&chars), sizeof(chars));
                out.write(reinterpret_cast<const char*>(e.key.data()), std::streamsize(chars * sizeof(wchar_t)));
                out.write(reinterpret_cast<const char*>(e.sourceId.data()), std::streamsize(e.sourceId.size()));
            }
            out.flush();
            if (!out) return;
        }
        MoveFileExW(tmp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    } catch (...) {}
}

bool LookupPathIndex(const wchar_t* originalPath, b::SourceId& outId) noexcept {
    try {
        const auto file = PathIndexFile();
        const auto key = NormalizeKeyPath(originalPath);
        if (file.empty() || key.empty()) return false;
        auto entries = ReadPathIndex(file);
        if (entries.empty()) {
            const auto legacy = LegacyPathIndexFile();
            if (!legacy.empty()) entries = ReadPathIndex(legacy);
        }
        for (const auto& e : entries) {
            if (e.key == key) {
                outId = e.sourceId;
                return true;
            }
        }
    } catch (...) {}
    return false;
}

}  // namespace

VideoSourceIndexSummary InspectVideoSourceIndex() noexcept {
    VideoSourceIndexSummary summary{};
    try {
        auto file = PathIndexFile();
        if (file.empty()) return summary;
        auto entries = ReadPathIndex(file);
        if (entries.empty()) {
            const auto legacy = LegacyPathIndexFile();
            if (!legacy.empty()) {
                entries = ReadPathIndex(legacy);
                if (!entries.empty()) file = legacy;
            }
        }
        std::error_code ec;
        const auto size = std::filesystem::file_size(file, ec);
        if (!ec) summary.bytes = size;
        summary.total = entries.size();
        for (const auto& e : entries) {
            std::error_code existsEc;
            if (!std::filesystem::exists(e.key, existsEc) || existsEc) {
                ++summary.missing;
            }
        }
    } catch (...) {}
    return summary;
}

bool ClearVideoSourceIndex() noexcept {
    try {
        const auto file = PathIndexFile();
        if (file.empty()) return false;
        std::error_code ec;
        std::filesystem::remove(file, ec);
        std::error_code tmpEc;
        std::filesystem::remove(file.wstring() + L".tmp", tmpEc);
        return !ec;
    } catch (...) {
        return false;
    }
}

namespace {

void RollbackOperation(const b::OperationId& opId) noexcept {
    try {
        std::unique_ptr<SourceAdmission> admission;
        if (OpenOrInitializeAdmission(admission) != AR::Ok || !admission) return;
        const auto& business = admission->Current().Business();
        b::SourceRegistry proposed = business.Sources();
        if (!RemoveOperationById(proposed, opId)) return;
        c::Snapshot committed;
        (void)admission->Commit(business.Source(), proposed, committed);
    } catch (...) {}
}

}  // namespace

VideoCaptureResult CaptureApprovedVideoSource(
    const wchar_t* originalPath,
    CapturedVideoSource& out,
    const std::atomic_bool* cancelled) noexcept {
    try {
        if (!originalPath || !*originalPath) return VR::Invalid;
        if (IsCancelled(cancelled)) return VR::Cancelled;

        std::uint64_t fileBytes = 0;
        if (!MeasureFileBytes(originalPath, fileBytes)) return VR::Missing;
        if (IsCancelled(cancelled)) return VR::Cancelled;

        // Stage 1: Open/initialize unified Video store & commit Reserved operation.
        std::unique_ptr<SourceAdmission> admission;
        AR ar = OpenOrInitializeAdmission(admission);
        if (ar != AR::Ok) return MapAdmission(ar);

        b::OperationId opId{};
        b::SourceId srcId{};
        b::DirectoryBinding videoBinding{};
        {
            const auto& business = admission->Current().Business();
            b::SourceRegistry proposed = business.Sources();
            const auto* binding = FindVideoBinding(proposed);
            if (!binding) return VR::RecoveryRequired;
            videoBinding = *binding;

            bool generated = false;
            for (int i = 0; i < 16; ++i) {
                if (RandomNonZero16(opId) && RandomNonZero16(srcId) && !IsIdUsed(proposed, opId, srcId)) {
                    generated = true;
                    break;
                }
            }
            if (!generated) return VR::Io;

            b::SourceOperation op;
            op.id = opId;
            op.sourceId = srcId;
            op.directoryId = videoBinding.id;
            op.stage = b::SourceStage::Reserved;
            op.reservedBytes = fileBytes;
            InsertSortedById(proposed.operations, std::move(op));

            c::Snapshot reservedSnap;
            ar = admission->Commit(business.Source(), proposed, reservedSnap);
            admission.reset();
            if (ar != AR::Ok) return MapAdmission(ar);
        }

        if (IsCancelled(cancelled)) {
            RollbackOperation(opId);
            return VR::Cancelled;
        }

        // Stage 2: Create empty raw file in Video/raw & commit Prepared plan.
        f::Directory rawDir;
        if (!OpenVerifiedRawDir(videoBinding, rawDir)) {
            RollbackOperation(opId);
            return VR::RecoveryRequired;
        }

        f::RawSourceWrite rawWrite;
        f::RawSourceCleanup rawCleanup;
        const f::Result prepRes = rawDir.PrepareRawSource(originalPath, fileBytes, rawWrite, rawCleanup);
        if (prepRes != f::Result::Ok || !rawWrite.IsValid()) {
            if (rawCleanup.IsValid()) (void)rawCleanup.Abort();
            RollbackOperation(opId);
            return prepRes == f::Result::Limit ? VR::Limit : VR::Io;
        }

        {
            ar = OpenOrInitializeAdmission(admission);
            if (ar != AR::Ok) {
                (void)rawWrite.Abort();
                RollbackOperation(opId);
                return MapAdmission(ar);
            }
            const auto& business = admission->Current().Business();
            b::SourceRegistry proposed = business.Sources();
            auto* op = FindOperation(proposed, opId);
            if (!op) {
                admission.reset();
                (void)rawWrite.Abort();
                return VR::Io;
            }
            op->stage = b::SourceStage::Prepared;
            op->plan = rawWrite.Plan();
            op->reservedBytes = op->plan.sourceBytes;

            c::Snapshot preparedSnap;
            ar = admission->Commit(business.Source(), proposed, preparedSnap);
            admission.reset();
            if (ar != AR::Ok) {
                (void)rawWrite.Abort();
                RollbackOperation(opId);
                return MapAdmission(ar);
            }
        }

        // Stage 3: Chunked copy & SHA-256 verification with explicit cancellation.
        f::RawSourceLease lease;
        const f::Result copyRes = rawWrite.Complete(lease, cancelled);
        if (copyRes != f::Result::Ok || !lease.IsValid()) {
            (void)rawWrite.Abort();
            RollbackOperation(opId);
            if (copyRes == f::Result::Cancelled || IsCancelled(cancelled)) return VR::Cancelled;
            return copyRes == f::Result::Limit ? VR::Limit : VR::Io;
        }

        if (IsCancelled(cancelled)) {
            const auto info = lease.Info();
            lease = f::RawSourceLease{};
            (void)rawDir.RemoveRawSource(info);
            RollbackOperation(opId);
            return VR::Cancelled;
        }

        // Stage 4: Atomically transition Operation -> Published SourceRecord in unified ledger.
        {
            ar = OpenOrInitializeAdmission(admission);
            if (ar != AR::Ok) {
                const auto info = lease.Info();
                lease = f::RawSourceLease{};
                (void)rawDir.RemoveRawSource(info);
                RollbackOperation(opId);
                return MapAdmission(ar);
            }
            const auto& business = admission->Current().Business();
            b::SourceRegistry proposed = business.Sources();
            if (!RemoveOperationById(proposed, opId)) {
                admission.reset();
                const auto info = lease.Info();
                lease = f::RawSourceLease{};
                (void)rawDir.RemoveRawSource(info);
                return VR::Io;
            }
            b::SourceRecord rec;
            rec.id = srcId;
            rec.createdBy = opId;
            rec.directoryId = videoBinding.id;
            rec.file = lease.Info();
            rec.state = b::SourceState::Published;
            rec.lastUse = NowUnixSeconds();
            InsertSortedById(proposed.sources, std::move(rec));

            c::Snapshot publishedSnap;
            ar = admission->Commit(business.Source(), proposed, publishedSnap);
            admission.reset();
            if (ar != AR::Ok) {
                const auto info = lease.Info();
                lease = f::RawSourceLease{};
                (void)rawDir.RemoveRawSource(info);
                RollbackOperation(opId);
                return MapAdmission(ar);
            }
        }

        RecordPathIndex(originalPath, srcId);
        out.sourceId = srcId;
        out.lease = std::move(lease);
        out.reusedExisting = false;
        return VR::Ok;
    } catch (const std::bad_alloc&) {
        return VR::AllocationFailure;
    } catch (...) {
        return VR::Io;
    }
}

VideoCaptureResult AcquireApprovedVideoSource(
    const cache_business::SourceId& sourceId,
    cache_files::RawSourceLease& out) noexcept {
    try {
        std::unique_ptr<SourceAdmission> admission;
        const AR ar = OpenOrInitializeAdmission(admission);
        if (ar != AR::Ok) return MapAdmission(ar);

        const auto& sources = admission->Current().Business().Sources();
        const b::SourceRecord* found = nullptr;
        for (const auto& s : sources.sources) {
            if (s.id == sourceId) { found = &s; break; }
        }
        if (!found || found->state != b::SourceState::Published) return VR::Missing;
        const auto* binding = FindVideoBinding(sources);
        if (!binding || binding->id != found->directoryId) return VR::RecoveryRequired;

        const auto fileInfo = found->file;
        const auto dirBinding = *binding;
        admission.reset();

        f::Directory rawDir;
        if (!OpenVerifiedRawDir(dirBinding, rawDir)) return VR::RecoveryRequired;
        f::RawSourceLease lease;
        const f::Result r = rawDir.AcquireRawSource(fileInfo, lease);
        if (r != f::Result::Ok || !lease.IsValid()) return r == f::Result::Missing ? VR::Missing : VR::Io;
        out = std::move(lease);
        return VR::Ok;
    } catch (const std::bad_alloc&) {
        return VR::AllocationFailure;
    } catch (...) {
        return VR::Io;
    }
}

VideoCaptureResult AcquireApprovedVideoSourceByPath(
    const wchar_t* originalPath,
    CapturedVideoSource& out) noexcept {
    b::SourceId id{};
    if (!LookupPathIndex(originalPath, id)) return VR::Missing;
    f::RawSourceLease lease;
    const VR r = AcquireApprovedVideoSource(id, lease);
    if (r != VR::Ok) return r;
    out.sourceId = id;
    out.lease = std::move(lease);
    out.reusedExisting = true;
    return VR::Ok;
}

VideoCaptureResult RetireApprovedVideoSource(
    const cache_business::SourceId& sourceId) noexcept {
    try {
        std::unique_ptr<SourceAdmission> admission;
        AR ar = OpenOrInitializeAdmission(admission);
        if (ar != AR::Ok) return MapAdmission(ar);

        const auto& business = admission->Current().Business();
        b::SourceRegistry proposed = business.Sources();
        b::SourceRecord* target = nullptr;
        for (auto& s : proposed.sources) {
            if (s.id == sourceId) { target = &s; break; }
        }
        if (!target) return VR::Missing;
        const auto* binding = FindVideoBinding(proposed);
        if (!binding || binding->id != target->directoryId) return VR::RecoveryRequired;
        const auto fileInfo = target->file;
        const auto dirBinding = *binding;

        if (target->state != b::SourceState::Retired) {
            target->state = b::SourceState::Retired;
            c::Snapshot retiredSnap;
            ar = admission->Commit(business.Source(), proposed, retiredSnap);
            admission.reset();
            if (ar != AR::Ok) return MapAdmission(ar);
        } else {
            admission.reset();
        }

        f::Directory rawDir;
        if (OpenVerifiedRawDir(dirBinding, rawDir)) {
            (void)rawDir.RemoveRawSource(fileInfo);
        }
        return VR::Ok;
    } catch (const std::bad_alloc&) {
        return VR::AllocationFailure;
    } catch (...) {
        return VR::Io;
    }
}

}  // namespace mikumikustudio::cache_manager
