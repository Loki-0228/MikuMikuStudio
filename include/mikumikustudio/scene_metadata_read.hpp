#pragma once

namespace mikumikustudio {
class MMDApp;

namespace scene_metadata_read_detail {
inline thread_local const MMDApp* current = nullptr;
}

// Host-only declaration that the current source object/identity tables remain
// stable throughout a synchronous callback window. This grants metadata reads
// only: it does not change mutation/layout flags, grant thread ownership, allow
// recovery reads, or authorize scene snapshots, geometry access or edits.
class ScopedSceneMetadataRead {
    const MMDApp* previous_;
public:
    explicit ScopedSceneMetadataRead(MMDApp& app) noexcept
        : previous_(scene_metadata_read_detail::current) {
        scene_metadata_read_detail::current = &app;
    }
    ~ScopedSceneMetadataRead() noexcept { scene_metadata_read_detail::current = previous_; }
    ScopedSceneMetadataRead(const ScopedSceneMetadataRead&) = delete;
    ScopedSceneMetadataRead& operator=(const ScopedSceneMetadataRead&) = delete;
    ScopedSceneMetadataRead(ScopedSceneMetadataRead&&) = delete;
    ScopedSceneMetadataRead& operator=(ScopedSceneMetadataRead&&) = delete;
};

inline bool SceneMetadataReadAllowed(const MMDApp* app) noexcept {
    return app && scene_metadata_read_detail::current == app;
}
inline bool SceneMetadataReadAllowed(const MMDApp& app) noexcept {
    return SceneMetadataReadAllowed(&app);
}
}
