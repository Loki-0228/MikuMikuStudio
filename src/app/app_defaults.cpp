// ===========================================================================
// VA 0x0040A730 - MMDApp::InitDefaults  (original: sub_40A730)
// ===========================================================================
// Field-by-field port of the post-construction default initializer called
// from WinMain right after the object is zeroed.  Write order follows the
// decompilation exactly; fields whose semantics are still unrecovered keep
// their layout placeholder names (vNNN / aNNNN).
// ===========================================================================
#include <cstdio>
#include <cstring>

#include "mikumikustudio/globals.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/timeline_scroll.hpp"
#if !MMD_ORIGINAL_PROFILE
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "../plugins/background_identity.hpp"
#endif

namespace mikumikustudio {

void MMDApp::InitDefaults() {
#if !MMD_ORIGINAL_PROFILE
    // Identity services fail closed if registration cannot be completed.
    (void)plugins::background_identity::Register(this);
#endif
    auto& s = *this;

    s.ViewOffsetX() = 0.0f;
    s.CameraDistance() = -45.0f;
    // The reference clears both view offsets with one 8-byte store: on x64,
    // 0x14000C5A1 `mov qword ptr [rbx + 0x340], rdi`, where rdi stays zero
    // throughout the initializer (0x14000C561 `xor edi, edi`). The 10.0f of
    // the default viewpoint applies to cameraPosY alone (0x14000C5DF `mov
    // qword ptr [rbx + 0x370], 0x41200000` writes cameraPosY = 10.0f and
    // cameraPosZ = 0.0f). Adding to the offset here double-counted the camera
    // height: the startup panel is the camera panel, whose pivot is cameraPos
    // (y = 10), so the eye also sat at y = 10 and the ground origin appeared
    // `atan(20/45)` below the viewport centre rather than the reference's
    // measured `atan(10/45)` - hence the report "the viewpoint is much too high
    // on the first launch". A single frame step fixes this, because the first
    // frame evaluation (ReloadModels, VA 0x0042E640) clears both offsets on
    // its exact-hit and terminal-key branches. Switching from model editing
    // into the camera panel reloads the current camera key and clears the free
    // view offsets so the camera panel displays that keyed view.
    s.ViewOffsetY() = 0.0f;
    state.sidebarResizeDragging = 0;
    s.CameraRotation()[0] = 0.0f;
    s.WaveEnabled() = 0;
    s.CameraRotation()[1] = 0.0f;
    s.DirectSoundAvailable() = 0; // Created only after importing audio.
    s.CameraRotation()[2] = 0.0f;
    s.UiOptionFlag(0) = 1;
    s.CameraPositionAxis(0) = 0.0f;
    s.UiOptionFlag(1) = 1;
    s.UiOptionFlag(2) = 1;
    s.CameraPositionAxis(1) = 10.0f;
    s.UiOptionFlag(3) = 1;
    s.UiOptionFlag(4) = 1;
    s.CameraPositionAxis(2) = 0.0f;
    s.UiOptionFlag(5) = 1;
    s.UiOptionFlag(6) = 1;
    s.CameraPerspective() = 0;
    s.GroundGridEnabled() = 1;
    s.ViewportInputActive() = 1;
    s.FpsOverlayEnabled() = 0;
    state.v32c = 0;
    s.PlaybackActive() = 0;
    s.CameraReferenceMode() = CameraAttachmentReference::None;
    s.PlaybackLoopEnabled() = 0;
    state.playbackReturnsToStartFrame = 0;
    state.viewportToolHovered = 0;
    state.viewToolDragOperation = 0;
    state.interactionDragMode = 0;
    s.ClearModelSlots();
    s.EditMode() = ViewportEditMode::None;
    state.groundShadowEnabled = 1;
    s.SetProjectedShadowAmbient(1.0f);
    state.aviBackgroundEnabled = 0;
    s.CaptureMode() = ScreenCaptureMode::Disabled;
    s.ViewportToolOperation() = ViewportToolAction::None;
    s.BoneBoxSelectionActive() = 0;
    timeline_scroll::Set(s, 0);
    s.CurrentFrame() = 0;
    s.PendingTimelineSelectionRow() = TimelineSelectionRow::None;

    // 6-iteration light-default loop
    for (int i = 0; i < 6; ++i) {
        state.lightA[i] = static_cast<unsigned char>(-64);
        state.lightB[i] = 0;
        state.lightC[i] = 64;
        state.lightD[i] = 127;
    }

    state.boneCopyRecords = nullptr;
    state.copiedBoneCount = 0;
    state.clipboardCounts = mdl::ClipboardSelectionCounts{};
    s.CameraKeys() = nullptr;
    s.LightKeys() = nullptr;
    s.ShadowKeys() = nullptr;
    s.GravityKeys() = nullptr;
    for (int i = 0; i < 255; ++i) {
        s.AccessoryKeys(i) = nullptr;
        s.AccessorySlot(i) = nullptr;
    }
    state.keyRepeatTimer = 0.0f;
    s.FpsLimit() = 60.0f;
    state.modelOffsetX = 0.0f;
    s.LastRegisteredFrame() = 0;
    state.modelOffsetY = 0.0f;
    s.AviBackgroundTexture() = nullptr;
    state.modelOffsetZ = 0.0f;
    s.AviBackgroundSurface() = nullptr;
    s.PictureBackgroundTexture() = nullptr;
    s.AviOverlayVertices() = nullptr;
    s.AviFile() = nullptr;
    s.AviStream() = nullptr;
    s.AviFrameReader() = nullptr;
    s.AviUsesThirtyFpsTiming() = 0;
    s.PictureBackgroundEnabled() = 0;
    state.characterTransparentMode = 0;
    state.blinkPhase = 0;
    s.DisplayObjectListMatchCount() = 0;
    s.DisplayObjectListScrollPosition() = 0;
    s.CaptureTexture() = nullptr;
    state.groundGridVertices = nullptr;
    s.CaptureRenderTarget() = nullptr;
    s.FrameStepPlayback() = 0;
    s.SceneModified() = 0;
    state.followCameraEnabled = 0;
    s.PlaybackStartsAtCurrentFrame() = 0;
    state.a0B10 = 0;
    s.GroundShadowColorDialog() = nullptr;
    state.edgeThicknessDialog = nullptr;
    state.projectedShadowBlendEnabled = 1;
    state.coordinateSystem = 0;
    state.englishUI = 1;
    FrameRangeDialog() = nullptr;
    s.EnhancedModelDirty() = 0;
    state.frameCopyDialog = nullptr;
    state.rigidScratchArray = nullptr;
    // Frame-config trio 0xA0B00/0xA0B04/0xA0B08 (start frame / end frame /
    // fps).  Original InitDefaults leaves these alone - the ONLY writer in
    // the whole binary is the frame-range dialog OK handler (0x40F3C4:
    // atol/atol/atof of edits 609/610/611, whose fps edit the dialog init
    // fills with "30").  A fresh app therefore runs with 0/0/0.0f: the
    // frame-step target formula is gated behind 0x9ED90, which only that
    // dialog arms, and the fps-caption display divides by zero exactly
    // like the original's __ftol2_sse (-> INT_MIN) into the still-null
    // HWND 0xA0D24 (a no-op SetWindowTextW).  The phase-15 30.0f seed
    // was reclaimed in phase 19.
    s.PlaybackPhysicsMode() = 2;
    state.rigidBodyDisplayEnabled = 0;
    s.PhysicsResetPending() = 0;
    s.PlaybackFrameChanged() = 0;
    state.gravityNoiseEnabled = 0;
    state.gravityNoise = 10;
    s.AccessoryRenderSplitOrder() = 1;
    s.GravityMagnitude() = 9.8000002f;
    state.gravityNoiseTimer = 0.0f;
    s.GravityX() = 0.0f;
    s.GravityY() = -1.0f;
    s.GravityZ() = 0.0f;
    state.timelineAdvanceDue = 0;
    s.RecordingCompletionFlag() = nullptr;
    state.recordPlaybackStartPending = 0;
    state.groundGridIndices = nullptr;
    state.spriteOverlayPrimitiveCount = 0;
    // fcn_0040a730 lines 161-182: six dwords zeroed in two blocks of three
    // around the RecentFile sprintf calls - 0x9EE20/0x9EE1C/0x9EE18 first,
    // then 0x9EE14/0x9EE10/0x9EE0C.
    state.sceneFontTexture = nullptr;      // 0x9EE20
    state.textOverlayPrimitiveCount = 0;   // 0x9EE1C
    state.overlayVertices = nullptr;       // 0x9EE18
    sprintf_s(RecentFile(0), 0x100, "%s", g_Locale);
    sprintf_s(RecentFile(1), 0x100, "%s", g_Locale);
    sprintf_s(RecentFile(2), 0x100, "%s", g_Locale);
    state.overlayTexture = nullptr;        // 0x9EE14
    state.spriteOverlayPrimitiveCount = 0; // 0x9EE10
    state.spriteOverlayVertices = nullptr;        // 0x9EE0C
    state.lineOverlayPrimitiveCount = 0;
    state.groundPlaneVertices = nullptr;
    s.AviBackgroundTexture() = nullptr;                    // original writes twice
    s.PictureOverlayVertices() = nullptr;
    state.separateWindowMouseSeen = 0;
    s.RecordingWindow() = nullptr;
    s.CaptureReadbackPixels() = nullptr;
    state.projectedShadowRestoreTexture = nullptr;
    s.LeftViewportVertices() = nullptr;
    s.RightViewportVertices() = nullptr;
    state.selfShadowCompositionEnabled = 0;
    s.PhysicsInterval() = 0.01125f;
    s.FloatingWindow() = nullptr;
    state.selectionBoxDragging = 0;
    state.blackBackgroundEnabled = 0;
    state.modelNonDisplayMode = 0;
    state.wavPlaysOnFrameMove = 0;
    state.floorVisible = 1;
    state.modelOutlineColorRed = 0;
    state.modelOutlineColorGreen = 0;
    state.modelOutlineColorBlue = 0;
    std::memset(state.customColorTable, 0, 0x40);
    state.wireframeRenderingEnabled = 0;
    state.activeRenderObject = nullptr;
    state.activeRenderPass = 0;
    state.renderPassCount = 0;
    s.FullscreenMode() = 0;
    s.SavedPlacement().length = sizeof(WINDOWPLACEMENT);  // 44
    state.fullscreenFlagsSaved = 0;
    state.stereoActivated = 0;
    state.recordFullscreenActive = 0;
    s.AudioSeekReady() = 0;
    s.AviStereoOutput() = 0;
    state.timelineAdvanceRequested = 0;
    s.AviStereoWidthMultiplier() = 2;
    state.depthDeviceEnabled = 0;
    state.oniModule = nullptr;
    state.oniExportSlot0 = nullptr;
    state.oniExportSlot1 = nullptr;
    state.oniExportSlot2 = 0;
    state.depthTextureCallback = nullptr;
    state.oniExportSlot4 = 0;
    s.OpenniTrackingCallback() = nullptr;
    state.kinectMirrorEnabled = 1;
    state.kinectInitLostBone = 0;
    state.depthTextureCompositionEnabled = 1;
    state.kinectCaptureActive = 0;
    s.SelectGlobalTimelineTrack(GlobalTimelineTrack::Camera);
    state.globalTrackSelected[1] = 0;
    state.globalTrackSelected[2] = 0;
    state.globalTrackSelected[3] = 0;
    state.selectionActiveLatch = 0;   // x64 0x7FF7CB42CA4C: `mov [app+0xA137C], di`
    state.automaticFrameAdvanceEnabled = 0;
    state.messageSeen = 1;
    s.TimelineSelectionChanged() = 0;
    s.MainModelComboSelection() = 0;
    s.CameraParentModel() = -1;
    s.CameraParentBone() = 0;
    state.displayClipboard = nullptr;
    s.FrameVolumeControlEnabled() = 0;
    s.FrameNormalization() = 100;
    state.axisMeshObject = nullptr;

    // 16-float colour cluster: zero all, then identity diagonals at
    // rows 0/2/4/6 (original writes 1.0 at +0/+20/+40/+60).
    for (float& v : state.cameraAttachmentBasis)
        v = 0.0f;
    state.cameraAttachmentBasis[15] = 1.0f;
    state.cameraAttachmentBasis[10] = 1.0f;
    state.cameraAttachmentBasis[5] = 1.0f;
    state.cameraAttachmentBasis[0] = 1.0f;

    s.CameraAttachmentTransformSuppressed() = 0;
    state.modelReloadPending = 0;
    s.WindowLayoutReady() = 1;
    std::memset(state.buf656632, 0, 0xC8);
    state.timelineRangeApplyEnabled = 0;
    state.viewDirty = 0;
    state.b6568482 = 0;
    state.mouseJumped = 0;
    state.selectNavRecords = 0;
    state.accessoryEditDialogOpen = 0;
    state.physicsBodiesMoved = 0;
    state.playbackAlwaysOnOffMode = 0;
    state.a06B4 = 0;
    state.a06B5 = 0;
    state.a06B6 = 0;
}

}  // namespace mikumikustudio
