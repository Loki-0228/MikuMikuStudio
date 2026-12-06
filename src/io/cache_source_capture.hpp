#pragma once
#include "cache_source_admission.hpp"
#include <atomic>
#include <filesystem>
#include <string>

namespace mikumikustudio::cache_manager {

enum class VideoCaptureResult {
    Ok,
    Cancelled,
    Limit,
    Missing,
    Busy,
    Invalid,
    RecoveryRequired,
    Io,
    AllocationFailure
};

struct CapturedVideoSource {
    cache_business::SourceId sourceId{};
    cache_files::RawSourceLease lease;
    bool reusedExisting = false;
};

// Unified-budget video raw capture through SourceAdmission (Reserved -> Prepared
// -> chunked copy with explicit cancel -> Published). Never double-charges quota;
// failure or cancellation aborts and removes any uncommitted raw file and rolls
// back its operation record so zero orphan files remain.
VideoCaptureResult CaptureApprovedVideoSource(
    const wchar_t* originalPath,
    CapturedVideoSource& out,
    const std::atomic_bool* cancelled = nullptr) noexcept;

// Re-acquire an immutable RawSourceLease for an already-published SourceId from
// the unified Video store (works after original file deletion and across processes).
VideoCaptureResult AcquireApprovedVideoSource(
    const cache_business::SourceId& sourceId,
    cache_files::RawSourceLease& out) noexcept;

// Look up the persisted original-path -> SourceId index (stored outside the
// managed cache root so Inventory never sees unknown files) and acquire the
// verified immutable RawSourceLease via SourceAdmission.
VideoCaptureResult AcquireApprovedVideoSourceByPath(
    const wchar_t* originalPath,
    CapturedVideoSource& out) noexcept;

// Explicitly retire a published video source in SourceAdmission and attempt
// physical deletion once no live leases remain.
VideoCaptureResult RetireApprovedVideoSource(
    const cache_business::SourceId& sourceId) noexcept;

}  // namespace mikumikustudio::cache_manager
