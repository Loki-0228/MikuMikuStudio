#include "ui_paint.hpp"
#include "ui_registry.hpp"
#include <array>
#include <cmath>
#include <map>
#include <utility>
#include <vector>

namespace mikumikustudio::plugins {
namespace {
constexpr size_t perClient = 16, totalLayers = 64;
constexpr uint64_t maxPixels = 4ull << 20, ownerPixels = 16ull << 20, totalPixels = 32ull << 20;
constexpr uint64_t maxWork = 16ull << 20;

bool ValidTarget(const MmsUiTargetRefV1* t) {
    return Valid(t) && t->element && t->instanceGeneration && t->projectEpoch;
}
bool SameTarget(const MmsUiTargetRefV1& a, const MmsUiTargetRefV1& b) {
    return a.element == b.element && a.instanceGeneration == b.instanceGeneration && a.projectEpoch == b.projectEpoch;
}
uint64_t Area(const RECT& r) {
    return uint64_t(r.right - r.left) * uint64_t(r.bottom - r.top);
}

// The paint DC only ever reads a fully compiled, premultiplied top-down DIB.
// Keep the writable staging image separate from every published layer.
struct Image {
    HDC dc = nullptr;
    HBITMAP bitmap = nullptr;
    HGDIOBJ previous = nullptr;
    uint32_t* pixels = nullptr;
    int width = 0, height = 0;
    bool queued = false;
    Image(int w, int h) : width(w), height(h) {
        BITMAPINFO info{};
        auto& b = info.bmiHeader;
        b.biSize = sizeof(b);
        b.biWidth = w;
        b.biHeight = -h;
        b.biPlanes = 1;
        b.biBitCount = 32;
        b.biCompression = BI_RGB;
        dc = CreateCompatibleDC(nullptr);
        if (!dc) return;
        void* bits = nullptr;
        bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!bitmap) return;
        previous = SelectObject(dc, bitmap);
        if (previous && previous != HGDI_ERROR) pixels = static_cast<uint32_t*>(bits);
    }
    Image(const Image&) = delete;
    Image& operator=(const Image&) = delete;
    ~Image() {
        if (previous && previous != HGDI_ERROR) SelectObject(dc, previous);
        if (bitmap) DeleteObject(bitmap);
        if (dc) DeleteDC(dc);
    }
    void Clear() {
        if (queued) { GdiFlush(); queued = false; }
        std::fill_n(pixels, size_t(width) * height, 0u);
    }
};
struct Layer {
    UiClient* owner = nullptr;
    MmsUiTargetRefV1 target{};
    uint64_t revision = 0;
    RECT damage{};
    std::unique_ptr<Image> image;
};

// Only the base and the two preview slots have semantic hit geometry.
// Keep ordinary retained layers independent of the canvas part count.
struct CanvasParts {
    std::array<MmsUiCanvasPartV1, 4> parts{};
    uint32_t count = 0;
    bool fullFrame = false;

    MmsResult Copy(const MmsUiCanvasFrameV1& frame, const MmsUiGeometrySnapshotV1& view,
                   const HostCurveClip& clip, size_t canvasSlot) noexcept {
        if (frame.reserved || (frame.partCount && !frame.parts) || frame.partCount > parts.size())
            return MMS_E_ARGUMENT;
        for (uint32_t i = 0; i < frame.partCount; ++i) {
            parts[i] = frame.parts[i];
            const auto& p = parts[i];
            if (p.reserved || !UiPaintLayers::ValidCanvasPartId(canvasSlot, p.id) ||
                !(0 <= p.left && p.left <= p.center.x && p.center.x < p.right && p.right <= view.widthDip &&
                  0 <= p.top && p.top <= p.center.y && p.center.y < p.bottom && p.bottom <= view.heightDip))
                return MMS_E_ARGUMENT;
            for (uint32_t j = 0; j < i; ++j)
                if (parts[j].id == p.id) return MMS_E_ARGUMENT;
        }
        // Validate in full canvas coordinates first. Only centers in the
        // published clip can authorize a lookup. Do not move a hidden grip.
        const double scale = view.targetDpi / 96.0;
        const double right = (clip.rightPx - view.originPx.x) / scale;
        const double bottom = (clip.bottomPx - view.originPx.y) / scale;
        for (uint32_t i = 0; i < frame.partCount; ++i) {
            auto& p = parts[i];
            if (p.center.x >= right || p.center.y >= bottom) continue;
            p.right = (std::min)(p.right, right);
            p.bottom = (std::min)(p.bottom, bottom);
            if (count != i) parts[count] = p;
            ++count;
        }
        fullFrame = true;
        return MMS_OK;
    }
};

uint32_t Premultiply(uint32_t rgba) {
    const auto a = rgba >> 24;
    const auto component = [a](uint32_t value) { return ((value & 255) * a + 127) / 255; };
    return (a << 24) | (component(rgba) << 16) | (component(rgba >> 8) << 8) | component(rgba >> 16);
}
void Over(uint32_t& dest, uint32_t color) {
    if (!dest || color >= 0xff000000u) { dest = color; return; }
    const auto inverse = 255 - (color >> 24);
    const auto scale = [inverse](uint32_t v) { return ((v & 255) * inverse + 127) / 255; };
    dest = color + (scale(dest >> 24) << 24) + (scale(dest >> 16) << 16) + (scale(dest >> 8) << 8) + scale(dest);
}
struct Primitive {
    RECT bounds;
    uint32_t color;
    bool line;
    POINT a, b;

    void Draw(Image& image, const RECT& origin) const {
        const auto pixel = [&](LONG x, LONG y) {
            return image.pixels + size_t(y - origin.top) * image.width + (x - origin.left);
        };
        if (!line) {
            for (LONG y = bounds.top; y < bounds.bottom; ++y) {
                auto row = pixel(bounds.left, y);
                const auto n = bounds.right - bounds.left;
                if (color >= 0xff000000u) std::fill_n(row, n, color);
                else for (LONG i = 0; i < n; ++i) Over(row[i], color);
            }
            return;
        }
        // Step only the visible interval of the major axis. Rounding from
        // the original endpoints keeps the line phase across clip edges.
        const bool steep = std::abs(b.y - a.y) > std::abs(b.x - a.x);
        POINT start = a, end = b;
        if (steep) { std::swap(start.x, start.y); std::swap(end.x, end.y); }
        if (start.x > end.x) std::swap(start, end);
        const LONG dx = end.x - start.x;
        const auto dy = int64_t(end.y) - start.y;
        const LONG lo = steep ? bounds.top : bounds.left, hi = steep ? bounds.bottom : bounds.right;
        for (LONG x = lo; x < hi; ++x) {
            const LONG y = start.y + (dx ? LONG(((x - start.x) * dy + (dy < 0 ? -dx : dx) / 2) / dx) : 0);
            const POINT p = steep ? POINT{y,x} : POINT{x,y};
            if (p.x >= bounds.left && p.x < bounds.right && p.y >= bounds.top && p.y < bounds.bottom)
                Over(*pixel(p.x, p.y), color);
        }
    }
};

// Resolve all coordinates before publishing. Restrict even off-screen
// endpoints so coordinate conversion and line arithmetic cannot overflow.
MmsResult Compile(const MmsUiPaintListV1& list, const MmsUiGeometrySnapshotV1& view,
                  std::vector<Primitive>& out, RECT& damage) {
    out.clear();
    out.reserve(list.count);
    const double scale = view.targetDpi / 96.0;
    const auto bounded = [](double x) { return std::isfinite(x) && std::abs(x) <= 16777216.0; };
    if (!bounded(view.originPx.x) || !bounded(view.originPx.y) ||
        !bounded(view.widthDip * scale) || !bounded(view.heightDip * scale)) return MMS_E_UNSUPPORTED;
    const LONG left = LONG(view.originPx.x), top = LONG(view.originPx.y);
    std::array<RECT, MMS_UI_PAINT_MAX_CLIPS + 1> clips;
    clips[0] = {left, top, left + std::lround(view.widthDip * scale), top + std::lround(view.heightDip * scale)};
    uint32_t depth = 0;
    uint64_t work = 0;
    for (uint32_t i = 0; i < list.count; ++i) {
        const auto c = list.commands[i];
        if (c.kind == MMS_UI_PAINT_POP_CLIP) {
            if (!depth || c.rgba || c.x0 || c.y0 || c.x1 || c.y1) return MMS_E_ARGUMENT;
            --depth;
            continue;
        }
        const auto x0 = c.x0 * scale, y0 = c.y0 * scale, x1 = c.x1 * scale, y1 = c.y1 * scale;
        if (!bounded(x0) || !bounded(y0) || !bounded(x1) || !bounded(y1)) return MMS_E_ARGUMENT;
        Primitive op{};
        RECT r{};
        if (c.kind == MMS_UI_PAINT_LINE) {
            op.line = true;
            op.a = {left + std::lround(x0), top + std::lround(y0)};
            op.b = {left + std::lround(x1), top + std::lround(y1)};
            r = {std::min(op.a.x, op.b.x), std::min(op.a.y, op.b.y),
                 std::max(op.a.x, op.b.x) + 1, std::max(op.a.y, op.b.y) + 1};
        } else {
            if (x1 <= x0 || y1 <= y0) return MMS_E_ARGUMENT;
            // Match local DIP hit tests at integer client pixels. An exact
            // pixel boundary must survive a DIP -> pixel round trip.
            const auto edge = [scale](double scaled, double dip) {
                const auto first = LONG(std::floor(scaled));
                return first + (first / scale < dip);
            };
            r = {left + edge(x0, c.x0), top + edge(y0, c.y0),
                 left + edge(x1, c.x1), top + edge(y1, c.y1)};
            if (c.kind == MMS_UI_PAINT_PUSH_CLIP) {
                if (c.rgba || depth >= MMS_UI_PAINT_MAX_CLIPS) return MMS_E_ARGUMENT;
                IntersectRect(&clips[depth + 1], &clips[depth], &r);
                ++depth;
                continue;
            }
            if (c.kind != MMS_UI_PAINT_FILL_RECT) return MMS_E_ARGUMENT;
        }
        if (!(c.rgba >> 24) || !IntersectRect(&op.bounds, &clips[depth], &r)) continue;
        op.color = Premultiply(c.rgba);
        work += op.line ? uint64_t(std::max(op.bounds.right - op.bounds.left, op.bounds.bottom - op.bounds.top))
                        : Area(op.bounds);
        if (work > maxWork) return MMS_E_MEMORY;
        UnionRect(&damage, &damage, &op.bounds);
        if (Area(damage) > maxPixels) return MMS_E_MEMORY;
        out.push_back(op);
    }
    return depth ? MMS_E_ARGUMENT : MMS_OK;
}
}

struct UiPaintLayers::Impl {
    explicit Impl(UiRegistry& r) : registry(r) {}
    UiRegistry& registry;
    const DWORD thread = GetCurrentThreadId();
    HWND main = nullptr;
    std::map<MmsHandle, Layer> layers;
    std::vector<Primitive> scratch;
    std::unique_ptr<Image> spare;
    Layer preview, staged;
    std::array<Layer, UiPaintLayers::kCanvasSlots> canvases;
    CanvasParts previewParts, stagedParts;
    std::array<CanvasParts, UiPaintLayers::kCanvasSlots> canvasParts;
    std::array<uint64_t, UiPaintLayers::kCanvasSlots> presentationRevisions{};

    bool ShowsPreview(size_t slot) const noexcept {
        return slot < canvases.size() && canvases[slot].image && preview.image &&
               canvases[slot].revision == preview.revision &&
               SameTarget(canvases[slot].target, preview.target);
    }
    bool ShowsAnyPreview() const noexcept {
        for (size_t s = 0; s < canvases.size(); ++s) if (ShowsPreview(s)) return true;
        return false;
    }
    void AdvancePresentation(size_t slot) noexcept {
        if (slot < presentationRevisions.size() && presentationRevisions[slot] < UINT64_MAX)
            ++presentationRevisions[slot];
    }

    MmsResult Check(const UiClient& client, bool transient) const {
        if (GetCurrentThreadId() != thread) return MMS_E_THREAD;
        if (client.registry != &registry) return MMS_E_ARGUMENT;
        if (client.stopping) return MMS_E_NOT_READY;
        if (!transient && (registry.InCallback() || registry.Refresh().ReadOnlyCause())) return MMS_E_BUSY;
        return MMS_OK;
    }
    MmsResult Damage(const RECT& old, const RECT& next) const noexcept {
        return main ? registry.Refresh().PaintDamage(main, old, next) : MMS_OK;
    }
    bool Current(const Layer& layer) const noexcept {
        MmsUiGeometrySnapshotV1 g{};
        return layer.owner && !layer.owner->stopping &&
            registry.Catalog().PaintGeometry(layer.target, layer.revision, g) == MMS_OK;
    }
    void Clear(Layer& layer) noexcept {
        if (layer.image) Damage(layer.damage, {});
        layer.image.reset();
        layer.damage = {};
        layer.revision = 0;
    }
    void ResetPreview() noexcept {
        std::array<bool, UiPaintLayers::kCanvasSlots> restore{};
        for (size_t s = 0; s < canvases.size(); ++s) restore[s] = ShowsPreview(s);
        staged = {};
        Clear(preview);
        preview = {};
        stagedParts = previewParts = {};
        for (size_t s = 0; s < canvases.size(); ++s) if (restore[s]) AdvancePresentation(s);
    }
    MmsResult Replace(Layer& slot, Layer&& next) noexcept {
        if (auto r = Damage(slot.damage, next.damage)) return r;
        if (slot.image && Area(slot.damage) <= 262144) spare = std::move(slot.image);
        slot = std::move(next);
        return MMS_OK;
    }
    MmsResult Create(UiClient& client, const MmsUiTargetRefV1* target, uint64_t revision, MmsHandle* out) {
        if (auto r = Check(client, false)) return r;
        if (!out || !ValidTarget(target) || !revision) return MMS_E_ARGUMENT;
        MmsUiGeometrySnapshotV1 view{};
        if (auto r = registry.Catalog().PaintGeometry(*target, revision, view)) return r;
        if (layers.size() >= totalLayers || std::count_if(layers.begin(), layers.end(),
                [&](const auto& pair) { return pair.second.owner == &client; }) >= perClient) return MMS_E_MEMORY;
        MmsHandle handle = 0;
        if (auto r = registry.Catalog().ReservePresentationHandle(handle)) return r;
        if (!layers.emplace(handle, Layer{&client,*target,revision}).second) return MMS_E_FAILED;
        *out = handle;
        return MMS_OK;
    }
    MmsResult Destroy(UiClient& client, MmsHandle id) {
        if (auto r = Check(client, false)) return r;
        if (!id) return MMS_E_ARGUMENT;
        auto it = layers.find(id);
        if (it == layers.end()) return MMS_E_NOT_FOUND;
        if (it->second.owner != &client) return MMS_E_ARGUMENT;
        if (auto r = Damage(it->second.damage, {})) return r;
        layers.erase(it);
        return MMS_OK;
    }
    MmsResult Submit(UiClient& client, MmsHandle id, const MmsUiPaintListV1* list, bool transient,
                     const MmsUiCanvasFrameV1* frame = nullptr, size_t canvasSlot = UiPaintLayers::kCanvasCurve) {
        if (auto r = Check(client, transient)) return r;
        const bool base = frame && !transient;
        if ((frame && canvasSlot >= canvases.size()) || (!base && !id) || !Valid(list) ||
            !ValidTarget(&list->target) || !list->geometryRevision || list->reserved ||
            list->count > MMS_UI_PAINT_MAX_COMMANDS || (list->count && !list->commands)) return MMS_E_ARGUMENT;
        Layer* slot = &preview;
        if (base) {
            if (!main || !IsWindow(main)) return MMS_E_NOT_READY;
            slot = &canvases[canvasSlot];
        } else if (transient) {
            if (auto r = registry.Input().PreviewTarget(client, id, list->target, list->geometryRevision)) return r;
        } else {
            const auto it = layers.find(id);
            if (it == layers.end()) return MMS_E_NOT_FOUND;
            slot = &it->second;
            if (slot->owner != &client || slot->target.element != list->target.element) return MMS_E_ARGUMENT;
            if (!SameTarget(slot->target, list->target)) return MMS_E_STALE;
        }
        MmsUiGeometrySnapshotV1 view{};
        HostCurveClip clip{};
        if (auto r = registry.Catalog().PaintGeometry(list->target, list->geometryRevision, view, frame ? &clip : nullptr))
            return r;
        CanvasParts parts;
        if (frame) {
            // Certify full opacity without scanning the DIB on each paint.
            if (!list->count) return MMS_E_ARGUMENT;
            const auto& first = list->commands[0];
            if (first.kind != MMS_UI_PAINT_FILL_RECT || (first.rgba >> 24) != 255 ||
                first.x0 != 0 || first.y0 != 0 || first.x1 != view.widthDip || first.y1 != view.heightDip)
                return MMS_E_ARGUMENT;
            if (auto r = parts.Copy(*frame, view, clip, canvasSlot)) return r;
        }
        Layer candidate{&client, view.target, view.geometryRevision};
        if (auto r = Compile(*list, view, scratch, candidate.damage)) return r;
        if (frame && scratch.empty()) return MMS_E_NOT_READY;
        if (!scratch.empty()) {
            uint64_t all = Area(candidate.damage), owned = all;
            const auto count = [&](const Layer& layer) {
                if (&layer == slot || !layer.image) return;
                all += Area(layer.damage);
                if (layer.owner == &client) owned += Area(layer.damage);
            };
            count(preview);
            for (const auto& c : canvases) count(c);
            for (const auto& pair : layers) count(pair.second);
            if (owned > ownerPixels || all > totalPixels) return MMS_E_MEMORY;
            const auto& box = candidate.damage;
            const int w = box.right - box.left, h = box.bottom - box.top;
            if (spare && spare->width == w && spare->height == h) candidate.image = std::move(spare);
            else candidate.image = std::make_unique<Image>(w, h);
            if (!candidate.image->pixels) return MMS_E_MEMORY;
            candidate.image->Clear();
            for (const auto& op : scratch) op.Draw(*candidate.image, box);
        }
        if (!transient) {
            if (auto r = Replace(*slot, std::move(candidate))) return r;
            if (base) {
                canvasParts[canvasSlot] = parts;
                if (!ShowsPreview(canvasSlot)) AdvancePresentation(canvasSlot);
            }
            return MMS_OK;
        }
        // WM_PAINT can be pumped synchronously inside a callback. A press
        // which ultimately passes through must never expose a partial draft.
        staged = std::move(candidate);
        stagedParts = parts;
        return MMS_OK;
    }
};

UiPaintLayers::UiPaintLayers(UiRegistry& r) : impl_(std::make_unique<Impl>(r)) {}
UiPaintLayers::~UiPaintLayers() = default;
void UiPaintLayers::Bind(HWND window) noexcept {
    if (GetCurrentThreadId() != impl_->thread || window == impl_->main) return;
    for (size_t s = 0; s < kCanvasSlots; ++s) ClearCanvas(s);
    impl_->ResetPreview();
    for (auto& pair : impl_->layers) impl_->Clear(pair.second);
    impl_->main = window;
}
HWND UiPaintLayers::Window() const noexcept {
    return GetCurrentThreadId() == impl_->thread ? impl_->main : nullptr;
}
void UiPaintLayers::Validate() noexcept {
    if (GetCurrentThreadId() != impl_->thread) return;
    for (size_t s = 0; s < kCanvasSlots; ++s)
        if (impl_->canvases[s].image && !impl_->Current(impl_->canvases[s])) ClearCanvas(s);
    for (auto& [id, layer] : impl_->layers)
        if (layer.image && !impl_->Current(layer)) impl_->Clear(layer);
    if ((impl_->staged.owner && !impl_->Current(impl_->staged)) ||
        (impl_->preview.owner && !impl_->Current(impl_->preview))) impl_->ResetPreview();
}
void UiPaintLayers::Retire(UiClient& client) noexcept {
    if (GetCurrentThreadId() != impl_->thread) return;
    for (size_t s = 0; s < kCanvasSlots; ++s)
        if (impl_->canvases[s].owner == &client) ClearCanvas(s);
    if (impl_->staged.owner == &client || impl_->preview.owner == &client) impl_->ResetPreview();
    for (auto it = impl_->layers.begin(); it != impl_->layers.end();) {
        if (it->second.owner != &client) { ++it; continue; }
        impl_->Clear(it->second);
        it = impl_->layers.erase(it);
    }
}
void UiPaintLayers::EndPreview() noexcept {
    if (impl_->preview.owner || impl_->staged.owner) impl_->ResetPreview();
}
void UiPaintLayers::AcceptPreview() noexcept {
    if (!impl_->staged.owner) return;
    auto next = std::exchange(impl_->staged, Layer{});
    std::array<bool, kCanvasSlots> wasVisible{};
    for (size_t s = 0; s < kCanvasSlots; ++s) wasVisible[s] = impl_->ShowsPreview(s);
    if (!impl_->Current(next) || impl_->Replace(impl_->preview, std::move(next))) return;
    impl_->previewParts = impl_->stagedParts;
    for (size_t s = 0; s < kCanvasSlots; ++s)
        if (wasVisible[s] || impl_->ShowsPreview(s)) impl_->AdvancePresentation(s);
}
MmsResult UiPaintLayers::SetCanvas(UiClient& owner, const MmsUiCanvasFrameV1& frame, MmsHandle previewRegion, size_t slot) {
    return impl_->Submit(owner, previewRegion, &frame.paint, previewRegion != 0, &frame, slot);
}
MmsResult UiPaintLayers::ReadCanvasMap(MmsUiCanvasMapV1& out, const MmsUiCanvasPartV1*& parts, size_t slot) const noexcept {
    if (GetCurrentThreadId() != impl_->thread) return MMS_E_THREAD;
    if (slot >= kCanvasSlots || !impl_->canvases[slot].image) return MMS_E_NOT_FOUND;
    if (impl_->presentationRevisions[slot] == UINT64_MAX) return MMS_E_NOT_READY;
    const bool preview = impl_->ShowsPreview(slot);
    if (preview && !impl_->registry.Input().PreviewCurrent()) return MMS_E_STALE;
    const auto& visible = preview ? impl_->previewParts : impl_->canvasParts[slot];
    out.presentationRevision = impl_->presentationRevisions[slot];
    out.flags = preview ? MMS_UI_CANVAS_MAP_PREVIEW : 0;
    out.partCount = visible.count;
    parts = visible.parts.data();
    return MMS_OK;
}
bool UiPaintLayers::HasCanvas(size_t slot) const noexcept {
    return slot < kCanvasSlots && bool(impl_->canvases[slot].image);
}
bool UiPaintLayers::HasAnyCanvas() const noexcept {
    for (size_t s = 0; s < kCanvasSlots; ++s) if (impl_->canvases[s].image) return true;
    return false;
}
void UiPaintLayers::ClearCanvas(size_t slot) noexcept {
    if (slot >= kCanvasSlots) return;
    impl_->Clear(impl_->canvases[slot]);
    impl_->canvases[slot] = {};
    impl_->canvasParts[slot] = {};
}
bool UiPaintLayers::CopyCanvas(HDC dc, const RECT& dirty, const RECT& bounds, size_t slot) noexcept {
    if (slot >= kCanvasSlots) return false;
    // An opaque replacement preview needs one checked copy, with the same
    // fallback as a failed base frame. Only ordinary overlays require blending.
    const bool preview = impl_->previewParts.fullFrame && impl_->ShowsPreview(slot) &&
                         impl_->registry.Input().PreviewCurrent();
    auto& layer = preview ? impl_->preview : impl_->canvases[slot];
    if (!dc || !layer.image || !EqualRect(&bounds, &layer.damage)) return false;
    RECT box{};
    if (!IntersectRect(&box, &dirty, &bounds)) return true;
    layer.image->queued = true;
    return BitBlt(dc, box.left, box.top, box.right - box.left, box.bottom - box.top, layer.image->dc,
                  box.left - bounds.left, box.top - bounds.top, SRCCOPY) != FALSE;
}
void UiPaintLayers::Replay(HDC dc, const RECT& dirty) noexcept {
    if (!dc || GetCurrentThreadId() != impl_->thread || (impl_->layers.empty() && !impl_->preview.image)) return;
    const auto replay = [&](const Layer& layer) {
        RECT box{};
        if (!layer.image || !IntersectRect(&box, &layer.damage, &dirty) ||
            !RectVisible(dc, &box) || !impl_->Current(layer)) return;
        const int w = box.right - box.left, h = box.bottom - box.top;
        layer.image->queued = true;
        GdiAlphaBlend(dc, box.left, box.top, w, h, layer.image->dc,
                      box.left - layer.damage.left, box.top - layer.damage.top, w, h,
                      BLENDFUNCTION{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA});
    };
    for (const auto& pair : impl_->layers) {
        bool covered = false;
        for (const auto& c : impl_->canvases)
            if (c.image && SameTarget(pair.second.target, c.target)) { covered = true; break; }
        if (covered) continue;
        replay(pair.second);
    }
    // A scroll can precede the next pointer message. Suppress obsolete
    // feedback here without dispatching plugin cancellation from WM_PAINT.
    if (impl_->preview.image && !impl_->previewParts.fullFrame && impl_->registry.Input().PreviewCurrent())
        replay(impl_->preview);
}
MmsUiPaintApiV1 UiPaintLayers::Api(UiClient& client) {
    MmsUiPaintApiV1 api{Header<MmsUiPaintApiV1>(), &client};
#define PAINT_CALL(expr) \
    if (!context) return MMS_E_ARGUMENT; \
    auto& c = *static_cast<UiClient*>(context); \
    if (!c.registry) return MMS_E_NOT_READY; \
    auto& paint = *c.registry->Paint().impl_; \
    return Boundary([&] { return (expr); })
    api.createLayer = [](void* context, const MmsUiTargetRefV1* t, uint64_t revision, MmsHandle* out) {
        PAINT_CALL(paint.Create(c, t, revision, out));
    };
    api.submit = [](void* context, MmsHandle layer, const MmsUiPaintListV1* list) {
        PAINT_CALL(paint.Submit(c, layer, list, false));
    };
    api.destroyLayer = [](void* context, MmsHandle layer) {
        PAINT_CALL(paint.Destroy(c, layer));
    };
    api.preview = [](void* context, MmsHandle region, const MmsUiPaintListV1* list) {
        PAINT_CALL(paint.Submit(c, region, list, true));
    };
#undef PAINT_CALL
    return api;
}
}
