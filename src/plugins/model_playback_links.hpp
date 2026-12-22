#pragma once

#include "mikumikustudio/model_duplicate.hpp"

#if !MMD_ORIGINAL_PROFILE
namespace mikumikustudio::model_duplicate {

// Resolve editor identities before the sampling world replaces the model
// slots. Private copies never acquire or retire editor object identities.
class PlaybackLinks {
    struct Binding {
        unsigned char* source;
        unsigned char* copy;
        int copySlot;
        int frameOffset;
    };
    std::vector<Binding> bindings_;
    const MMDApp* app_ = nullptr;
    const PlaybackLinks* previous_ = nullptr;
    friend void SyncLinkedModels(MMDApp*, double) noexcept;
public:
    PlaybackLinks(const MMDApp& app, unsigned char* const* copies);
    PlaybackLinks(const PlaybackLinks&) = delete;
    PlaybackLinks& operator=(const PlaybackLinks&) = delete;
    ~PlaybackLinks();
};

}  // namespace mikumikustudio::model_duplicate
#endif
