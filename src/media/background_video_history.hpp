#pragma once
#include "mikumikustudio/build_profile.hpp"
#if !MMD_ORIGINAL_PROFILE
#include "mikumikustudio/native_media.hpp"
#include "mikumikustudio/cache_files.hpp"
#include "../io/cache_source_registry.hpp"
#include <array>
#include <cstdint>
#include <memory>

namespace mikumikustudio {
class MMDApp;
namespace media {

struct BackgroundVideoAsset {
    cache_business::SourceId sourceId{};
    std::shared_ptr<const cache_files::RawSourceLease> pinnedLease;
    std::array<wchar_t, 256> displayPath{};
    int width = 0;
    int height = 0;
    double duration = 0.0;
    bool hasSourceId = false;
};

struct BackgroundVideoStateSnapshot {
    bool hasVideo = false;
    bool isModern = false;
    std::shared_ptr<const BackgroundVideoAsset> asset;
    std::array<wchar_t, 256> path{};
    int width = 0;
    int height = 0;
    long startFrame = 0;
    long endFrame = 0;
    bool thirtyFps = true;
    std::int32_t offsetX = 0;
    std::int32_t offsetY = 0;
    float scale = 1.0f;
    std::uint8_t enabled = 0;
};

std::shared_ptr<const BackgroundVideoAsset> CurrentBackgroundVideoAsset(MMDApp* app) noexcept;
void SetCurrentBackgroundVideoAsset(MMDApp* app, std::shared_ptr<const BackgroundVideoAsset> asset) noexcept;
void ClearCurrentBackgroundVideoAsset(MMDApp* app) noexcept;

// Commit a prepared modern background video replacement through SharedHistory
// when a NativeHistory runtime is bound to app. Returns true if committed via
// SharedHistory (including publishing the new state), false if no history
// runtime is bound (caller should publish directly). On history refusal, sets
// refused=true so caller preserves the previous video.
bool TryCommitBackgroundVideoHistory(
    MMDApp& app,
    const BackgroundVideoStateSnapshot& beforeState,
    const BackgroundVideoStateSnapshot& afterState,
    PreparedVideo& preparedCandidate,
    bool& refused) noexcept;

}  // namespace media
}  // namespace mikumikustudio
#endif
