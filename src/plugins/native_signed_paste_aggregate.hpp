#pragma once

#include "shared_history.hpp"
#include <cstdint>
#include <exception>
#include <memory>
#include <utility>

namespace mikumikustudio::plugins {

// Atomic dual-half HistoryChange aggregate for cross-zero signed paste (HIS-01).
// Pairs one negative-frame participant (< 0) with one non-negative participant
// (>= 0) so SharedHistory prepares, validates, budgets, publishes, undoes, and
// redoes both halves as a single indivisible node.
class SignedPasteAggregate final : public HistoryChange {
public:
    SignedPasteAggregate(std::shared_ptr<HistoryChange> negativePart,
                         std::shared_ptr<HistoryChange> nonNegativePart) noexcept
        : negative_(std::move(negativePart)),
          nonNegative_(std::move(nonNegativePart)) {}

    MmsResult Prepare(bool forward, std::unique_ptr<PreparedHistoryChange>& out) override {
        return PrepareImpl(forward, nullptr, true, out);
    }

    MmsResult PrepareInitial(SharedHistory& journal, bool record,
                             std::unique_ptr<PreparedHistoryChange>& out) override {
        return PrepareImpl(true, &journal, record, out);
    }

    bool MatchesCurrentTimeline() const noexcept override {
        if (negative_ && !negative_->MatchesCurrentTimeline()) return false;
        if (nonNegative_ && !nonNegative_->MatchesCurrentTimeline()) return false;
        return true;
    }

    bool AllowsLegacyTraversal(int timeline) const noexcept override {
        if (negative_ && !negative_->AllowsLegacyTraversal(timeline)) return false;
        if (nonNegative_ && !nonNegative_->AllowsLegacyTraversal(timeline)) return false;
        return true;
    }

    uint64_t RetainedBytes() const noexcept override {
        uint64_t total = sizeof(*this);
        if (negative_) total = SaturatedAdd(total, negative_->RetainedBytes());
        if (nonNegative_) total = SaturatedAdd(total, nonNegative_->RetainedBytes());
        return total;
    }

    bool RequiresPhysicsReset() const noexcept override {
        return (negative_ && negative_->RequiresPhysicsReset()) ||
               (nonNegative_ && nonNegative_->RequiresPhysicsReset());
    }

    HistoryEffects Effects() const noexcept override {
        HistoryEffects fx = HistoryEffects::None;
        if (negative_) fx = fx | negative_->Effects();
        if (nonNegative_) fx = fx | nonNegative_->Effects();
        return fx;
    }

private:
    static uint64_t SaturatedAdd(uint64_t a, uint64_t b) noexcept {
        return b > UINT64_MAX - a ? UINT64_MAX : a + b;
    }

    struct Candidate final : PreparedHistoryChange {
        std::unique_ptr<PreparedHistoryChange> negative;
        std::unique_ptr<PreparedHistoryChange> nonNegative;
        uint64_t targetBytes = 0;
        bool hasTargetBytes = false;
        bool consumed = false;

        bool IsCurrent() const noexcept override {
            if (consumed) return false;
            if (negative && !negative->IsCurrent()) return false;
            if (nonNegative && !nonNegative->IsCurrent()) return false;
            return true;
        }

        void Publish() noexcept override {
            if (!IsCurrent()) std::terminate();
            PublishValidated();
        }

        void PublishValidated() noexcept override {
            consumed = true;
            // Publish non-negative native half first: its Publish() re-checks
            // live pose/layout via IsCurrent(), while NegativeChange::Publish()
            // updates negative keys and live modelPoses without re-checking.
            if (nonNegative) nonNegative->PublishValidated();
            if (negative) negative->PublishValidated();
        }

        bool TargetRetainedBytes(uint64_t& out) const noexcept override {
            if (!hasTargetBytes) return false;
            out = targetBytes;
            return true;
        }
    };

    MmsResult PrepareImpl(bool forward, SharedHistory* journal, bool record,
                          std::unique_ptr<PreparedHistoryChange>& out) {
        out.reset();
        if (!negative_ && !nonNegative_) return MMS_E_ARGUMENT;

        auto candidate = std::make_unique<Candidate>();
        const auto prepareOne = [&](const std::shared_ptr<HistoryChange>& part,
                                    std::unique_ptr<PreparedHistoryChange>& dest) -> MmsResult {
            if (!part) return MMS_OK;
            const MmsResult r = journal
                ? part->PrepareInitial(*journal, record, dest)
                : part->Prepare(forward, dest);
            if (r != MMS_OK) return r;
            if (!dest) return MMS_E_NOT_READY;
            return MMS_OK;
        };

        if (const MmsResult r = prepareOne(negative_, candidate->negative); r != MMS_OK) return r;
        if (const MmsResult r = prepareOne(nonNegative_, candidate->nonNegative); r != MMS_OK) return r;

        uint64_t bytes = sizeof(*this);
        const auto accumulate = [&](const std::shared_ptr<HistoryChange>& part,
                                    const std::unique_ptr<PreparedHistoryChange>& prep) {
            if (!part) return;
            uint64_t partTarget = 0;
            if (prep && prep->TargetRetainedBytes(partTarget)) {
                candidate->hasTargetBytes = true;
                bytes = SaturatedAdd(bytes, partTarget);
            } else {
                bytes = SaturatedAdd(bytes, part->RetainedBytes());
            }
        };
        accumulate(negative_, candidate->negative);
        accumulate(nonNegative_, candidate->nonNegative);
        candidate->targetBytes = bytes;

        if (!candidate->IsCurrent()) return MMS_E_STALE;
        out = std::move(candidate);
        return MMS_OK;
    }

    std::shared_ptr<HistoryChange> negative_;
    std::shared_ptr<HistoryChange> nonNegative_;
};

} // namespace mikumikustudio::plugins
