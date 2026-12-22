#pragma once
#include "common.hpp"
#include <mms/ui_workspace.h>

namespace mikumikustudio::plugins {
class UiRegistry;
struct UiClient;

class UiPaintLayers {
    struct Impl;
    std::unique_ptr<Impl> impl_;
public:
    static constexpr size_t kCanvasCurve = 0;
    static constexpr size_t kCanvasTimelineGrid = 1;
    static constexpr size_t kCanvasTimelineRuler = 2;
    static constexpr size_t kCanvasTimelineTracks = 3;
    static constexpr size_t kCanvasSlots = 4;
    static constexpr bool ValidCanvasPartId(size_t slot, uint32_t id) noexcept {
        switch (slot) {
        case kCanvasCurve:
            return id == MMS_UI_CURVE_FIRST || id == MMS_UI_CURVE_SECOND;
        case kCanvasTimelineRuler:
            return id == MMS_UI_TIMELINE_PART_PLAYHEAD || id == MMS_UI_TIMELINE_PART_PLAYHEAD_LINE ||
                   id == MMS_UI_TIMELINE_PART_RULER_TRACK;
        case kCanvasTimelineGrid:
            return id == MMS_UI_TIMELINE_PART_GRID_PLAYHEAD || id == MMS_UI_TIMELINE_PART_SELECTION_BOX ||
                   id == MMS_UI_TIMELINE_PART_ANCHOR_KEY || id == MMS_UI_TIMELINE_PART_DRAG_PREVIEW;
        case kCanvasTimelineTracks:
            return id == MMS_UI_TIMELINE_PART_ACTIVE_TRACK || id == MMS_UI_TIMELINE_PART_TRACK_HEADER;
        default:
            return false;
        }
    }
    explicit UiPaintLayers(UiRegistry&);
    ~UiPaintLayers();
    MmsUiPaintApiV1 Api(UiClient&);
    void Bind(HWND) noexcept;
    HWND Window() const noexcept;
    MmsResult SetCanvas(UiClient&, const MmsUiCanvasFrameV1&, MmsHandle previewRegion = 0, size_t slot = kCanvasCurve);
    // Internal storage is borrowed only for the synchronous geometry query.
    MmsResult ReadCanvasMap(MmsUiCanvasMapV1&, const MmsUiCanvasPartV1*& parts, size_t slot = kCanvasCurve) const noexcept;
    bool HasCanvas(size_t slot = kCanvasCurve) const noexcept;
    bool HasAnyCanvas() const noexcept;
    bool CopyCanvas(HDC, const RECT& dirty, const RECT& bounds, size_t slot = kCanvasCurve) noexcept;
    void ClearCanvas(size_t slot = kCanvasCurve) noexcept;
    void Replay(HDC, const RECT&) noexcept;
    void Validate() noexcept;
    void Retire(UiClient&) noexcept;
    void EndPreview() noexcept;
    void AcceptPreview() noexcept;
};
}
