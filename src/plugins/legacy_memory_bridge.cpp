#include "mikumikustudio/legacy_memory_bridge.hpp"
#include "legacy_scene_memory.hpp"
#include "legacy_native_client.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/bone_key_pool.hpp"
#include "mikumikustudio/key_pool.hpp"
#include "mikumikustudio/bake_ui_lock.hpp"
#include "mikumikustudio/runtime_log.hpp"
#include <map>

namespace mikumikustudio::legacy_memory {
namespace {
struct Lease {
    std::unique_ptr<plugins::LegacySceneMemory> snapshot;
    HANDLE client = nullptr;
    ~Lease() { if (client) CloseHandle(client); }
};
thread_local std::map<HWND, std::vector<std::unique_ptr<Lease>>> leases;
constexpr size_t kTotalLimit = 1024ull * 1024 * 1024;

std::unique_ptr<plugins::LegacySceneMemory> Capture(MMDApp& app, bool geometry) {
    plugins::LegacyMemoryCapacities caps;
    for (size_t i = 0; i < 255; ++i) {
        const auto* model = static_cast<const mdl::ModelRecord*>(app.state.modelSlots[i]);
        if (model) caps.models[i] = {mdl::BoneKeyCapacity(*model), mdl::MorphKeyCapacity(*model), mdl::KeyPoolCapacity(model->displayKeys), mdl::BoneKeyPoolIdentity(model->boneKeys), mdl::MorphKeyPoolIdentity(model->morphKeys)};
        caps.accessories[i] = mdl::KeyPoolCapacity(app.AccessoryKeyTracks()[i]);
    }
    caps.camera = mdl::KeyPoolCapacity(static_cast<mdl::CameraKey*>(app.state.cameraKeyTrack));
    caps.light = mdl::KeyPoolCapacity(static_cast<mdl::LightKey*>(app.state.lightKeyTrack));
    caps.lightIdentity = mdl::KeyPoolIdentity(app.LightKeys());
    caps.shadow = mdl::KeyPoolCapacity(static_cast<mdl::SelfShadowKey*>(app.state.selfShadowKeyTrack));
    caps.gravity = mdl::KeyPoolCapacity(static_cast<mdl::GravityKey*>(app.state.gravityKeyTrack));
    return std::make_unique<plugins::LegacySceneMemory>(app.state, caps, app.SceneGeneration(), app.SceneRevision(), geometry,
        &app.SceneLight(), false, plugins::ProjectFacadeEditorFlags);
}
}

bool HandleMessage(MMDApp& app, HWND window, UINT message, WPARAM command, LPARAM argument, LRESULT& result) noexcept {
    static const UINT protocol = RegisterWindowMessageW(MMS_LEGACY_MEMORY_MESSAGE);
    if (message == WM_NCDESTROY) { leases.erase(window); return false; }
    if (!protocol || message != protocol) return false;
    result = 0;
    try {
        if (command == MMS_LEGACY_MEMORY_QUERY) { result = MMS_LEGACY_MEMORY_MAGIC; return true; }
        if (command == MMS_LEGACY_MEMORY_RELEASE) {
            const auto found = leases.find(window);
            if (found == leases.end()) return true;
            auto& entries = found->second;
            for (auto it = entries.begin(); it != entries.end(); ++it) {
                if (reinterpret_cast<LPARAM>(&(*it)->snapshot->Descriptor()) == argument) {
                    entries.erase(it); result = 1; break;
                }
            }
            return true;
        }
        if ((command != MMS_LEGACY_MEMORY_ACQUIRE && command != MMS_LEGACY_MEMORY_ACQUIRE_GEOMETRY) || app.SceneMutationInProgress() ||
            app.sceneRecoveryPending || app.PlaybackActive() || app.FrameStepPlayback() ||
            bake::UiLocked() || !IsWindowEnabled(window)) return true;
        auto& entries = leases[window];
        size_t bytes = 0;
        for (auto it = entries.begin(); it != entries.end();) {
            if ((*it)->client && WaitForSingleObject((*it)->client, 0) == WAIT_OBJECT_0) it = entries.erase(it);
            else { bytes += (*it)->snapshot->Bytes(); ++it; }
        }
        if (entries.size() >= 8 || bytes >= kTotalLimit) return true;
        auto lease = std::make_unique<Lease>();
        if (argument) {
            if (static_cast<uint64_t>(argument) > UINT32_MAX) return true;
            lease->client = OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(argument));
            if (!lease->client || WaitForSingleObject(lease->client, 0) != WAIT_TIMEOUT) return true;
        }
        lease->snapshot = Capture(app, command == MMS_LEGACY_MEMORY_ACQUIRE_GEOMETRY);
        if (lease->snapshot->Bytes() > kTotalLimit - bytes) return true;
        result = reinterpret_cast<LRESULT>(&lease->snapshot->Descriptor());
        entries.push_back(std::move(lease));
    } catch (const std::exception& error) {
        result = 0;
        runtime_log::Write("LEGACY_MEMORY %s", error.what());
        runtime_log::Trace("LEGACY_MEMORY %s", error.what());
    } catch (...) { result = 0; }
    return true;
}
}
