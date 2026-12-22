// Real hidden host, production PMM writer/reader, explicitly bound common history.
#if !MMD_ORIGINAL_PROFILE
#include "mikumikustudio/animation_curve_host.hpp"
#include "mikumikustudio/bone_scale_io.hpp"
#include "../src/animation/negative_camera_author_codec.hpp"
#include "../src/animation/negative_environment_author_codec.hpp"
#include "../src/plugins/ui_curve_draft.hpp"
#include "../src/window/interpolation_settings.hpp"

namespace pmm_signed_gesture_host {
namespace nf = negative_frames;
template<class K> K* At(K* pool, unsigned frame) {
    for (unsigned i=pool[0].next; i; i=pool[i].next)
        if (pool[i].frame==frame) return pool+i;
    return nullptr;
}
template<class K> void Seed(K* pool) {
    pool[0].selected=0; pool[0].next=1;
    pool[1]=pool[0]; pool[1].frame=12; pool[1].previous=0; pool[1].next=2; pool[1].selected=1;
    pool[2]=pool[0]; pool[2].frame=31; pool[2].previous=1; pool[2].next=0; pool[2].selected=0;
}
template<class K> void Same(K* pool, unsigned frame, K expected) {
    auto* key=At(pool,frame);
    Check(key!=nullptr,"PMM retains the moved positive key at the exact frame");
    auto actual=*key; actual.previous=expected.previous=0; actual.next=expected.next=0;
    Check(std::memcmp(&actual,&expected,sizeof(K))==0,"PMM retains the complete positive payload and selection");
}
auto Negative(MMDApp& app) {
    ext::Document document; nf::Capture(app,document);
    const auto* row=ext::Find(document,nf::kPmmKey);
    Check(row!=nullptr,"signed gesture fixture contains negative keys");
    return row->value;
}
void SaveCameraSamplingFixtures(MMDApp& app, const std::filesystem::path& directory) {
    namespace ac = animation_curve;
    std::vector<curve_editor::Channel> channels;
    std::wstring detail;
    Check(curve_host::Read(app, curve_host::Kind::Camera, 0, channels, detail) &&
          channels.size() == 11 && channels.front().id == "x", "read ordinary seed camera channels");
    std::vector<ac::NamedTrack> payload;
    for (const auto& lane : channels) payload.push_back({"0/0/" + lane.id, lane.track});
    auto& x = payload.front().track.keys;
    Check(x.size() == 3 && x[0].frame == 0 && x[1].frame == 15 && x[2].frame == 31,
          "seed native X lane has no registration at either hidden point");
    ac::Key peak{};
    peak.frame = 6;
    peak.value = 100;
    peak.interpolation = ac::Interpolation::Linear;
    ac::Key step = peak;
    step.frame = 10;
    step.value = 25;
    step.interpolation = ac::Interpolation::Step;
    x.insert(x.begin() + 1, {peak, step});

    constexpr char record[] = "org.mikumikustudio.animation_curves.v1";
    const auto write = [&](const wchar_t* filename) {
        ext::Document authored;
        std::vector<std::uint8_t> bytes;
        std::string error;
        Check(ac::Encode(payload, bytes, error), "encode genuine authored X lane with hidden points");
        ext::Set(authored, record, std::move(bytes));
        // Loading the extension attaches the exact authoring lanes while keeping
        // the ordinary sparse camera pool; the curve editor's Write mirrors proxies.
        curve_host::Load(app, authored);
        Check(curve_host::HasCameraPlaybackOverride(&app) && !At(app.CameraKeys(), 6) &&
              !At(app.CameraKeys(), 10), "hidden points are not ordinary camera registrations");
        ext::Document roundtrip;
        curve_host::Capture(app, roundtrip);
        Check(ext::Find(roundtrip, record) != nullptr, "production serializer retains authored camera lanes");
        Check(SaveSceneCopy(&app, (directory / filename).c_str()), "save authored camera PMM fixture");
    };
    write(L"camera-sampling-authored.pmm");
    x[1].value = -75;
    write(L"camera-sampling-changed.pmm");
}
void SaveSignedCameraAuthoredFixture(MMDApp& app, const std::filesystem::path& directory,
                                     bool withParentRig = false, bool hiddenParent = false) {
    namespace ac = animation_curve;
    namespace author = nf::authoring;
    const auto oldX = app.CameraPositionAxis(0);
    const auto oldProjection = app.CameraPerspective();
    app.CameraPositionAxis(0) = 2;
    app.CameraPerspective() = 0;
    Check(nf::RegisterGlobal(&app, nf::Global::Camera, -12), "register the left negative camera pose");
    app.CameraPositionAxis(0) = 10;
    app.CameraPerspective() = 1;
    Check(nf::RegisterGlobal(&app, nf::Global::Camera, -7), "register the right negative camera pose");
    app.CameraPositionAxis(0) = oldX;
    app.CameraPerspective() = oldProjection;
    struct Endpoints {
        std::array<double, 11> left{}, right{};
        unsigned found = 0;
    } endpoints;
    nf::VisitRegisteredCameraKeys(app, &endpoints, [](void* ctx, const nf::RegisteredCameraKey& key) {
        auto& rows = *static_cast<Endpoints*>(ctx);
        if (key.frame == -12) { rows.left = key.values; rows.found |= 1; }
        if (key.frame == -7) { rows.right = key.values; rows.found |= 2; }
    });
    Check(endpoints.found == 3, "read both registered negative camera poses");
    author::Track track{};
    track.family = author::Family::Camera;
    const auto key = [](int32_t frame, double value, bool discrete) {
        ac::Key row{};
        row.frame = frame;
        row.value = value;
        row.interpolation = discrete ? ac::Interpolation::Step : ac::Interpolation::Linear;
        return row;
    };
    for (unsigned i = 0; i < endpoints.left.size(); ++i) {
        author::Lane lane{};
        lane.index = i;
        lane.track.discrete = i >= 8;
        lane.track.keys.push_back(key(-12, endpoints.left[i], lane.track.discrete));
        if (i == 0) lane.track.keys.push_back(key(-10, 100, false));
        if (i == 8) lane.track.keys.push_back(key(-9, 1, true));
        if (hiddenParent && i == 10) lane.track.keys.push_back(key(-9, 1, true));
        lane.track.keys.push_back(key(-7, endpoints.right[i], lane.track.discrete));
        if (hiddenParent && i == 0) {
            auto& x = lane.track.keys;
            for (auto& point : x) point.tangent = ac::Tangent::Free;
            x[1].interpolation = x[2].interpolation = ac::Interpolation::Bezier;
            x[0].outSlope = 24;
            x[1].inSlope = 33.87654321098;
            x[1].inWeight = .23123456789123;
            x[1].outSlope = 12.500000000012;
            x[1].outWeight = .25123456789123;
            x[2].inSlope = -19.987654321;
        }
        if (hiddenParent && i == 1) {
            const auto& a = lane.track.keys[0];
            auto& b = lane.track.keys[1];
            lane.nativeCameraTiming = true;
            b.interpolation = ac::Interpolation::Bezier;
            lane.nativeControls = {{{20,20,107,107}}, {{13,117,104,7}}};
            lane.controlGeometry = {{{0,0,0,0}}, {{a.outWeight,a.outSlope,b.inWeight,b.inSlope}}};
        }
        track.lanes.push_back(std::move(lane));
    }
    const auto data = author::Make(author::Family::Camera, author::Mode::Authored, {}, author::Freeze(track));
    const auto blob = nf::camera_author_codec::Encode(*data);
    Check(!blob.empty() && blob.size() <= UINT32_MAX, "encode the complete negative camera author");

    constexpr char record[] = "org.mikudancestudio.timeline.negative_camera_authored.v1";
    const auto scaffold = directory / (withParentRig ? L"camera-sampling-signed-base-parent.pmm" :
        L"camera-sampling-signed-base.pmm");
    Check(SaveSceneCopy(&app, scaffold.c_str()), "save native signed rows through the production PMM writer");
    ext::Document document;
    const int fd = Open(scaffold, _O_RDONLY);
    uint64_t standardSize = 0;
    const auto readResult = ext::Read(fd, document, standardSize);
    _close(fd);
    Check(readResult == ext::ReadResult::Loaded, "read the production PMM extension with signed native rows");
    const auto* base = ext::Find(document, nf::kPmmKey);
    const auto read = [](const std::uint8_t* ptr) {
        return uint32_t(ptr[0]) | (uint32_t(ptr[1]) << 8) | (uint32_t(ptr[2]) << 16) | (uint32_t(ptr[3]) << 24);
    };
    constexpr std::size_t stride = 164;
    Check(base && base->value.size() >= 8 && read(base->value.data()) == 1 &&
          read(base->value.data() + 4) * stride == base->value.size() - 8, "locate signed v1 registration rows");
    const auto count = read(base->value.data() + 4);
    auto destination = count;
    for (uint32_t i = 0; i < count; ++i) {
        const auto* row = base->value.data() + 8 + i * stride;
        if (read(row) == 255 && read(row + 4) == 2 && read(row + 8) == 2 && read(row + 12) == uint32_t(-7))
            destination = i;
    }
    Check(destination != count, "bind the hidden trajectories to the right negative camera row");
    bone_scale_io::PrefixFingerprint crc;
    crc.Append(base->value.data(), base->value.size());
    std::vector<std::uint8_t> payload;
    const auto append = [&](uint32_t value) {
        for (unsigned i = 0; i < 4; ++i) payload.push_back(uint8_t(value >> (8 * i)));
    };
    append(1); append(1); append(crc.crc32()); append(destination); append(uint32_t(blob.size()));
    payload.insert(payload.end(), blob.begin(), blob.end());
    ext::Set(document, record, std::move(payload));
    // Input fixture only: the editor under test must reconstruct and then save
    // the author through its ordinary File Open and File Save paths.
    const auto destinationPath = directory / (withParentRig ? L"camera-sampling-signed-authored-parent.pmm" :
        L"camera-sampling-signed-authored.pmm");
    WriteFixture(scaffold, destinationPath, standardSize, document);
}

void BoundCameraValue(MMDApp& app, const std::filesystem::path& directory) {
    namespace ui = interpolation_ui;
    namespace au = nf::authoring;
    using Params = MmsUiCurveParametersV1;
    using Point = MmsUiGeometryPointV1;
    ResetAppState(&app);
    LoadModelFile(&app, (directory / L"signed-rig.pmx").c_str(), false);
    Check(app.ModelSlot(0) && mdl::Mdl(app.ModelSlot(0))->boneCount == 2, "load both real camera parent bones");
    app.CameraMode() = 1;
    app.CurrentFrame() = -11;
    app.CameraParentModel() = 0;
    app.CameraParentBone() = 0;
    app.CameraDistance() = -10;
    app.CameraFov() = 47;
    SaveSignedCameraAuthoredFixture(app, directory, true, true);
    Check(LoadSceneFile((directory / L"camera-sampling-signed-authored-parent.pmm").c_str()),
          "open a full camera author with an unregistered position, projection and parent switch");
    plugins::StorageStore storage;
    plugins::SharedHistory history(storage);
    plugins::NativePoseTestBinding binding(app, history);
    const auto setup = [&] {
        Check(app.ModelSlot(0) && mdl::Mdl(app.ModelSlot(0))->boneCount == 2 && app.CurrentFrame() == -11,
              "the PMM retained the real parent model and negative playhead");
        app.CameraMode() = 1;
        curve_host::EnterInterpolationMode(app);
        app.CameraKeys()[0].selected = 0;
        Check(!app.CameraKeys()[0].next && nf::SelectCell(&app, -7, 0, false), "select only the destination camera");
        Check(curve_host::ApplyEditorOptions(app, {MMS_UI_CURVE_VALUE,MMS_UI_CURVE_CHANNEL_X,0,0}) == MMS_OK,
              "switch the real camera editor to absolute X controls");
    };
    setup();
    const auto current = [&] {
        std::vector<nf::RegisteredCameraKey> rows;
        nf::VisitRegisteredCameraKeys(app, &rows, [](void* p, const nf::RegisteredCameraKey& row) {
            static_cast<std::vector<nf::RegisteredCameraKey>*>(p)->push_back(row);
        });
        Check(rows.size() == 2 && rows[0].frame == -12 && rows[1].frame == -7 && !rows[0].curves &&
              rows[1].curves && !rows[1].curves->Data().valueOverrides && rows[1].curves->Data().lanes.size() == 11,
              "two registered keys share the timeline with exactly one full author");
        return rows[1].curves;
    };
    const auto read = [&](bool marked) {
        Params p{};
        const auto rc = ui::ReadCurveParameters(app, p, plugins::CurveRead::Selection);
        if (rc || p.xMin != (marked ? -10 : -12) || p.xMax != (marked ? -7 : -10))
            std::printf("signed full camera rc=%d selected=%u range=%g..%g\n", rc, p.selectedCount, p.xMin, p.xMax);
        Check(!rc && p.kind == MMS_TIMELINE_CAMERA && p.mode == MMS_UI_CURVE_VALUE && p.axis == 0 &&
              p.selectedCount == unsigned(marked) && p.xMin == (marked ? -10 : -12) && p.xMax == (marked ? -7 : -10) &&
              p.startValue == (marked ? 100 : 2) && p.endValue == (marked ? 10 : 100),
              "selection resolves the final subsegment and unmarked playhead resolves the preceding subsegment");
        return p;
    };
    const auto original = current();
    const auto registered = Negative(app);
    auto expected = original->Data();
    const auto verify = [&] {
        Check(au::detail::SameTrack(current()->Data(), expected) && Negative(app) == registered,
              "all untouched double handles, peer timing, hidden lanes and registered poses stay exact");
        for (double at : {-12., -11.5, -10., -9.25, -9., -8.5, -7.}) {
            nf::EvaluateGlobals(&app, at);
            const bool attached = at >= -9 && at < -7;
            Check(app.CameraParentModel() == 0 && app.CameraParentBone() == int(attached) &&
                  app.CameraPerspective() == int(at >= -9) && app.CameraFov() == 47 && app.CameraDistance() == -10 &&
                  app.CameraPositionX() == float(animation_curve::Evaluate(expected.lanes[0].track, at).value),
                  "sample both sides of the hidden projection and parent switch, including the exact registration");
        }
        nf::EvaluateGlobals(&app, -11);
    };
    verify();
    for (bool marked : {true, false}) {
        if (!marked) Check(nf::SelectCell(&app, -7, 0, true), "clear the camera mark without moving the playhead");
        const auto before = read(marked);
        const auto index = marked ? 1u : 0u;
        const unsigned grip = marked ? MMS_UI_CURVE_SECOND : MMS_UI_CURVE_FIRST;
        const Point request = marked ? Point{-7.75, 119.125} : Point{-11.375, 25.5625};
        Point effective{};
        const auto count = history.UndoCount();
        const auto previous = expected;
        Check(ui::PreviewCurveParameter(before, grip, request, effective) == MMS_OK &&
              effective.x == request.x && effective.y == request.y && history.UndoCount() == count,
              "preview a fractional handle without publishing an author");
        verify();
        Check(ui::CommitCurveParameter(app, before, grip, request, effective) == MMS_OK &&
              history.UndoCount() == count + 1 && app.CurrentFrame() == -11,
              "publish one signed camera handle in the bound history");
        auto& point = expected.lanes[0].track.keys[marked ? 2 : 0];
        const double span = before.xMax - before.xMin;
        const double reach = marked ? before.xMax - effective.x : effective.x - before.xMin;
        const double rise = marked ? point.value - effective.y : effective.y - point.value;
        (marked ? point.inWeight : point.outWeight) = reach / span;
        (marked ? point.inSlope : point.outSlope) = rise / ((reach / span) * span);
        const auto after = read(marked);
        Check(after.controls[index].x == effective.x && after.controls[index].y == effective.y &&
              after.weights[1-index] == before.weights[1-index], "read the exact modified and facing handles");
        verify();
        Check(history.History(false) == MMS_OK && history.UndoCount() == count &&
              au::detail::SameTrack(current()->Data(), previous), "undo restores only this hidden subsegment");
        Check(history.History(true) == MMS_OK && history.UndoCount() == count + 1, "redo restores the edited author");
        verify();
    }
    const auto project = directory / L"signed-camera-value.pmm";
    Check(SaveSceneCopy(&app, project.c_str()) && history.Reset() == MMS_OK && LoadSceneFile(project.c_str()),
          "save and reopen both signed subsegment edits with the real parent rig");
    setup();
    verify();
    Check(read(true).controls[1].y == 119.125 && nf::SelectCell(&app, -7, 0, true) &&
          read(false).controls[0].y == 25.5625, "both edited handles are readable after PMM reopen");
    app.CurrentFrame() = -7;
    nf::EvaluateGlobals(&app, -7);
    const auto retained = current();
    Check(nf::RegisterGlobal(&app, nf::Global::Camera, -7) && current() == retained && !history.UndoCount(),
          "registering the same evaluated camera pose must not erase hidden author points or create history");
    app.CameraPositionX() = 12.25f;
    auto moved = retained->Data();
    moved.lanes[0].track.keys.back().value = 12.25;
    Check(nf::RegisterGlobal(&app, nf::Global::Camera, -7) && history.UndoCount() == 1 &&
          au::detail::SameTrack(current()->Data(), moved),
          "a real endpoint change preserves the hidden neighbor, control slopes, projection and parent");
    Check(history.History(false) == MMS_OK && current() == retained &&
          history.History(true) == MMS_OK && au::detail::SameTrack(current()->Data(), moved),
          "one undo and redo restore the complete authored registration");
    app.CameraDistance() = 0;
    Check(!nf::RegisterGlobal(&app, nf::Global::Camera, -7) && history.UndoCount() == 1 &&
          au::detail::SameTrack(current()->Data(), moved), "invalid orthographic registration cannot erase the author");
    std::puts("PASS signed camera pose reregistration keeps the full author and rejects a singular endpoint");
    std::puts("PASS signed full camera Value hidden subsegments, real parent, bound undo/redo and PMM");
}
void SaveSignedEnvironmentAuthorFixtures(MMDApp& app, const std::filesystem::path& directory) {
    namespace ac = animation_curve;
    namespace author = nf::authoring;
    constexpr char record[] = "org.mikudancestudio.timeline.negative_environment_authored.v1";
    constexpr std::array families{author::Family::Light, author::Family::Shadow, author::Family::Gravity};
    constexpr uint32_t leftFrame = uint32_t(-12), rightFrame = uint32_t(-4);
    constexpr std::size_t stride = 164;
    const auto scaffold = directory / L"environment-signed-base.pmm";
    Check(SaveSceneCopy(&app, scaffold.c_str()), "save signed environment fixture with positive authored lanes");

    ext::Document document;
    const int fd = Open(scaffold, _O_RDONLY);
    uint64_t standardSize = 0;
    const auto result = ext::Read(fd, document, standardSize);
    _close(fd);
    Check(result == ext::ReadResult::Loaded, "read signed environment fixture from ordinary PMM output");
    const auto* base = ext::Find(document, nf::kPmmKey);
    const auto read = [](const uint8_t* ptr) {
        return uint32_t(ptr[0]) | (uint32_t(ptr[1]) << 8) | (uint32_t(ptr[2]) << 16) | (uint32_t(ptr[3]) << 24);
    };
    Check(base && base->value.size() >= 8 && read(base->value.data()) == 1 &&
          uint64_t(read(base->value.data() + 4)) * stride == base->value.size() - 8,
          "locate signed environment registration rows");
    const auto rowCount = read(base->value.data() + 4);
    std::array<const std::uint8_t*, families.size()> left{};
    const auto trackIndex = [&](const std::uint8_t* row) -> std::size_t {
        const auto target = read(row + 8);
        if (read(row) != 255 || read(row + 4) != 2 || target < uint32_t(nf::Global::Light) ||
            target > uint32_t(nf::Global::Gravity)) return families.size();
        return target - uint32_t(nf::Global::Light);
    };
    for (uint32_t i = 0; i < rowCount; ++i) {
        const auto* row = base->value.data() + 8 + i * stride;
        const auto track = trackIndex(row);
        if (track < left.size() && read(row + 12) == leftFrame) left[track] = row;
    }
    Check(std::all_of(left.begin(), left.end(), [](const auto* row) { return row != nullptr; }),
          "locate all left signed environment endpoints");

    const auto scalar = [](const std::uint8_t* row, unsigned index) {
        double value;
        std::memcpy(&value, row + 36 + index * sizeof(value), sizeof(value));
        return value;
    };
    const auto makeCurve = [&](author::Family family, const std::uint8_t* start, const std::uint8_t* end) {
        author::Track track{};
        track.family = family;
        for (unsigned index = 0; index < author::detail::LaneCount(family); ++index) {
            author::Lane lane{};
            lane.index = index;
            lane.track.discrete = author::detail::Discrete(family, index);
            const auto add = [&](int frame, double value) {
                ac::Key key{};
                key.frame = frame;
                key.value = value;
                key.interpolation = lane.track.discrete ? ac::Interpolation::Step : ac::Interpolation::Linear;
                lane.track.keys.push_back(key);
            };
            add(-12, scalar(start, index));
            if (family == author::Family::Light && index == 0) add(-8, 12);
            if (family == author::Family::Shadow && index == 0) add(-7, 0);
            if (family == author::Family::Shadow && index == 1) add(-8, .875);
            if (family == author::Family::Gravity && index == 0) add(-8, 32);
            if (family == author::Family::Gravity && index == 4) add(-7, 42);
            if (family == author::Family::Gravity && index == 5) add(-7, 1);
            add(-4, scalar(end, index));
            track.lanes.push_back(std::move(lane));
        }
        return author::Freeze(track);
    };

    bone_scale_io::PrefixFingerprint crc;
    crc.Append(base->value.data(), base->value.size());
    std::vector<std::uint8_t> payload;
    const auto append = [&](uint32_t value) {
        for (unsigned i = 0; i < 4; ++i) payload.push_back(uint8_t(value >> (8 * i)));
    };
    constexpr uint32_t authorCount = 2 * uint32_t(families.size());
    append(1);
    append(authorCount);
    append(crc.crc32());
    uint32_t encoded = 0;
    for (uint32_t i = 0; i < rowCount; ++i) {
        const auto* row = base->value.data() + 8 + i * stride;
        const auto track = trackIndex(row);
        const auto frame = read(row + 12);
        if (track >= families.size() || (frame != leftFrame && frame != rightFrame)) continue;
        const auto family = families[track];
        const auto data = frame == leftFrame ? author::Make(family, author::Mode::Native, {}) :
            author::Make(family, author::Mode::Authored, {}, makeCurve(family, left[track], row));
        const auto blob = nf::environment_author_codec::Encode(*data);
        Check(!blob.empty() && blob.size() <= UINT32_MAX, "encode negative environment author mode");
        append(i);
        append(uint32_t(blob.size()));
        payload.insert(payload.end(), blob.begin(), blob.end());
        ++encoded;
    }
    Check(encoded == authorCount, "bind each signed environment author to its registered key");
    ext::Set(document, record, payload);
    WriteFixture(scaffold, directory / L"environment-signed-authored.pmm", standardSize, document);
    payload[8] ^= 1;
    ext::Set(document, record, std::move(payload));
    WriteFixture(scaffold, directory / L"environment-signed-stale.pmm", standardSize, document);
}

void SaveEnvironmentMotionFixtures(MMDApp& app, const std::filesystem::path& directory, bool signedAuthors = false) {
    namespace ac = animation_curve;
    using Kind = curve_host::Kind;
    nf::Reset(&app);
    curve_host::Reset(&app);
    const auto negative = [&](int frame, float x, float r, unsigned mode, float distance,
                              float acceleration, int noise, bool enabled, bool onlyLight = false) {
        app.LightDirection()[0] = x;
        app.LightDirection()[1] = -1;
        app.LightDirection()[2] = -2 * x;
        app.LightColor()[0] = r;
        app.LightColor()[1] = .25f;
        app.LightColor()[2] = .75f;
        app.SelfShadowMode() = int(mode);
        app.ShadowDistance() = distance;
        app.GravityMagnitude() = acceleration;
        app.GravityDirection()[0] = x * .25f;
        app.GravityDirection()[1] = -1;
        app.GravityDirection()[2] = 0;
        app.GravityNoise() = noise;
        app.GravityNoiseEnabled() = enabled ? 1 : 0;
        for (auto track : {nf::Global::Light, nf::Global::Shadow, nf::Global::Gravity}) {
            if (!onlyLight || track == nf::Global::Light)
                Check(nf::RegisterGlobal(&app, track, frame), "seed signed environment registration");
        }
    };
    if (signedAuthors) {
        negative(-20, -5, 0, 0, .0625f, 2, 1, true, true);
        negative(-16, -5, 0, 0, .0625f, 2, 1, true);
    }
    negative(-12, -3, .125f, 1, .125f, 4, 3, false);
    negative(-4, -1, .375f, 2, .625f, 8, 12, true);
    const auto seed = [](auto* keys) { Seed(keys); keys[1].frame = 10; keys[2].frame = 11; };
    seed(app.LightKeys()); seed(app.ShadowKeys()); seed(app.GravityKeys());
    const auto positive = [&](unsigned index, float x, float r, unsigned mode, float distance,
                              float acceleration, int noise, bool enabled) {
        auto& light = app.LightKeys()[index];
        light.direction[0] = x;
        light.direction[1] = -1;
        light.direction[2] = -2 * x;
        light.color[0] = r;
        light.color[1] = .25f;
        light.color[2] = .75f;
        auto& shadow = app.ShadowKeys()[index];
        shadow.mode = uint8_t(mode);
        shadow.distance = distance;
        auto& gravity = app.GravityKeys()[index];
        gravity.acceleration = acceleration;
        gravity.direction[0] = x * .25f;
        gravity.direction[1] = -1;
        gravity.direction[2] = 0;
        gravity.noise = noise;
        gravity.noiseEnabled = enabled ? 1 : 0;
    };
    positive(0, 1, .5f, 0, .25f, 10, 7, false);
    positive(1, 3, .625f, 1, .375f, 14, 3, false);
    positive(2, 5, .875f, 2, .875f, 18, 10, true);
    if (!signedAuthors)
        Check(SaveSceneCopy(&app, (directory / L"environment-native.pmm").c_str()),
              "save the ordinary signed environment fixture");

    std::vector<ac::NamedTrack> payload;
    for (auto kind : {Kind::Light, Kind::Shadow, Kind::Gravity}) {
        std::vector<curve_editor::Channel> channels;
        std::wstring detail;
        Check(curve_host::Read(app, kind, 0, channels, detail), "read registered environment channels");
        const auto prefix = std::to_string(unsigned(kind)) + "/0/";
        for (const auto& lane : channels) {
            payload.push_back({prefix + lane.id, lane.track});
            auto& track = payload.back().track;
            double value = 0;
            if (kind == Kind::Light && lane.id == "x") value = 7.75;
            else if (kind == Kind::Shadow && lane.id == "mode") value = 2;
            else if (kind == Kind::Shadow && lane.id == "distance") value = .75;
            else if (kind == Kind::Gravity && lane.id == "strength") value = 21.5;
            else if (kind == Kind::Gravity && lane.id == "noise") value = 42;
            else if (kind == Kind::Gravity && lane.id == "noiseEnabled") value = 1;
            else continue;
            ac::Key hidden{};
            hidden.frame = 5;
            hidden.value = value;
            hidden.interpolation = track.discrete ? ac::Interpolation::Step : ac::Interpolation::Linear;
            track.keys.insert(track.keys.begin() + 1, hidden);
        }
    }
    constexpr char curveRecord[] = "org.mikumikustudio.animation_curves.v1";
    ext::Document authored;
    std::vector<std::uint8_t> encoded;
    std::string error;
    Check(ac::Encode(payload, encoded, error), "encode hidden positive environment keys");
    ext::Set(authored, curveRecord, std::move(encoded));
    curve_host::Load(app, authored);
    ext::Document captured;
    curve_host::Capture(app, captured);
    Check(ext::Find(captured, curveRecord) && !At(app.LightKeys(), 5) &&
          !At(app.ShadowKeys(), 5) && !At(app.GravityKeys(), 5),
          "preserve hidden environment curves without registering their keys");
    if (signedAuthors) SaveSignedEnvironmentAuthorFixtures(app, directory);
    else Check(SaveSceneCopy(&app, (directory / L"environment-authored.pmm").c_str()),
               "save the authored signed environment fixture");
}
void SaveAccessoryMotionFixtures(MMDApp& app, const std::filesystem::path& directory, bool world = false) {
    namespace ac = animation_curve;
    const auto rig = directory / L"accessory-parent-rig.pmx";
    const std::vector<std::array<float, 3>> origins = world
        ? std::vector<std::array<float, 3>>{{2, -3, 4}, {-5, 1, 3}} : std::vector<std::array<float, 3>>{};
    WritePmmNameBoundaryPmx(rig, {L"AttachA", L"AttachB"}, {}, L"AccessoryParentRig", L"AccessoryParentRig",
        std::uint16_t(kPmxRotatableBoneFlag | mdl::kBoneFlagMovable | mdl::kBoneFlagVisible), true, origins);
    ResetAppState(&app);
    LoadModelFile(&app, rig.c_str(), false);
    LoadAccessoryFile((directory / L"triangle.x").c_str());
    auto* model = mdl::Mdl(app.ModelSlot(0));
    auto* accessory = app.AccessorySlot(0);
    auto* keys = app.AccessoryKeys(0);
    Check(model && model->boneCount == 2 && accessory && keys, "load real PMX and X for accessory motion fixtures");
    Check(wcscpy_s(model->path, rig.filename().c_str()) == 0 &&
          wcscpy_s(accessory->sourcePath, L"triangle.x") == 0, "keep fixture assets relative to the PMM");
    if (world) {
        auto* raw = app.ModelSlot(0);
        constexpr float sine = 0.3826834324f, cosine = 0.9238795325f;
        const bone_scale::Matrix scale{{1.5f, .2f, 0, 0, .75f, .3f, 0, 0, 2.0f}};
        for (int index = 0; index < 2; ++index) {
            auto& bone = model->boneTable[index];
            auto& zero = model->boneKeys[index];
            Check(zero.frame == 0, "fit accessory world parent motion to real zero registrations");
            zero.position[0] = 7.0f - index;
            zero.position[1] = 2.0f + index;
            zero.position[2] = -3.0f;
            zero.rotation[index] = sine;
            zero.rotation[3] = cosine;
            bone_scale::SetKey(raw, index, scale);
            std::copy(std::begin(zero.position), std::end(zero.position), bone.trans);
            std::copy(std::begin(zero.rotation), std::end(zero.rotation), bone.rotQuat);
            bone.trans[0] = -11.0f - index;
            bone.rotQuat[index] = -sine;
            Check(bone_scale::SetPose(raw, index, scale) && nf::RegisterBone(raw, index, -8),
                "register a nonuniform, rotated negative parent pose");
            bone.trans[0] = -7.0f - index;
            Check(nf::RegisterBone(raw, index, -4), "register the later negative parent pose");
            std::copy(std::begin(zero.position), std::end(zero.position), bone.trans);
            std::copy(std::begin(zero.rotation), std::end(zero.rotation), bone.rotQuat);
        }
    }
    app.CameraMode() = 1;
    app.CurrentFrame() = 0;
    app.LastRegisteredFrame() = 11;
    const auto pose = [](auto& row, float x, float rx, float scale, float opacity,
                         int visible, int shadow, int parentModel, int parentBone) {
        row.position[0] = x;
        row.position[1] = 2;
        row.position[2] = 3;
        row.rotation[0] = rx;
        row.rotation[1] = .25f;
        row.rotation[2] = -.5f;
        row.scale = scale;
        row.opacity = opacity;
        row.visible = std::uint8_t(visible);
        row.shadowEnabled = std::uint8_t(shadow);
        row.parentModel = parentModel;
        row.parentBone = parentBone;
    };
    pose(*accessory, -24, -.75f, 2, .25f, 1, 0, 0, 0);
    Check(nf::RegisterAccessory(&app, 0, -8), "register first negative attached accessory pose");
    pose(*accessory, -8, -.25f, 4, .5f, 0, 1, -1, 0);
    Check(nf::RegisterAccessory(&app, 0, -4), "register next negative detached accessory pose");
    pose(*accessory, 0, 0, 1, 1, 1, 0, -1, 0);
    pose(keys[0], 0, 0, 1, 1, 1, 0, -1, 0);
    Seed(keys);
    keys[1].frame = 10;
    keys[2].frame = 11;
    pose(keys[1], 10, .5f, 3, .5f, 0, 1, 0, 1);
    pose(keys[2], 11, 1, 5, .25f, 1, 0, -1, 0);
    Check(SaveSceneCopy(&app, (directory / L"accessory-motion-native.pmm").c_str()),
          "save registered accessory fixtures with the ordinary PMM writer");

    std::vector<curve_editor::Channel> channels;
    std::wstring detail;
    Check(curve_host::Read(app, curve_host::Kind::Accessory, 0, channels, detail) && channels.size() == 12,
          "read fixture accessory authoring lanes from native keys");
    std::vector<ac::NamedTrack> tracks;
    for (auto& lane : channels) {
        const auto insert = [&](double atFour, double atSeven) {
            ac::Key first{}, second{};
            first.frame = 4;
            first.value = atFour;
            first.interpolation = lane.track.discrete ? ac::Interpolation::Step : ac::Interpolation::Linear;
            second = first;
            second.frame = 7;
            second.value = atSeven;
            lane.track.keys.insert(lane.track.keys.begin() + 1, {first, second});
        };
        if (lane.id == "x") insert(40, 14);
        if (lane.id == "rx") insert(90, 45);
        if (lane.id == "visible") insert(0, 1);
        if (lane.id == "shadow") insert(1, 0);
        if (lane.id == "parentModel") insert(0, 0);
        if (lane.id == "parentBone") insert(0, 1);
        tracks.push_back({"4/0/" + lane.id, std::move(lane.track)});
    }
    std::vector<std::uint8_t> bytes;
    std::string error;
    ext::Document authored;
    Check(ac::Encode(tracks, bytes, error), "encode accessory curves with hidden continuous and stepped points");
    constexpr char curveRecord[] = "org.mikumikustudio.animation_curves.v1";
    ext::Set(authored, curveRecord, std::move(bytes));
    curve_host::Load(app, authored);
    ext::Document captured;
    curve_host::Capture(app, captured);
    Check(ext::Find(captured, curveRecord) && !At(keys, 4) && !At(keys, 7),
          "keep hidden accessory curves independent of registered rows");
    Check(SaveSceneCopy(&app, (directory / L"accessory-motion-authored.pmm").c_str()),
          "save authored accessory fixture with the ordinary PMM writer");

    ResetAppState(&app);
    Check(SaveSceneCopy(&app, (directory / L"accessory-motion-empty.pmm").c_str()), "save empty replacement fixture");
}

void MakeOrdinaryGlobalDeleteFixture(MMDApp& app, const std::filesystem::path& directory) {
    const auto accessory = directory / L"triangle.x";
    {
        std::ofstream file(accessory, std::ios::binary);
        file << "xof 0303txt 0032\n"
                "Mesh Fixture {\n"
                "3; 0;0;0;, 4;0;0;, 0;4;0;;\n"
                "1; 3;0,1,2;;\n"
                "}\n";
        Check(bool(file), "write ordinary global deletion accessory");
    }
    ResetAppState(&app);
    LoadAccessoryFile(accessory.c_str());
    Check(app.AccessorySlot(0) && app.AccessoryKeys(0), "load real accessory for global time line");
    app.CameraMode() = 1;
    app.CurrentFrame() = -5;
    app.TimelineStartFrame() = -20;
    app.LastRegisteredFrame() = 31;
    for (auto kind : {nf::Global::Camera, nf::Global::Light, nf::Global::Shadow, nf::Global::Gravity})
        Check(nf::RegisterGlobal(&app, kind, -7), "seed selected negative global key");
    Check(nf::RegisterAccessory(&app, 0, -7), "seed selected negative accessory key");
    const auto seed = [](auto* pool) { Seed(pool); pool[1].frame = 15; };
    seed(app.CameraKeys());
    seed(app.LightKeys());
    seed(app.ShadowKeys());
    seed(app.GravityKeys());
    seed(app.AccessoryKeys(0));
    auto& camera = app.CameraKeys()[1];
    camera.distance = -67;
    camera.eye[0] = 7.25f;
    camera.fov = 53;
    camera.interpolation[0][0] = 12;
    app.LightKeys()[1].color[0] = .375f;
    app.ShadowKeys()[1].distance = .125f;
    app.GravityKeys()[1].acceleration = 7.75f;
    app.AccessoryKeys(0)[1].position[0] = 3.75f;
    app.AccessoryKeys(0)[1].scale = 1.25f;
    Check(SaveSceneCopy(&app, (directory / L"global-delete.pmm").c_str()),
          "save ordinary PMM fixture with both signs across five tracks");
    if (GetEnvironmentVariableW(L"MMS_TEST_CAMERA_SAMPLING_FIXTURES", nullptr, 0))
        SaveCameraSamplingFixtures(app, directory);
    if (GetEnvironmentVariableW(L"MMS_TEST_SIGNED_CAMERA_AUTHOR_FIXTURE", nullptr, 0))
        SaveSignedCameraAuthoredFixture(app, directory);
    if (GetEnvironmentVariableW(L"MMS_TEST_CAMERA_AUTHOR_PARENT_FIXTURE", nullptr, 0)) {
        const auto rig = directory / L"camera-parent-rig.pmx";
        WritePmmNameBoundaryPmx(rig, {L"CameraParentA", L"CameraParentB"}, {}, L"CameraParentRig", L"CameraParentRig",
            std::uint16_t(kPmxRotatableBoneFlag | mdl::kBoneFlagMovable | mdl::kBoneFlagVisible));
        LoadModelFile(&app, rig.c_str(), false);
        auto* model = mdl::Mdl(app.ModelSlot(0));
        Check(model && model->boneCount == 2 && model->boneTable && !app.ModelSlot(1),
            "load the real two-bone camera parent rig through the production PMX loader");
        app.CameraMode() = 1;
        app.CurrentFrame() = -5;
        app.CameraParentModel() = -1;
        app.CameraParentBone() = 0;
        // The real loader resolves an absolute path. Store the co-located
        // asset by file name so the probe can copy the whole fixture elsewhere.
        const std::wstring loadedPath(model->path);
        Check(wcscpy_s(model->path, rig.filename().c_str()) == 0, "store the parent rig relative to the PMM");
        SaveSignedCameraAuthoredFixture(app, directory, true);
        Check(wcscpy_s(model->path, loadedPath.c_str()) == 0, "restore the loaded model path after the fixture save");
    }
    if (GetEnvironmentVariableW(L"MMS_TEST_ENVIRONMENT_MOTION_FIXTURE", nullptr, 0))
        SaveEnvironmentMotionFixtures(app, directory);
    if (GetEnvironmentVariableW(L"MMS_TEST_SIGNED_ENVIRONMENT_AUTHOR_FIXTURE", nullptr, 0))
        SaveEnvironmentMotionFixtures(app, directory, true);
    const bool accessoryWorld = GetEnvironmentVariableW(L"MMS_TEST_ACCESSORY_WORLD_FIXTURES", nullptr, 0) != 0;
    if (accessoryWorld || GetEnvironmentVariableW(L"MMS_TEST_ACCESSORY_MOTION_FIXTURES", nullptr, 0))
        SaveAccessoryMotionFixtures(app, directory, accessoryWorld);
}
void Models(MMDApp& app,const std::filesystem::path& directory) {
    const auto pmx=directory/L"signed-rig.pmx";
    WritePmmNameBoundaryPmx(pmx,{L"Arm",L"Center"},{L"Smile"},L"SignedRig",L"SignedRig",
        std::uint16_t(kPmxRotatableBoneFlag|mdl::kBoneFlagMovable|mdl::kBoneFlagVisible));
    const auto originalPmx=EncodingFileBytes(pmx);
    constexpr float position[]{3.25f,-2.f,7.f};
    for(int playhead:{-5,17}) {
        ResetAppState(&app); LoadModelFile(&app,pmx.c_str(),false);
        auto* model=app.ModelSlot(0);
        Check(model&&app.CameraMode()==0,"load signed rig through the production PMX loader");
        auto* record=mdl::Mdl(model);
        Check(BeginModelFramePasteUndo(model,0,8,false,false),"open positive model fixture registration");
        ResetBoneKeyCursor(model);
        RegisterDuplicateBoneKey(model,0,12,position,kDuplicateSourceInterpolationA,true);
        RegisterDuplicateBoneKey(model,1,31,position,kDuplicateSourceInterpolationB,false);
        Check(RegisterMorphKeyAtIndex(model,0,12,.625f),"register positive morph fixture");
        RegisterDisplayKeyCurrent(model,12);
        record->boneTable[0].trans[0]=8.5f;
        Check(nf::RegisterBone(model,0,-10)&&nf::RegisterMorph(model,0,-10,.875f),"register negative bone and morph fixture");
        record->loadComplete=0;
        Check(nf::RegisterDisplay(model,-10),"register negative hidden model fixture");
        record->loadComplete=1;
        ClearDuplicateKeyMarks(model);
        FindDuplicateBoneKey(model,0,12)->allocated=1;
        FindDuplicateMorphKey(model,0,12)->allocated=1;
        auto* display=At(record->displayKeys,12);
        Check(display!=nullptr,"positive display fixture exists"); display->allocated=1;
        Check(nf::SelectCell(&app,-10,0,false),"select the negative column anchor"); nf::SelectColumns(&app);
        app.CurrentFrame()=playhead; app.TimelineStartFrame()=-20;
        const auto before=Negative(app);
        {
            plugins::StorageStore storage; plugins::SharedHistory history(storage);
            plugins::NativePoseTestBinding binding(app,history);
            nf::BeginDrag(&app); nf::Drag(&app,3);
            Check(nf::NativeDragOffset(&app)==3&&FindDuplicateBoneKey(model,0,12)&&Negative(app)==before,
                  "model signed preview leaves actual serialized keys unchanged");
            nf::EndDrag(&app);
            Check(history.UndoCount()==1&&FindDuplicateBoneKey(model,0,15)&&FindDuplicateMorphKey(model,0,15)&&At(record->displayKeys,15),
                  "model signed release moves all three positive families atomically");
            const auto expected=Negative(app);
            Check(expected!=before&&nf::Earliest(&app)==-7,"signed release moves the negative keys by the same offset");
            Check(history.History(false)==MMS_OK&&Negative(app)==before&&FindDuplicateBoneKey(model,0,12),"model signed undo restores negative and positive keys");
            Check(history.History(true)==MMS_OK&&Negative(app)==expected,"model signed redo restores committed negative payloads");
            const auto project=directory/(L"signed-model-"+std::to_wstring(playhead)+L".pmm");
            Check(SaveSceneCopy(&app,project.c_str()),"save model signed gesture with the real PMM writer");
            Check(history.Reset()==MMS_OK,"release model fixture journal before scene replacement");
            for(unsigned cycle=0;cycle<2;++cycle) {
                const auto path=cycle?directory/(L"signed-model-resaved-"+std::to_wstring(playhead)+L".pmm"):project;
                if(cycle) Check(SaveSceneCopy(&app,path.c_str()),"resave reopened model gesture scene");
                Check(LoadSceneFile(path.c_str()),"reload model gesture scene through the production PMM loader");
                model=app.ModelSlot(0); Check(model!=nullptr,"PMM reopens the original model resource"); record=mdl::Mdl(model);
                Check(Negative(app)==expected,"model PMM preserves moved negative bone morph and display payloads");
                CheckDuplicateBoneKey(model,0,15,position,kDuplicateSourceInterpolationA,true,"moved bone curve and physics survive PMM");
                CheckDuplicateBoneKey(model,1,31,position,kDuplicateSourceInterpolationB,false,"stationary bone curve survives PMM");
                auto* morph=FindDuplicateMorphKey(model,0,15); auto* shown=At(record->displayKeys,15);
                Check(morph&&morph->value==.625f&&morph->allocated&&shown&&shown->visible&&shown->allocated,
                      "PMM preserves moved morph value, display state and marks");
                Check(!FindDuplicateBoneKey(model,0,12)&&!FindDuplicateMorphKey(model,0,12)&&!At(record->displayKeys,12)&&app.CurrentFrame()==playhead,
                      "model PMM has no obsolete positive positions and restores the signed playhead");
            }
        }
        Check(EncodingFileBytes(pmx)==originalPmx,"signed gesture save and reopen never rewrites the source PMX");
        std::printf("PASS real signed gesture PMM roundtrip playhead=%d bone/morph/display\n",playhead);
    }
}
void Run(MMDApp& app,const std::filesystem::path& directory) {
    for(int playhead:{-5,17}) {
        ResetAppState(&app);
        app.CameraMode()=1; app.CurrentFrame()=playhead; app.TimelineStartFrame()=-20;
        app.CameraPositionX()=2.25f; app.CameraDistance()=-42;
        for(auto kind:{nf::Global::Camera,nf::Global::Light,nf::Global::Shadow,nf::Global::Gravity})
            Check(nf::RegisterGlobal(&app,kind,-10),"seed negative global keys in the real host");
        Check(nf::SelectCell(&app,-10,0,false),"select the negative column anchor"); nf::SelectColumns(&app);
        Seed(app.CameraKeys()); Seed(app.LightKeys()); Seed(app.ShadowKeys()); Seed(app.GravityKeys());
        auto& camera=app.CameraKeys()[1]; camera.distance=-67; camera.eye[0]=7.25f; camera.fov=53;
        for(unsigned lane=0;lane<6;++lane) {
            camera.interpolation[0][lane]=std::uint8_t(12+lane);
            camera.interpolation[1][lane]=std::uint8_t(24+lane);
            camera.interpolation[2][lane]=std::uint8_t(91+lane);
            camera.interpolation[3][lane]=std::uint8_t(103+lane);
        }
        app.LightKeys()[1].color[0]=.375f;
        app.ShadowKeys()[1].distance=.125f;
        app.GravityKeys()[1].acceleration=7.75f;
        const auto before=Negative(app);
        {
            plugins::StorageStore storage; plugins::SharedHistory history(storage);
            plugins::NativePoseTestBinding binding(app,history);
            SetWindowPos(app.MainWindow(),nullptr,0,0,1000,900,SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE);
            app.SidebarWidth()=600; app.TimelineStartFrame()=-20; PanelPaint(&app);
            SendMessageW(app.MainWindow(),WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(232,165));
            Check(GetCapture()==app.MainWindow()&&nf::BoundDragActive(&app),"production window owns the signed mouse gesture");
            SendMessageW(app.MainWindow(),WM_MOUSEMOVE,MK_LBUTTON,MAKELPARAM(271,165));
            Check(nf::NativeDragOffset(&app)==3&&app.CameraKeys()[1].frame==12&&Negative(app)==before,
                  "real host preview leaves both serialized storage halves unchanged");
            SendMessageW(app.MainWindow(),WM_LBUTTONUP,0,MAKELPARAM(271,165));
            Check(history.UndoCount()==1&&app.CameraKeys()[1].frame==15,"release commits one signed history node");
            Check(history.History(false)==MMS_OK&&app.CameraKeys()[1].frame==12&&Negative(app)==before,
                  "undo restores both signed storage halves before saving");
            Check(history.History(true)==MMS_OK&&app.CameraKeys()[1].frame==15,"redo restores the moved signed keys");
            const auto expected=Negative(app);
            Check(expected!=before&&nf::Earliest(&app)==-7,"signed release moves the negative keys by the same offset");
            const auto expectedCamera=app.CameraKeys()[1]; const auto expectedLight=app.LightKeys()[1];
            const auto expectedShadow=app.ShadowKeys()[1]; const auto expectedGravity=app.GravityKeys()[1];
            const auto project=directory/(L"signed-gesture-"+std::to_wstring(playhead)+L".pmm");
            Check(SaveSceneCopy(&app,project.c_str()),"save actual PMM after signed gesture redo");
            const auto saved=Read(project); const auto* savedKeys=ext::Find(saved,nf::kPmmKey);
            Check(savedKeys&&savedKeys->value==expected,"PMM contains the exact committed negative payload");
            Check(history.History(false)==MMS_OK&&Negative(app)==before,"save leaves the committed gesture undoable");
            Check(history.Reset()==MMS_OK,"release fixture history before replacing its scene");
            Check(LoadSceneFile(project.c_str()),"reopen actual signed gesture PMM");
            Check(Negative(app)==expected,"PMM reload restores exact negative frames and payloads");
            Same(app.CameraKeys(),15,expectedCamera); Same(app.LightKeys(),15,expectedLight);
            Same(app.ShadowKeys(),15,expectedShadow); Same(app.GravityKeys(),15,expectedGravity);
            Check(!At(app.CameraKeys(),12)&&At(app.CameraKeys(),31)&&app.CurrentFrame()==playhead,
                  "reopen removes old key position, keeps stationary key and signed cursor");
            const auto second=directory/(L"signed-gesture-resaved-"+std::to_wstring(playhead)+L".pmm");
            Check(SaveSceneCopy(&app,second.c_str())&&LoadSceneFile(second.c_str()),"save and reopen the moved scene a second time");
            Check(Negative(app)==expected,"negative timeline survives a second production PMM cycle");
            Same(app.CameraKeys(),15,expectedCamera);
        }
        std::printf("PASS real signed gesture PMM roundtrip playhead=%d camera/light/shadow/gravity\n",playhead);
    }
    Models(app,directory);
    BoundCameraValue(app,directory);
}
}
#endif
