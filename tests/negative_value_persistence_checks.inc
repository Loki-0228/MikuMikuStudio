#include "../src/animation/negative_value_codec.hpp"

static void CheckCameraDistanceValuePersistence() {
    namespace nf = negative_frames;
    namespace ac = animation_curve;
    namespace codec = nf::value_codec;
    namespace pmm = pmm_extension;
    auto app = NewTestApp();
    app->CameraParentModel() = -1;
    for (int i = 0; i < 3; ++i) app->CameraPositionAxis(i) = app->CameraRotation()[i] = 0;
    app->CameraDistance() = -10;
    for (int frame : {-18, -10, -2}) {
        app->CameraFov() = frame == -10 ? 179.f : 1.f;
        app->CameraPerspective() = frame == -10;
        Check(nf::RegisterGlobal(app.get(), nf::Global::Camera, frame), "register camera FOV limits and projection switch");
    }
    pmm::Document plain;
    nf::Capture(*app, plain);
    const auto& base = pmm::Find(plain, nf::kPmmKey)->value;
    Check(base.size() == 8 + 3 * 164, "three registered rows for two camera value intervals");
    // Build two complete sets of independent scalar overrides. The source
    // remains legacy linear and has no projection or parent override.
    const auto payload = [&](double firstFov, double lastFov) {
        nf::camera_author_codec::detail::Writer out;
        out.U32(1); out.U32(2); out.U32(codec::Crc(base.data(), base.size()));
        for (unsigned row : {1u, 2u}) {
            out.U32(row); out.U32(codec::Crc(base.data() + 8 + row * 164, 36));
            out.U32(0); out.U32(0); out.U32(8);
            for (unsigned axis = 0; axis < 8; ++axis) {
                ac::Key a, b;
                a.frame = row == 1 ? -18 : -10;
                b.frame = a.frame + 8;
                a.tangent = b.tangent = ac::Tangent::Free;
                if (!axis) a.outSlope = 2.51234567891234;
                if (axis == 6) {
                    a.value = b.value = -10;
                    a.outSlope = row == 1 ? 16 : 4;
                }
                if (axis == 7) {
                    a.value = row == 1 ? firstFov : 179;
                    b.value = row == 1 ? lastFov : 1;
                    a.outSlope = row == 1 ? 128 : -128;
                }
                out.U32(axis);
                nf::camera_author_codec::detail::WriteKey(out, a);
                nf::camera_author_codec::detail::WriteKey(out, b);
            }
        }
        out.U32(codec::Crc(out.bytes.data(), out.bytes.size()));
        return std::move(out.bytes);
    };
    auto document = plain;
    const auto wire = payload(1, 179);
    pmm::Set(document, codec::kPmmKey, wire);
    Check(nf::Load(*app, document), "decode eight scalar axes with inclusive FOV limits");
    const auto verify = [&](bool ortho) {
        for (unsigned side : {0u, 1u}) {
            // With time weights of 1/3 the cubic parameter is normalized
            // time. Only the outgoing tangent departs from a flat endpoint.
            for (double t : {.0625, .25, .5, .75}) {
                nf::EvaluateGlobals(app.get(), (side ? -10. : -18.) + 8 * t);
                const double delta = 8 * t * (1 - t) * (1 - t);
                const double distance = -10 + (side ? 4 : ortho ? 0 : 16) * delta;
                const double rise = 178 * t * t * (3 - 2 * t) + 128 * delta;
                const double fov = std::clamp(side ? 179 - rise : 1 + rise, 1., 179.);
                Check(std::abs(app->CameraDistance() - distance) < 1e-5 &&
                      std::abs(app->CameraFov() - fov) < 1e-4 &&
                      std::abs(app->CameraPositionX() - 2.51234567891234 * delta) < 1e-5 &&
                      bool(app->CameraPerspective()) == (side != 0 || ortho),
                      "only an unsafe orthographic distance falls back while X and bounded FOV still evaluate");
            }
        }
        for (int frame : {-18, -10, -2}) {
            nf::EvaluateGlobals(app.get(), frame);
            Check(app->CameraDistance() == -10 && app->CameraFov() == (frame == -10 ? 179 : 1) &&
                  app->CameraPositionX() == 0, "scalar overrides leave the registered endpoints exact");
        }
    };
    verify(false);
    for (auto invalid : {payload(0, 179), payload(1, 180)}) {
        auto bad = plain;
        pmm::Set(bad, codec::kPmmKey, std::move(invalid));
        Check(!nf::Load(*app, bad), "reject an invalid FOV endpoint despite a correct record checksum");
    }
    const auto roundTrip = [&](bool ortho) {
        pmm::Document saved;
        nf::Capture(*app, saved);
        const auto* record = pmm::Find(saved, codec::kPmmKey);
        Check(record && (ortho || record->value == wire) && pmm::Representable(saved) && nf::Load(*app, saved),
              "save and reload every sparse axis including a temporarily inactive distance");
        verify(ortho);
    };
    roundTrip(false);
    for (bool ortho : {true, false}) {
        nf::EvaluateGlobals(app.get(), -18);
        app->CameraPerspective() = ortho;
        Check(nf::RegisterGlobal(app.get(), nf::Global::Camera, -18), "re-register only the left projection");
        verify(ortho);
        roundTrip(ortho);
    }
    nf::Reset(app.get());
}

static void CheckNegativeValuePersistence() {
    CheckCameraDistanceValuePersistence();
    namespace nf = negative_frames;
    namespace au = nf::authoring;
    namespace ac = animation_curve;
    namespace codec = nf::value_codec;
    namespace pmm = pmm_extension;
    constexpr char boneNative[] = "org.mikudancestudio.timeline.negative_bone_native.v1";
    constexpr char cameraNative[] = "org.mikudancestudio.timeline.negative_camera_native.v1";
    constexpr char cameraAuthor[] = "org.mikudancestudio.timeline.negative_camera_authored.v1";
    auto app = NewTestApp();
    auto record = std::make_unique<mdl::ModelRecord>();
    auto* model = reinterpret_cast<unsigned char*>(record.get());
    mdl::BoneRecord bone{};
    bone.rotQuat[3] = 1;
    std::strcpy(bone.name, "value");
    record->boneCount = 1;
    record->boneTable = &bone;
    app->ModelSlot(0) = model;
    app->CameraFov() = 45;
    app->CameraParentModel() = -1;
    auto* previous = g_Block;
    g_Block = app.get();
    for (int frame : {-30, -20, -10}) {
        bone.trans[0] = bone.trans[1] = float(frame + 30);
        app->CameraPositionX() = app->CameraPositionAxis(1) = float(frame + 30);
        Check(nf::RegisterBone(model, 0, frame) && nf::RegisterGlobal(app.get(), nf::Global::Camera, frame),
              "register interleaved negative value targets");
    }
    pmm::Document plain;
    nf::Capture(*app, plain);
    const auto& base = pmm::Find(plain, nf::kPmmKey)->value;
    Check(base.size() == 8 + 6 * 164 && !pmm::Find(plain, codec::kPmmKey), "plain rows need no value extension");
    const auto crc = codec::Crc(base.data(), base.size());
    const auto put = [](std::vector<uint8_t>& bytes, size_t at, uint32_t value) {
        for (unsigned i = 0; i < 4; ++i) bytes[at+i] = uint8_t(value >> (8*i));
    };
    // The first interval uses native timing, the second legacy linear timing.
    auto native = plain;
    for (unsigned row : {2u, 3u}) {
        std::vector<uint8_t> bytes(40);
        put(bytes, 0, 1); put(bytes, 4, 1); put(bytes, 8, crc); put(bytes, 12, row);
        if (row == 2) {
            put(bytes, 16, 3); // Both physics bits, then bone and scale controls.
            bytes[20] = 17; bytes[21] = 83; bytes[36] = 42;
        } else bytes[17] = 83;
        pmm::Set(native, row == 2 ? boneNative : cameraNative, std::move(bytes));
    }
    Check(nf::Load(*app, native), "existing native companions load without value rows");
    const auto sample = [&](double frame) {
        nf::EvaluateModel(model, frame);
        nf::EvaluateGlobals(app.get(), frame);
        return std::array<float, 2>{bone.trans[1], app->CameraPositionAxis(1)};
    };
    const auto beforeNative = sample(-24.75), beforeLinear = sample(-14.75);
    sample(-20);
    Check(nf::RegisterGlobal(app.get(), nf::Global::Camera, -20), "repeat a native camera registration");
    pmm::Document nativeAgain;
    nf::Capture(*app, nativeAgain);
    const auto* timing = pmm::Find(nativeAgain, cameraNative);
    Check(timing && timing->value == pmm::Find(native, cameraNative)->value,
          "registration retains all native camera timing bytes");

    // Construct the wire independently of the extension encoder. Slopes and
    // weights deliberately cannot round-trip through float or a native byte.
    nf::camera_author_codec::detail::Writer out;
    out.U32(1); out.U32(4); out.U32(crc);
    std::array<size_t, 6> offsets{};
    std::array<float, 2> expected{};
    for (unsigned row = 2; row < 6; ++row) {
        offsets[row] = out.bytes.size();
        const bool camera = row % 2 != 0;
        const auto* controls = pmm::Find(native, camera ? cameraNative : boneNative);
        out.U32(row);
        out.U32(codec::Crc(base.data() + 8 + row * 164, 36));
        out.U32(row < 4 ? 1 : 0);
        out.U32(row < 4 ? codec::Crc(controls->value.data() + 12, 28) : 0);
        out.U32(camera ? 2 : 1);
        for (unsigned axis : {0u, 5u}) {
            if (!camera && axis) break;
            ac::Key a, b;
            a.frame = row < 4 ? -30 : -20; b.frame = a.frame + 10;
            a.value = axis ? 0 : a.frame + 30; b.value = axis ? 0 : b.frame + 30;
            a.tangent = b.tangent = ac::Tangent::Free;
            a.outSlope = 3.12345678912345; b.inSlope = -.312345678912345;
            a.outWeight = .23456789123456; b.inWeight = .34567891234567;
            out.U32(axis);
            nf::camera_author_codec::detail::WriteKey(out, a);
            nf::camera_author_codec::detail::WriteKey(out, b);
            if (!axis) expected[row / 2 - 1] = float(ac::Evaluate(ac::Track{{a,b}}, a.frame + 5.25).value);
        }
    }
    out.U32(codec::Crc(out.bytes.data(), out.bytes.size()));
    const auto& wire = out.bytes;
    auto document = native;
    pmm::Set(document, codec::kPmmKey, wire);
    Check(nf::Load(*app, document), "load sparse signed value lanes");
    Check(sample(-24.75) == beforeNative && bone.trans[0] == expected[0] &&
          app->CameraPositionX() == expected[0] && app->CameraRotation()[2] != 0,
          "native Y timing survives the X and camera rotation overrides");
    Check(sample(-14.75) == beforeLinear && bone.trans[0] == expected[1] && app->CameraPositionX() == expected[1],
          "legacy linear Y survives fractional value sampling");
    bool physics = false;
    nf::VisitRegisteredBoneKeys(*app, model, &physics, [](void* context, const nf::RegisteredBoneKey& row) {
        if (row.frame == -20 && row.nativeControls && row.physicsKnown && row.physicsDisabled &&
            row.interpolation[0] == 17 && row.scaleInterpolation[0] == 42) *static_cast<bool*>(context) = true;
    });
    Check(physics, "sparse bone keeps native controls and physics flags");
    pmm::Document saved;
    nf::Capture(*app, saved);
    for (const char* name : {codec::kPmmKey, boneNative, cameraNative, nf::kPmmKey}) {
        const auto* item = pmm::Find(saved, name);
        Check(item && item->value == pmm::Find(document, name)->value, "value records round-trip byte-exactly");
    }
    Check(!pmm::Find(saved, cameraAuthor) && pmm::Representable(saved) && nf::Load(*app, saved),
          "sparse camera never masquerades as an eleven-lane NCAM author");
    app->CurrentFrame() = 37;
    const auto reject = [&](const pmm::Document& bad) {
        Check(!nf::Load(*app, bad) && app->CurrentFrame() == 37 && nf::Count(app.get()) == 6,
              "invalid value extension leaves the timeline and cursor intact");
    };
    const auto rejectWire = [&](std::vector<uint8_t> bytes, bool repairChecksum = true) {
        if (repairChecksum) put(bytes, bytes.size() - 4, codec::Crc(bytes.data(), bytes.size() - 4));
        auto bad = saved;
        pmm::Set(bad, codec::kPmmKey, std::move(bytes));
        reject(bad);
    };
    auto altered = wire;
    altered.back() ^= 1; rejectWire(altered, false);
    altered = wire; altered[8] ^= 1; rejectWire(altered); // Stale base.
    altered = wire; altered[offsets[5]+4] ^= 1; rejectWire(altered); // Wrong identity.
    altered = wire; put(altered, offsets[5], 4); rejectWire(altered); // Duplicate row.
    altered = wire; put(altered, offsets[5], 6); rejectWire(altered); // Unconsumed row.
    altered = wire; put(altered, offsets[4]+20, 3); rejectWire(altered); // Bone rotation.
    altered = wire; put(altered, offsets[5]+20+108, 0); rejectWire(altered); // Duplicate lane.
    altered = wire; put(altered, offsets[5]+24+52, uint32_t(-9)); rejectWire(altered); // Wrong right key.
    altered = wire; put(altered, offsets[5]+24+24, 0x7ff80000u); rejectWire(altered); // NaN outSlope.
    altered = wire; altered.pop_back(); rejectWire(altered);
    altered = wire; altered.push_back(0); rejectWire(altered);
    for (const char* name : {nf::kPmmKey, boneNative, cameraNative}) {
        auto bad = saved;
        pmm::Erase(bad, name);
        reject(bad);
    }
    auto bad = saved;
    auto controls = pmm::Find(saved, boneNative)->value;
    controls[20] ^= 1;
    pmm::Set(bad, boneNative, std::move(controls));
    reject(bad);
    const auto withFullCamera = [&](unsigned row) {
        au::Track track;
        track.family = au::Family::Camera;
        for (unsigned axis = 0; axis < 11; ++axis) {
            au::Lane lane;
            lane.index = axis;
            lane.track.discrete = axis >= 8;
            ac::Key key;
            key.frame = row == 1 ? -30 : -10;
            if (axis < 2) key.value = key.frame + 30;
            if (axis == 7) key.value = 45;
            if (axis == 9) key.value = -1;
            key.interpolation = lane.track.discrete ? ac::Interpolation::Step : ac::Interpolation::Linear;
            lane.track.keys.push_back(key);
            track.lanes.push_back(std::move(lane));
        }
        const auto author = au::Make(track.family, au::Mode::Authored, {}, au::Freeze(track));
        const auto payload = nf::camera_author_codec::Encode(*author);
        nf::camera_author_codec::detail::Writer full;
        full.U32(1); full.U32(1); full.U32(crc); full.U32(row); full.U32(uint32_t(payload.size()));
        full.bytes.insert(full.bytes.end(), payload.begin(), payload.end());
        auto mixed = saved;
        pmm::Set(mixed, cameraAuthor, std::move(full.bytes));
        return mixed;
    };
    reject(withFullCamera(5)); // One interval cannot have two owners.
    pmm::Document intact;
    nf::Capture(*app, intact);
    Check(pmm::Find(intact, codec::kPmmKey) && pmm::Find(intact, codec::kPmmKey)->value == wire,
          "failed loads never publish a partial override");

    const auto mixed = withFullCamera(1);
    Check(nf::Load(*app, mixed), "NCAM and value curves coexist on separate camera rows");
    pmm::Document mixedSave;
    nf::Capture(*app, mixedSave);
    for (const char* name : {codec::kPmmKey, cameraAuthor}) {
        const auto* item = pmm::Find(mixedSave, name);
        Check(item && item->value == pmm::Find(mixed, name)->value, "mixed camera ownership round-trips");
    }
    Check(nf::Load(*app, saved), "restore sparse-only data before insertion");
    sample(-20);
    bone.trans[1] = 11;
    app->CameraPositionAxis(1) = 11;
    Check(nf::RegisterBone(model, 0, -20) && nf::RegisterGlobal(app.get(), nf::Global::Camera, -20),
          "register another component of an authored endpoint");
    sample(-24.75);
    Check(bone.trans[0] == expected[0] && app->CameraPositionX() == expected[0] && app->CameraRotation()[2] != 0,
          "registering a Y pose keeps the sparse X and camera rotation handles");
    sample(-20);
    app->CameraPositionX() = 13;
    Check(nf::RegisterGlobal(app.get(), nf::Global::Camera, -20), "change the authored endpoint");
    sample(-24.75);
    Check(app->CameraPositionX() != expected[0] && app->CameraRotation()[2] != 0,
          "changing X deactivates only X and retains the rotation handle");
    Check(nf::Load(*app, saved), "restore the sparse rows for the insertion case");
    app->CameraPositionX() = 16;
    Check(nf::RegisterGlobal(app.get(), nf::Global::Camera, -14), "insert a different left neighbor");
    pmm::Document dormant;
    nf::Capture(*app, dormant);
    Check(nf::Load(*app, dormant), "preserve a dormant incoming handle on save");
    nf::EvaluateGlobals(app.get(), -12);
    Check(app->CameraPositionX() == 18, "dormant value cannot override the new interval");
    app->ModelSlot(0) = nullptr;
    Check(nf::Load(*app, saved) && nf::Count(app.get()) == 3, "missing model does not shift later camera rows");
    nf::EvaluateGlobals(app.get(), -14.75);
    Check(app->CameraPositionX() == expected[1], "surviving camera row keeps its value data");
    app->ModelSlot(0) = model;
    Check(nf::Load(*app, plain), "plain data restores the original timeline");
    nf::Capture(*app, saved);
    Check(!pmm::Find(saved, codec::kPmmKey), "capture removes stale overrides from plain rows");
    nf::Reset(app.get());
    nf::Capture(*app, document);
    Check(!pmm::Find(document, codec::kPmmKey), "capture removes stale overrides from an empty timeline");
    app->ModelSlot(0) = nullptr;
    bone_scale::Forget(model);
    g_Block = previous;
}
