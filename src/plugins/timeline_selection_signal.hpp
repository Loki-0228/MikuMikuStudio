#pragma once
#include "mikumikustudio/build_profile.hpp"

namespace mikumikustudio {
class MMDApp;
void RefreshModelMemberUi(MMDApp*, bool activeBoneChanged, int morphLane, bool panelOnly);
void RefreshRowSelectionUi(MMDApp*, bool activeChanged);
void PublishMorphPanelChange(MMDApp*, unsigned lane) noexcept;
namespace plugins {
void RememberBoneFocus(const void* model, int index) noexcept;
int LastBoneFocus(const void* model) noexcept;
// UI thread only. Coalesce a possible change, never call a plugin here.
// A snapshot may include provisional marks. The public selection event
// remains restricted to the settled logical set.
struct TimelineMarqueeCells {
    int firstFrame, firstColumn, endColumn, firstTrack, endTrack, firstAccessory, endAccessory;
    unsigned globalBands;
    bool select, additive;

    bool operator==(const TimelineMarqueeCells& other) const noexcept {
        return firstFrame == other.firstFrame && firstColumn == other.firstColumn && endColumn == other.endColumn &&
            firstTrack == other.firstTrack && endTrack == other.endTrack &&
            firstAccessory == other.firstAccessory && endAccessory == other.endAccessory &&
            globalBands == other.globalBands && select == other.select && additive == other.additive;
    }
};
#if MMD_ORIGINAL_PROFILE
inline void InvalidateTimelineSnapshot(MMDApp*, const TimelineMarqueeCells* = nullptr) noexcept {}
inline void NotifyTimelineSelectionChanged(MMDApp*) noexcept {}
inline void NotifyModelSelectionChanged(MMDApp*) noexcept {}
inline void NotifyRowSelectionChanged(MMDApp*) noexcept {}
#else
bool TrackingTimelineSnapshots(const MMDApp*) noexcept;
void InvalidateTimelineSnapshot(MMDApp*, const TimelineMarqueeCells* = nullptr) noexcept;
void NotifyTimelineSelectionChanged(MMDApp*) noexcept;
void NotifyModelSelectionChanged(MMDApp*) noexcept;
void NotifyRowSelectionChanged(MMDApp*) noexcept;
#endif
}
}
