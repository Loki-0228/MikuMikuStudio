#include "background_video_history.hpp"
#if !MMD_ORIGINAL_PROFILE
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "../io/cache_source_capture.hpp"
#include "../plugins/background_identity.hpp"
#include "../plugins/history_runtime.hpp"
#include "../plugins/native_picture_gesture.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include <Windows.h>
#include <d3d9.h>
#include <vfw.h>
#include <cstring>
#include <cwchar>
#include <unordered_map>
#include <utility>

namespace mikumikustudio::media {
namespace {

std::unordered_map<MMDApp*, std::shared_ptr<const BackgroundVideoAsset>> g_activeVideoAssets;

void ClearAviHandlesAndSurface(MMDApp& app) noexcept {
    if (auto* reader = static_cast<PGETFRAME>(app.AviFrameReader())) {
        app.AviFrameReader() = nullptr;
        AVIStreamGetFrameClose(reader);
    }
    if (auto* stream = static_cast<PAVISTREAM>(app.AviStream())) {
        app.AviStream() = nullptr;
        AVIStreamRelease(stream);
    }
    if (auto* file = static_cast<PAVIFILE>(app.AviFile())) {
        app.AviFile() = nullptr;
        AVIFileRelease(file);
    }
    if (auto* surface = app.AviBackgroundSurface()) {
        app.AviBackgroundSurface() = nullptr;
        surface->Release();
    }
}

void ApplyVideoStateToApp(MMDApp& app, const BackgroundVideoStateSnapshot& target,
    PreparedVideo* preparedVideo) noexcept {
    plugins::background_identity::Mutation mutation(&app, false, true);
    plugins::CancelPictureGesture(app);

    if (target.hasVideo && target.isModern && preparedVideo && preparedVideo->IsReady()) {
        int w = target.width;
        int h = target.height;
        double dur = 0.0;
        std::wstring err;
        if (!ActivatePreparedVideo(&app, *preparedVideo, w, h, dur, err)) return;
        ClearAviHandlesAndSurface(app);
        SetCurrentBackgroundVideoAsset(&app, target.asset);
        CopyPathW(app.AviBackgroundPath(), target.path.data());
        app.AviFrameWidth() = target.width;
        app.AviFrameHeight() = target.height;
        app.AviStreamStartFrame() = target.startFrame;
        app.AviStreamEndFrame() = target.endFrame;
        app.AviUsesThirtyFpsTiming() = target.thirtyFps;
        app.AviOffsetX() = target.offsetX;
        app.AviOffsetY() = target.offsetY;
        app.AviScale() = target.scale;
        app.AviBackgroundEnabled() = target.enabled;
        if (auto menu = GetMenu(app.MainWindow())) {
            CheckMenuItem(menu, 0xD8, target.enabled ? MF_CHECKED : MF_UNCHECKED);
        }
        if (app.Renderer() && app.Renderer()->device) {
            AviBgOverlayRefresh(&app);
            if (!app.AviBackgroundEnabled()) {
                if (auto menu = GetMenu(app.MainWindow())) CheckMenuItem(menu, 0xD8, MF_UNCHECKED);
            }
        }
        return;
    }

    // Empty / cleared background video state.
    ReleaseVideo(&app);
    ClearAviHandlesAndSurface(app);
    ClearCurrentBackgroundVideoAsset(&app);
    app.AviBackgroundPath()[0] = L'\0';
    app.AviFrameWidth() = 0;
    app.AviFrameHeight() = 0;
    app.AviStreamStartFrame() = 0;
    app.AviStreamEndFrame() = 0;
    app.AviOffsetX() = 0;
    app.AviOffsetY() = 0;
    app.AviScale() = 1.0f;
    app.AviBackgroundEnabled() = 0;
    if (auto menu = GetMenu(app.MainWindow())) {
        CheckMenuItem(menu, 0xD8, MF_UNCHECKED);
    }
}

MmsResult PrepareTargetVideo(const BackgroundVideoStateSnapshot& target, PreparedVideo& out) noexcept {
    out.Reset();
    if (!target.hasVideo) return MMS_OK;
    if (!target.isModern) return MMS_E_UNSUPPORTED;

    std::wstring error;
    if (target.asset && target.asset->hasSourceId) {
        cache_files::RawSourceLease lease;
        const auto ar = cache_manager::AcquireApprovedVideoSource(target.asset->sourceId, lease);
        if (ar != cache_manager::VideoCaptureResult::Ok || !lease.IsValid()) {
            return MMS_E_FAILED;
        }
        return PrepareVideoFromSource(std::move(lease), out, error, 1024) ? MMS_OK : MMS_E_FAILED;
    }
    if (target.path[0]) {
        return PrepareVideo(target.path.data(), out, error, 1024) ? MMS_OK : MMS_E_FAILED;
    }
    return MMS_E_FAILED;
}

class VideoBackgroundChange final : public plugins::HistoryChange {
public:
    VideoBackgroundChange(MMDApp& app,
        BackgroundVideoStateSnapshot beforeState,
        BackgroundVideoStateSnapshot afterState,
        PreparedVideo initialPrepared)
        : app_(app),
          sceneGeneration_(app.SceneGeneration()),
          before_(std::move(beforeState)),
          after_(std::move(afterState)),
          initialPrepared_(std::move(initialPrepared)) {}

    MmsResult Prepare(bool forward, std::unique_ptr<plugins::PreparedHistoryChange>& out) override {
        out.reset();
        if (app_.SceneGeneration() != sceneGeneration_) return MMS_E_STALE;

        const auto& target = forward ? after_ : before_;
        PreparedVideo prepared;
        if (forward && !publishedOnce_ && initialPrepared_.IsReady()) {
            prepared = std::move(initialPrepared_);
        } else {
            const MmsResult r = PrepareTargetVideo(target, prepared);
            if (r != MMS_OK) return r;
        }

        auto candidate = std::make_unique<Candidate>(*this, forward, std::move(prepared));
        out = std::move(candidate);
        return MMS_OK;
    }

    std::uint64_t RetainedBytes() const noexcept override {
        return 4096;
    }

    bool RequiresPhysicsReset() const noexcept override { return false; }

    plugins::HistoryEffects Effects() const noexcept override {
        return plugins::HistoryEffects::ProjectData | plugins::HistoryEffects::Viewport;
    }

private:
    struct Candidate final : plugins::PreparedHistoryChange {
        VideoBackgroundChange& owner;
        bool forward;
        PreparedVideo prepared;
        bool consumed = false;

        Candidate(VideoBackgroundChange& o, bool f, PreparedVideo p)
            : owner(o), forward(f), prepared(std::move(p)) {}

        bool IsCurrent() const noexcept override {
            if (consumed) return false;
            if (owner.app_.SceneGeneration() != owner.sceneGeneration_) return false;
            const auto& target = forward ? owner.after_ : owner.before_;
            if (target.hasVideo && target.isModern && !prepared.IsReady()) return false;
            return true;
        }

        void Publish() noexcept override {
            if (!IsCurrent()) return;
            const auto& target = forward ? owner.after_ : owner.before_;
            ApplyVideoStateToApp(owner.app_, target, target.hasVideo ? &prepared : nullptr);
            owner.publishedOnce_ = true;
            consumed = true;
        }
    };

    MMDApp& app_;
    std::uint64_t sceneGeneration_ = 0;
    BackgroundVideoStateSnapshot before_;
    BackgroundVideoStateSnapshot after_;
    PreparedVideo initialPrepared_;
    bool publishedOnce_ = false;
};

}  // namespace

std::shared_ptr<const BackgroundVideoAsset> CurrentBackgroundVideoAsset(MMDApp* app) noexcept {
    const auto it = g_activeVideoAssets.find(app);
    return it != g_activeVideoAssets.end() ? it->second : nullptr;
}

void SetCurrentBackgroundVideoAsset(MMDApp* app, std::shared_ptr<const BackgroundVideoAsset> asset) noexcept {
    if (!app) return;
    try {
        if (asset) g_activeVideoAssets[app] = std::move(asset);
        else g_activeVideoAssets.erase(app);
    } catch (...) {}
}

void ClearCurrentBackgroundVideoAsset(MMDApp* app) noexcept {
    g_activeVideoAssets.erase(app);
}

bool TryCommitBackgroundVideoHistory(
    MMDApp& app,
    const BackgroundVideoStateSnapshot& beforeState,
    const BackgroundVideoStateSnapshot& afterState,
    PreparedVideo& preparedCandidate,
    bool& refused) noexcept {
    refused = false;
    auto* history = plugins::NativeHistory(&app);
    if (!history) return false;
    try {
        auto change = std::make_shared<VideoBackgroundChange>(
            app, beforeState, afterState, std::move(preparedCandidate));
        std::unique_ptr<plugins::SharedHistory::NativeTransaction> tx;
        const MmsResult prep = history->PrepareNative(
            plugins::NativeHistoryAction("Load Background Video", plugins::HistoryKind::Environment),
            change, tx, plugins::SharedHistory::NativeIntent::ExplicitCommit);
        if (prep != MMS_OK || !tx) {
            refused = true;
            return false;
        }
        const MmsResult commit = history->CommitNative(std::move(tx));
        if (commit != MMS_OK) {
            refused = true;
            return false;
        }
        plugins::RequestBoundHistoryUiRefresh(&app,
            plugins::HistoryEffects::ProjectData | plugins::HistoryEffects::Viewport);
        return true;
    } catch (...) {
        refused = true;
        return false;
    }
}

}  // namespace mikumikustudio::media
#endif
