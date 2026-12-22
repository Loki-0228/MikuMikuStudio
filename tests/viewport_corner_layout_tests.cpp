// MAINTENANCE: regression-keep; purpose and cleanup conditions in tests/README.md.
// ===========================================================================
// 操作柄四角停靠（viewport-control-corner）回归
//
// 目标名 viewport_corner_layout_tests（隐藏目标，主端在 CMakeLists.txt 注册）。
// 沿用 tests/coordinate_axis_tests.cpp 的做法：后台 WS_POPUP 窗口 + 真
// D3D9 设备 + 顶点回读，不截图、不前台、不弹窗。
//
// 覆盖：
//   1) 角落->锚点映射：四角 x scale{1,1.5,2} x 非零原点视窗，块包围盒四边
//      留白 10s、贴合对应角；右下角锚点严格等于移植现状。
//   2) 绘制位置：PrepareFrameSpriteOverlay 顶点回读，四角下旋转 / 位移 /
//      缩放行的四边形坐标与映射值一致（绘制与命中同源）。
//   3) 命中：生产视口命中检查在各角返回对应操作号，缩放行在
//      bone_scale::Enabled 为假时整行不命中。
//   4) 设置往返：临时 ini 四值读写一致、坏值回退 br、默认 br。
//
// 坐标系文字条同时验顶点回读与命中；缩放格额外核对纹理列与操作号。
// ===========================================================================
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <d3d9.h>
#include "mikumikustudio/d3d9_resource_pool.hpp"
#include <commctrl.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/viewport_corner_settings.hpp"
#include "mikumikustudio/viewport_tool_layout.hpp"
#include "mikumikustudio/frame_presentation.hpp"
#include "mikumikustudio/main_panel_layout.hpp"
#include "mikumikustudio/ui_scale.hpp"

namespace mikumikustudio { int ViewportToolAtPointForTest(MMDApp*); }

namespace {

int g_failures = 0;

void Check(bool condition, const char* what) {
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        ++g_failures;
    }
}

using mikumikustudio::MMDApp;
using mikumikustudio::MMDAppState;
using mikumikustudio::D3DRenderer;
namespace layout = mikumikustudio::viewport_tool_layout;
namespace settings = mikumikustudio::viewport_corner_settings;
using Corner = layout::Corner;

// MMDAppState is 0xA55E0 bytes on x64 (661 KB).  `app->state = MMDAppState{}`
// materialises that whole blob as a temporary on the test thread's stack, and
// a frame that holds it next to another one overflows the 1 MB default stack
// (tests/channel_bake_tests.cpp documents the same trap).  Zero the blob in
// place instead: it holds only scalars, arrays and pointers, so a zero fill is
// exactly what value-initialisation produces.
void ResetAppState(MMDApp& app) { std::memset(&app.state, 0, sizeof(app.state)); }

// The production paths under test resolve the app through the g_Block global:
// RefreshRequest (src/window/ui_refresh.cpp) dereferences it without a null
// check, and the camera-panel row press reaches it through
// BeginOrEndViewportToolDrag.  The harness must therefore publish the app the
// way every other test driving these paths does (coordinate_axis_tests,
// bone_registration_tests); the global is restored on scope exit.
struct BlockGuard {
    MMDApp* previous;
    explicit BlockGuard(MMDApp* app) : previous(mikumikustudio::g_Block) {
        mikumikustudio::g_Block = app;
    }
    ~BlockGuard() { mikumikustudio::g_Block = previous; }
};

constexpr Corner kCorners[] = {Corner::TopLeft, Corner::TopRight,
                               Corner::BottomLeft, Corner::BottomRight};
constexpr float kScales[] = {1.0f, 1.5f, 2.0f};

// ---- 1) 角落->锚点映射 ---------------------------------------------------
void MappingChecks() {
    static_assert(layout::GuideColor(0xFFFF0000u, 100) == 0xFFFF0000u);
    static_assert(layout::GuideColor(0xFF00FF00u, 50) == 0x8000FF00u);
    static_assert(layout::GuideColor(0xFF0000FFu, 0) == 0x000000FFu);
    static_assert(layout::GuideColor(0x700000FFu, 50) == 0x380000FFu);

    struct Case { int left, top, right, bottom; };
    const Case views[] = {{0, 0, 1280, 720}, {100, 50, 1500, 950},
                          {-40, 20, 600, 400}};
    for (const Case& viewCase : views) {
        RECT view{viewCase.left, viewCase.top, viewCase.right, viewCase.bottom};
        for (float scale : kScales) {
            for (Corner corner : kCorners) {
                const layout::Anchor a = layout::Make(view, scale, corner);
                if (corner == Corner::BottomRight) {
                    Check(a.x == static_cast<float>(view.right) &&
                              a.ScaleY(10.0f) == static_cast<float>(view.bottom) - 10.0f * scale,
                          "bottom-right scale row retains the screen edge margin");
                }
                const float margin = 10.0f * scale;
                const bool leftSide = corner == Corner::TopLeft || corner == Corner::BottomLeft;
                const bool topSide = corner == Corner::TopLeft || corner == Corner::TopRight;
                const float left = a.X(leftSide ? 130.0f : 170.0f);
                const float right = a.X(leftSide ? -30.0f : 10.0f);
                const float top = a.Y(topSide ? 120.0f : 167.0f);
                const float bottom = topSide ? a.CoordHitBottom() : a.ScaleY(10.0f);
                const bool rightSide = corner == Corner::TopRight ||
                                       corner == Corner::BottomRight;
                const bool bottomSide = corner == Corner::BottomLeft ||
                                        corner == Corner::BottomRight;
                Check(rightSide ? right == static_cast<float>(view.right) -
                                          margin
                                : left == static_cast<float>(view.left) +
                                          margin,
                      "block hugs the viewport edge it docks to");
                Check(bottomSide ? bottom == static_cast<float>(view.bottom) -
                                             margin
                                 : top == static_cast<float>(view.top) +
                                          margin,
                      "block hugs the viewport edge it docks to (vertical)");
                Check(right - left > 0.0f && bottom - top > 0.0f,
                      "block extent stays positive");
            }
        }
    }
    // 选择器格子下标直接换算成 Corner。
    Check(static_cast<int>(Corner::TopLeft) == 0 &&
              static_cast<int>(Corner::TopRight) == 1 &&
              static_cast<int>(Corner::BottomLeft) == 2 &&
              static_cast<int>(Corner::BottomRight) == 3,
          "corner order matches the 2x2 picker cells");
}

// ---- 2) 绘制位置（顶点回读） ---------------------------------------------
// 每个 28 字节 SpriteVertex：x,y,z,rhw,color,u,v。一个四边形 6 个顶点。
struct QuadBox { float left, top, right, bottom; float u = -1.0f; };

bool NearlyEqual(float a, float b) {
    return std::fabs(a - b) < 0.05f;
}

bool HasQuad(const std::vector<QuadBox>& quads, const QuadBox& want) {
    for (const QuadBox& quad : quads) {
        if (NearlyEqual(quad.left, want.left) &&
            NearlyEqual(quad.top, want.top) &&
            NearlyEqual(quad.right, want.right) &&
            NearlyEqual(quad.bottom, want.bottom) &&
            (want.u < 0.0f || std::fabs(quad.u - want.u) < 0.00001f))
            return true;
    }
    return false;
}

void ArrangeTestScene(MMDApp& app, const RECT& client) {
    const auto panels = mikumikustudio::MainPanelLayout(&app, client.bottom);
    const auto rows = mikumikustudio::FitViewportToolbarRows(panels.bottomTop, mikumikustudio::ui_scale::Percent());
    mikumikustudio::FrameViewportGeometry geometry;
    Check(mikumikustudio::CalculateFrameViewport(client, app.SidebarWidth(), 0, mikumikustudio::FrameViewportMode::Docked,
              app.RenderWidth(), app.RenderHeight(), geometry, 0, 0, 0, panels.bottomExtra, rows),
          "fit a scene in the test window with the current toolbar reserves");
    app.ViewportRect() = geometry.scene;
}

float ExpectedHudScale(const RECT& view, int percent) {
    return std::min({percent / 100.0f, (view.right - view.left) / 360.0f, (view.bottom - view.top) / mikumikustudio::viewport_tool_layout::kBlockHeightUnits});
}

void DrawChecks(HWND window, IDirect3DDevice9* device, int percent) {
    auto app = std::make_unique<MMDApp>();
    ResetAppState(*app);
    BlockGuard blockGuard(app.get());
    auto renderer = std::make_unique<D3DRenderer>();
    std::memset(renderer.get(), 0, sizeof(*renderer));
    app->Renderer() = renderer.get();
    renderer->device = device;
    app->Hwnd() = window;
    app->SidebarWidth() = 100;
    RECT client{};
    Check(GetClientRect(window, &client), "get the logical drawing client");
    app->RenderWidth() = client.right;
    app->RenderHeight() = client.bottom;

    IDirect3DVertexBuffer9* vb = nullptr;
    Check(SUCCEEDED(device->CreateVertexBuffer(0x445C0, 0,
                                               0, D3DPOOL_DEFAULT, &vb,
                                               nullptr)),
          "allocate the HUD sprite batch");
    if (vb == nullptr)
        return;
    app->SpriteOverlayVertices() = vb;
    app->state.playbackActive = 0;
    app->state.optflag[0] = 1;   // 相机面板：跳过骨骼投影路径
    app->state.coordinateSystem = 0;
    app->EnglishUI() = 1;
    app->FpsOverlayEnabled() = 1;
    app->FramesPerSecond() = 60;
    ArrangeTestScene(*app, client);

    Check(SUCCEEDED(device->CreateVertexBuffer(0x6D60, 0,
        0, D3DPOOL_DEFAULT, &app->OverlayVertices(), nullptr)), "allocate caption batch");
    Check(mikumikustudio::InitSceneFontTexture(app.get()), "build caption atlas");

    for (Corner corner : kCorners) {
        settings::ResetCacheForTest(corner);
        for (float sceneScale : kScales) {
            renderer->viewScale = sceneScale;
            const RECT view = FrameOverlayRect(app.get());
            Check(!IsRectEmpty(&view), "the hidden client has a real presentation rectangle");
            const float scale = FrameOverlayScale(app.get());
            Check(scale == ExpectedHudScale(view, percent), "HUD follows the configured percentage and available space");
            const layout::Anchor a = layout::Make(view, scale, corner);
            app->SpriteOverlayPrimitiveCount() = 0;
            mikumikustudio::PrepareFrameSpriteOverlay(app.get());

            std::vector<QuadBox> quads;
            void* data = nullptr;
            if (SUCCEEDED(vb->Lock(0, 0x445C0, &data, D3DLOCK_READONLY)) &&
                data != nullptr) {
                const float* vertex = static_cast<const float*>(data);
                const int quadCount =
                    static_cast<int>(app->SpriteOverlayPrimitiveCount()) / 2;
                for (int i = 0; i < quadCount; ++i) {
                    const float* v = vertex + i * 6 * 7;
                    QuadBox box{v[0], v[1], v[0], v[1], v[5]};
                    for (int k = 0; k < 6; ++k) {
                        const float x = v[k * 7];
                        const float y = v[k * 7 + 1];
                        if (x < box.left) box.left = x;
                        if (x > box.right) box.right = x;
                        if (y < box.top) box.top = y;
                        if (y > box.bottom) box.bottom = y;
                        if (v[k * 7 + 5] < box.u) box.u = v[k * 7 + 5];
                    }
                    quads.push_back(box);
                }
                vb->Unlock();
            }
            Check(!quads.empty(), "the sprite batch produced quads");
            // 旋转行、位移行：右-130..-10，y 120..90 / 80..50。
            Check(HasQuad(quads, {a.X(130.0f), a.Y(120.0f), a.X(10.0f),
                                  a.Y(90.0f)}),
                  "rotate row quad sits at the docked anchor");
            Check(HasQuad(quads, {a.X(130.0f), a.Y(80.0f), a.X(10.0f),
                                  a.Y(50.0f)}),
                  "move row quad sits at the docked anchor");
            Check(NearlyEqual(a.ScaleY(40.0f) - a.Y(50.0f), 30.0f * scale),
                  "scale and move bands are separated by a full cell height");
            // 缩放行四格：x0 = X(170-40*col)，y 40..10。
            for (int col = 0; col < 4; ++col) {
                const bool leftSide = corner == Corner::TopLeft || corner == Corner::BottomLeft;
                const float left = col == 0 ? (leftSide ? 10.0f : 170.0f) : 170.0f - 40.0f * col;
                Check(HasQuad(quads, {a.X(left), a.ScaleY(40.0f),
                                      a.X(left - 40.0f), a.ScaleY(10.0f),
                                      0.001953125f + 0.078125f * col}),
                      "scale row cell sits at the docked anchor");
            }
            mikumikustudio::PrepareFrameTextOverlay(app.get());
            void* textData = nullptr;
            const int count = app->TextOverlayPrimitiveCount() * 3;
            if (app->OverlayVertices() && count >= 90 && SUCCEEDED(
                    app->OverlayVertices()->Lock(0, 0, &textData, D3DLOCK_READONLY))) {
                const float* fps = static_cast<const float*>(textData);
                if (corner == Corner::BottomLeft) {
                    const float hudRight = a.X(-30.0f);
                    for (int i = 0; i < 36; ++i)
                        Check(fps[i * 7] > hudRight && fps[i * 7] <= view.right,
                              "the FPS text stays clear of the left HUD scale row");
                }
                const float* vertex = fps + (count - 54) * 7;
                float left = vertex[0], right = left, top = vertex[1], bottom = top;
                for (int i = 0; i < 54; ++i) {
                    if (vertex[i * 7] < left) left = vertex[i * 7];
                    if (vertex[i * 7] > right) right = vertex[i * 7];
                    if (vertex[i * 7 + 1] < top) top = vertex[i * 7 + 1];
                    if (vertex[i * 7 + 1] > bottom) bottom = vertex[i * 7 + 1];
                }
                app->OverlayVertices()->Unlock();
                const bool topSide = corner == Corner::TopLeft || corner == Corner::TopRight;
                Check(NearlyEqual((left + right) * 0.5f, a.X(70.0f)) &&
                      NearlyEqual((top + bottom) * 0.5f,
                          a.CoordDrawTop() + 15.0f * scale),
                      "caption vertices follow top/bottom docking without overlap");
            } else {
                Check(false, "read back the complete caption vertex batch");
            }

        }
    }
    settings::ResetCacheForTest(layout::kDefaultCorner);
    if (app->OverlayVertices()) app->OverlayVertices()->Release();
    app->OverlayVertices() = nullptr;
    if (app->state.sceneFontTexture)
        static_cast<IDirect3DTexture9*>(app->state.sceneFontTexture)->Release();
    app->state.sceneFontTexture = nullptr;
    vb->Release();
    app->SpriteOverlayVertices() = nullptr;
}

// ---- 3) 命中 -------------------------------------------------------------
void HitChecks(HWND window, IDirect3DDevice9* device, int percent) {
    auto app = std::make_unique<MMDApp>();
    ResetAppState(*app);
    BlockGuard blockGuard(app.get());
    auto renderer = std::make_unique<D3DRenderer>();
    std::memset(renderer.get(), 0, sizeof(*renderer));
    app->Renderer() = renderer.get();
    renderer->device = device;
    app->EnglishUI() = 1;
    app->state.playbackActive = 0;
    app->state.optflag[0] = 0;   // 模型面板
    app->state.v32c = 0;         // 旋转 / 位移行都可用
    app->Hwnd() = window;
    app->SidebarWidth() = 100;
    app->RenderWidth() = 1280;
    app->RenderHeight() = 720;
    auto model = std::make_unique<mikumikustudio::mdl::ModelRecord>();
    mikumikustudio::mdl::BoneRecord bone{};
    unsigned char selected = 1;
    model->boneTable = &bone;
    model->boneCount = 1;
    model->selectedBone = 0;
    model->boneSelection = &selected;
    model->physicsMode = 2;

    struct Row { int xUnits, yUnits, modelOp, cameraOp; };
    const Row rows[] = {{110, 105, 9, 18}, {70, 105, 10, 19}, {30, 105, 11, 20},
                        {110, 65, 12, 15}, {70, 65, 13, 16}, {30, 65, 14, 17}};
    RECT client{};
    Check(GetClientRect(window, &client), "get the logical input client");
    ArrangeTestScene(*app, client);

    for (Corner corner : kCorners) {
        settings::ResetCacheForTest(corner);
        for (float sceneScale : kScales) {
            renderer->viewScale = sceneScale;
            const RECT view = FrameOverlayRect(app.get());
            Check(!IsRectEmpty(&view), "the input fixture uses the real hidden client");
            const float scale = FrameOverlayScale(app.get());
            Check(scale == ExpectedHudScale(view, percent), "HUD hit geometry follows the fitted percentage");
            const layout::Anchor a = layout::Make(view, scale, corner);
            app->ModelSlot(0) = reinterpret_cast<unsigned char*>(model.get());
            app->SetSelectedModelSlot(0);
            app->CameraMode() = 0;
            app->EditMode() = mikumikustudio::ViewportEditMode::Camera;
            bone.flags = mikumikustudio::mdl::kBoneFlagRotatable;
            app->ViewportToolCenterX() = (view.left + view.right) / 2;
            app->ViewportToolCenterY() = (view.top + view.bottom) / 2;
            for (int x : {-16, 16}) for (int y : {-16, 16}) {
                app->MouseX() = app->ViewportToolCenterX() + x;
                app->MouseY() = app->ViewportToolCenterY() + y;
                Check(mikumikustudio::ViewportToolAtPointForTest(app.get()) == 5, "each open quadrant accepts a trackball press");
            }
            app->EditMode() = mikumikustudio::ViewportEditMode::Bone;
            for (const Row& row : rows) {
                const int x = static_cast<int>(a.X(
                    static_cast<float>(row.xUnits)));
                const int y = static_cast<int>(a.Y(
                    static_cast<float>(row.yUnits)));
                app->MouseX() = app->PreviousMouseX() = x;
                app->MouseY() = app->PreviousMouseY() = y;
                app->state.optflag[0] = 0;
                bone.flags = 0;
                Check(mikumikustudio::ViewportToolAtPointForTest(app.get()) == 0,
                      "a visible HUD cell cannot start a drag for a locked PMX bone");
                bone.flags = mikumikustudio::mdl::kBoneFlagRotatable | mikumikustudio::mdl::kBoneFlagMovable;
                Check(mikumikustudio::ViewportToolAtPointForTest(app.get()) == row.modelOp,
                      "model-panel row cell maps to its own axis operation");

                app->MouseX() = app->PreviousMouseX() = x;
                app->MouseY() = app->PreviousMouseY() = y;
                app->state.optflag[0] = 1;
                Check(mikumikustudio::ViewportToolAtPointForTest(app.get()) == row.cameraOp,
                      "camera-panel row cell maps to its own axis operation");
            }
            app->ModelSlot(0) = nullptr;

            // 坐标条（操作 21）：格心 (70, 145) 在命中带 (130..10, 167..125)。
            app->state.optflag[0] = 1;
            app->state.coordinateSystem = 0;
            app->MouseX() = app->PreviousMouseX() =
                static_cast<int>(a.X(70.0f));
            app->MouseY() = app->PreviousMouseY() =
                static_cast<int>((a.CoordHitTop() + a.CoordHitBottom()) * 0.5f);
            Check(mikumikustudio::HandleViewportToolPress(app.get()),
                  "coordinate strip answers a press at every corner");
            Check(app->state.coordinateSystem == 1,
                  "one press advances the coordinate selector once");
            mikumikustudio::ReleaseLeftButtonState(app.get(), false);

            // 缩放行无选中骨骼：bone_scale::Enabled 为假，格心 (110, 25) 不命中。
            app->MouseX() = app->PreviousMouseX() =
                static_cast<int>(a.X(110.0f));
            app->MouseY() = app->PreviousMouseY() =
                static_cast<int>(a.ScaleY(25.0f));
            Check(mikumikustudio::ViewportToolAtPointForTest(app.get()) == 0,
                  "scale row stays inert while bone scaling is disabled");
            // Real enabled scale operations must still address uniform/X/Y/Z
            // in that logical order, including the moved uniform button.
            app->ModelSlot(0) = reinterpret_cast<unsigned char*>(model.get());
            app->SetSelectedModelSlot(0);
            app->state.optflag[0] = 0;
            app->EditMode() = mikumikustudio::ViewportEditMode::Bone;
            for (int column = 0; column < 4; ++column) {
                const bool leftSide = corner == Corner::TopLeft || corner == Corner::BottomLeft;
                const float units = column == 0 ? (leftSide ? -10.0f : 150.0f)
                                                : 150.0f - 40.0f * column;
                app->MouseX() = app->PreviousMouseX() = static_cast<int>(a.X(units));
                app->MouseY() = app->PreviousMouseY() = static_cast<int>(a.ScaleY(25.0f));
                Check(mikumikustudio::ViewportToolAtPointForTest(app.get()) == 22 + column,
                      "enabled scale cell retains its own axis operation");
            }
            app->ModelSlot(0) = nullptr;

        }
    }
    settings::ResetCacheForTest(layout::kDefaultCorner);
}

// ---- 4) 设置往返与严格解析 -----------------------------------------------
void SettingsChecks() {
    wchar_t tempDir[MAX_PATH]{};
    GetTempPathW(MAX_PATH, tempDir);
    std::wstring path = std::wstring(tempDir) +
                        L"viewport_corner_settings_test.ini";
    DeleteFileW(path.c_str());

    const auto writeRaw = [&](const char* text) {
        const size_t size = std::strlen(text);
        HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr,
                                  CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL,
                                  nullptr);
        if (file == INVALID_HANDLE_VALUE)
            return;
        DWORD written = 0;
        WriteFile(file, text, static_cast<DWORD>(size), &written, nullptr);
        CloseHandle(file);
    };
    const auto expectToken = [&](const char* text, bool valid, Corner corner,
                                 const char* what) {
        writeRaw(text);
        Corner loaded = Corner::TopLeft;
        const bool ok = settings::LoadFrom(path, &loaded);
        Check(ok == valid && loaded == corner, what);
    };

    Check(!settings::LoadFrom(path, nullptr), "null out pointer is refused");
    Corner loaded = Corner::TopLeft;
    Check(!settings::LoadFrom(path, &loaded) &&
              loaded == layout::kDefaultCorner,
          "missing file falls back to the default corner");
    for (Corner corner : kCorners) {
        Check(settings::SaveTo(path, corner), "save the corner token");
        Check(settings::LoadFrom(path, &loaded) && loaded == corner,
              "round trip keeps every corner value");
    }

    // 严格解析：值必须整行恰好是 tl/tr/bl/br，且只认 [viewport] 节。
    expectToken("[viewport]\r\ncorner=tl\r\n", true, Corner::TopLeft,
                "corner=tl under [viewport] reads TopLeft");
    expectToken("[viewport]\r\nCorner=BL\r\n", true, Corner::BottomLeft,
                "key and value are ASCII case-insensitive");
    expectToken("[viewport]\r\ncorner=tr \r\n", true, Corner::TopRight,
                "trailing spaces around the token are tolerated");
    expectToken("[viewport]\r\ncorner=tl1\r\n", false,
                layout::kDefaultCorner,
                "a token with a tail (corner=tl1) is rejected, not read as tl");
    expectToken("[viewport]\r\ncorner=tl x\r\n", false,
                layout::kDefaultCorner,
                "a token with a trailing word is rejected");
    expectToken("[viewport]\r\ncorner=\r\n", false, layout::kDefaultCorner,
                "an empty value is rejected");
    expectToken("[viewport]\r\ncorner=garbage\r\n", false,
                layout::kDefaultCorner,
                "a corrupt token falls back to the default corner");
    expectToken("[other]\r\ncorner=tl\r\n", false, layout::kDefaultCorner,
                "corner= outside the [viewport] section is ignored");
    expectToken("[other]\r\ncorner=tl\r\n[viewport]\r\ncorner=br\r\n", true,
                Corner::BottomRight,
                "the [viewport] section is the one that counts");

    // 原子写入不留 .tmp 残骸。
    Check(settings::SaveTo(path, Corner::TopLeft), "save before the check");
    Check(GetFileAttributesW((path + L".tmp").c_str()) ==
              INVALID_FILE_ATTRIBUTES,
          "no .tmp file is left behind");
    DeleteFileW(path.c_str());
}

}  // namespace

namespace {
struct GuideDialogCheck { bool save, observed; } guideDialogCheck;
void CALLBACK GuideDialogTimer(HWND, UINT, UINT_PTR, DWORD) {
    if (guideDialogCheck.observed) return;
    HWND dialog = nullptr;
    EnumThreadWindows(GetCurrentThreadId(), [](HWND candidate, LPARAM out) -> BOOL {
        if (!GetDlgItem(candidate, 104) || !GetDlgItem(candidate, 102)) return TRUE;
        *reinterpret_cast<HWND*>(out) = candidate;
        return FALSE;
    }, reinterpret_cast<LPARAM>(&dialog));
    if (!dialog) return;
    const HWND slider = GetDlgItem(dialog, 102);
    SendMessageW(slider, TBM_SETPOS, TRUE, 42);
    const auto edit = GetDlgItem(dialog, 103);
    InvalidateRect(edit, nullptr, FALSE);
    SendMessageW(dialog, WM_HSCROLL, TB_THUMBTRACK, reinterpret_cast<LPARAM>(slider));
    Check(!IsWindowVisible(edit) || !GetUpdateRect(edit, nullptr, FALSE),
          "opacity text finishes painting before the preview returns");
    Check(settings::GuideOpacity() == 42 && GetDlgItemInt(dialog, 103, nullptr, FALSE) == 42,
          "slider previews opacity and updates numeric input");
#if !MMD_ORIGINAL_PROFILE
    SendMessageW(slider, WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA), 0);
    Check(settings::GuideOpacity() == 42 && GetDlgItemInt(dialog, 103, nullptr, FALSE) == 42 &&
          SendMessageW(slider, TBM_GETPOS, 0, 0) == 42, "wheel leaves the guide opacity preview unchanged");
#endif
    SetDlgItemTextW(dialog, 103, L"68");
    Check(settings::GuideOpacity() == 68 && SendMessageW(slider, TBM_GETPOS, 0, 0) == 68,
          "numeric input previews opacity and updates slider");
    guideDialogCheck.observed = true;
    PostMessageW(dialog, WM_COMMAND, guideDialogCheck.save ? IDOK : IDCANCEL, 0);
}
int VerifyGuideDialog() {
    auto app = std::make_unique<mikumikustudio::MMDApp>();
    INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_BAR_CLASSES};
    if (!InitCommonControlsEx(&controls)) return 1;
    const int initial = settings::GuideOpacity();
    const auto timer = SetTimer(nullptr, 0, 40, GuideDialogTimer);
    if (!timer) return 1;
    for (const bool save : {false, true}) {
        guideDialogCheck = {save, false};
        settings::ShowGuideOpacityDialog(app.get(), nullptr);
        Check(guideDialogCheck.observed, "open the real guide settings resource");
        Check(settings::GuideOpacity() == (save ? 68 : initial),
              "Cancel restores the previous value and OK retains the edited value");
    }
    KillTimer(nullptr, timer);
    settings::PreviewGuideOpacity(10);
    settings::Reload();
    Check(settings::GuideOpacity() == 68, "reload saved opacity from central settings");
    return g_failures == 0 ? 0 : 1;
}
}
int main(int argc, char** argv) {
    if (argc == 2 && std::strcmp(argv[1], "--check-guide-dialog") == 0) return VerifyGuideDialog();
    int percent = 100;
    if (argc == 3 && std::strcmp(argv[1], "--expect-ui-percent") == 0) {
        percent = std::atoi(argv[2]);
        mikumikustudio::ui_scale::ApplyAtStartup();
        Check(mikumikustudio::ui_scale::Percent() == percent, "read the expected percentage from isolated app settings");
    }
    MappingChecks();
    SettingsChecks();

    HWND window = CreateWindowW(L"STATIC", L"Viewport corner layout",
                                WS_POPUP, 0, 0, 1280, 720, nullptr, nullptr,
                                GetModuleHandleW(nullptr), nullptr);
    Check(window != nullptr, "create the hidden test window");
    auto* d3d = Direct3DCreate9(D3D_SDK_VERSION);
    Check(d3d != nullptr, "create D3D9");
    D3DPRESENT_PARAMETERS pp{};
    pp.Windowed = TRUE;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.BackBufferWidth = 1280;
    pp.BackBufferHeight = 720;
    pp.BackBufferFormat = D3DFMT_A8R8G8B8;
    IDirect3DDevice9* device = nullptr;
    const auto requested = pp;
    HRESULT created = d3d ? d3d->CreateDevice(0, D3DDEVTYPE_HAL, window,
        D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &device) : E_FAIL;
    if (FAILED(created)) {
        // Some WDDM drivers only permit an Ex swap chain on a non-input desktop.
        IDirect3D9Ex* ex = nullptr;
        if (SUCCEEDED(Direct3DCreate9Ex(D3D_SDK_VERSION, &ex))) {
            pp = requested;
            created = ex->CreateDevice(0, D3DDEVTYPE_HAL, window,
                D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &device);
            if (SUCCEEDED(created)) mikumikustudio::isolatedExDevice.store(device);
            ex->Release();
        }
    }
    Check(SUCCEEDED(created), "create a real GPU device");
    if (device != nullptr) {
        for (const int dpi : {96, 120, 144, 168, 192}) {
            // Resize the hidden window in logical pixels without changing
            // the monitor's display settings.
            const int width = MulDiv(1280, 96, dpi);
            const int height = MulDiv(960, 96, dpi);
            Check(SetWindowPos(window, nullptr, 0, 0, width, height,
                SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOZORDER), "resize logical client for DPI fixture");
            std::printf("HUD layout and hit tests at %d%% and simulated %d DPI\n", percent, dpi);
            DrawChecks(window, device, percent);
            HitChecks(window, device, percent);
        }
    }
    mikumikustudio::isolatedExDevice.store(nullptr);
    if (device != nullptr) device->Release();
    if (d3d != nullptr) d3d->Release();
    if (window != nullptr) DestroyWindow(window);

    if (g_failures != 0) {
        std::fprintf(stderr, "%d check(s) failed\n", g_failures);
        return 1;
    }
    std::printf("viewport_corner_layout_tests: all checks passed\n");
    return 0;
}
