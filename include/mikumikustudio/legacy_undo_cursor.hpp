#pragma once

#include "mikumikustudio/build_profile.hpp"
#include "mikumikustudio/model.hpp"
#include <cstdint>
#if !MMD_ORIGINAL_PROFILE
#include <array>
#include <map>
#include <mutex>
#endif

namespace mikumikustudio::legacy_undo {

// Kept outside ModelRecord and UndoRecord so the old layout stays byte-compatible.
struct Receipt {
    std::uint64_t modelEpoch = 0;
    std::uint64_t slotVersion = 0;
    unsigned slot = 0;
    explicit operator bool() const noexcept { return modelEpoch != 0 && slotVersion != UINT64_MAX; }
};

using PublicationObserver = void (*)(const mdl::ModelRecord&) noexcept;

#if !MMD_ORIGINAL_PROFILE
namespace detail {
constexpr auto SlotCount = sizeof(mdl::UndoRing::slots) / sizeof(mdl::UndoRecord);
struct Records {
    std::uint64_t epoch;
    std::array<std::uint64_t, SlotCount> versions{};
    std::uint64_t published = 0;
};

inline std::mutex mutex;
inline std::map<const mdl::ModelRecord*, Records> receipts;
inline std::uint64_t modelEpoch = 0;
inline thread_local PublicationObserver observer = nullptr;
}

inline Receipt Capture(const mdl::ModelRecord& model) noexcept {
    const auto slot = model.undoState[0];
    if (slot >= detail::SlotCount) return {};
    try {
        std::lock_guard<std::mutex> lock(detail::mutex);
        auto found = detail::receipts.find(&model);
        if (found == detail::receipts.end()) {
            if (detail::modelEpoch == UINT64_MAX) return {};
            found = detail::receipts.try_emplace(&model, detail::Records{++detail::modelEpoch}).first;
        }
        return {found->second.epoch, found->second.versions[slot], slot};
    } catch (...) { return {}; }
}

inline bool Matches(const mdl::ModelRecord& model, Receipt receipt) noexcept {
    const auto slot = model.undoState[0];
    if (!receipt || slot >= detail::SlotCount || receipt.slot != slot) return false;
    std::lock_guard<std::mutex> lock(detail::mutex);
    const auto found = detail::receipts.find(&model);
    return found != detail::receipts.end() && found->second.epoch == receipt.modelEpoch &&
        found->second.versions[slot] == receipt.slotVersion;
}

// Tag a rewritten before-image without kicking another history publication.
// Legacy writers can already have changed the record when this runs.
inline void MarkReplaced(const mdl::ModelRecord& model, unsigned slot) noexcept {
    if (slot >= detail::SlotCount) return;
    std::lock_guard<std::mutex> lock(detail::mutex);
    const auto found = detail::receipts.find(&model);
    if (found == detail::receipts.end()) return;
    auto& receipts = found->second;
    if (receipts.published != UINT64_MAX) ++receipts.published;
    receipts.versions[slot] = receipts.published;
}

inline void MarkPublished(const mdl::ModelRecord& model) noexcept {
    const auto slot = model.undoState[0];
    if (slot >= detail::SlotCount) return;
    MarkReplaced(model, slot);
    if (detail::observer) detail::observer(model);
}

inline void Forget(const mdl::ModelRecord& model) noexcept {
    std::lock_guard<std::mutex> lock(detail::mutex);
    detail::receipts.erase(&model);
}

inline void SetPublicationObserver(PublicationObserver observer) noexcept {
    detail::observer = observer;
}
#else
inline Receipt Capture(const mdl::ModelRecord&) noexcept { return {}; }
inline bool Matches(const mdl::ModelRecord&, Receipt) noexcept { return false; }
inline void MarkReplaced(const mdl::ModelRecord&, unsigned) noexcept {}
inline void MarkPublished(const mdl::ModelRecord&) noexcept {}
inline void Forget(const mdl::ModelRecord&) noexcept {}
inline void SetPublicationObserver(PublicationObserver) noexcept {}
#endif

} // namespace mikumikustudio::legacy_undo
