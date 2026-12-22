#define NOMINMAX
#include "mikumikustudio/negative_frames.hpp"
#include "mikumikustudio/frame_limits.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/bone_scale.hpp"
#include "mikumikustudio/bone_scale_io.hpp"
#include "mikumikustudio/accessory_layout.hpp"
#include "mikumikustudio/global_key_layout.hpp"
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>
#include "negative_native_frame_zero_checks.inc"
#if !MMD_ORIGINAL_PROFILE
#include "mikumikustudio/bone_motion_snapshot.hpp"
#include "mikumikustudio/display_motion_snapshot.hpp"
#include "../src/animation/negative_camera_author_codec.hpp"
#include "../src/animation/negative_environment_author_codec.hpp"
#include "../src/animation/negative_history.hpp"
#include "../src/animation/negative_key_data.hpp"
#include "../src/animation/negative_model_sampling.hpp"
#include "../src/plugins/scene_history.hpp"
#endif
using namespace mikumikustudio;
static unsigned checks=0;
void Check(bool value,const char* message){++checks;if(!value){std::fprintf(stderr,"FAIL %s\n",message);std::exit(1);}}
static std::unique_ptr<MMDApp> NewTestApp() {
    auto app=std::make_unique<MMDApp>();
    // The native constructor leaves the large state block for startup to initialize.
    ::new (static_cast<void*>(&app->state)) MMDAppState{};
    return app;
}
#if !MMD_ORIGINAL_PROFILE
#include "negative_value_persistence_checks.inc"
static void CheckNegativeEnvironmentAuthorPersistence() {
    namespace nf = negative_frames;
    namespace au = nf::authoring;
    namespace codec = nf::environment_author_codec;
    namespace ac = animation_curve;
    constexpr char record[] = "org.mikudancestudio.timeline.negative_environment_authored.v1";
    constexpr char tailRecord[] = "org.mikudancestudio.timeline.negative_environment_tail.v1";
    constexpr std::array families{au::Family::Light, au::Family::Shadow, au::Family::Gravity};
    constexpr std::array globals{nf::Global::Light, nf::Global::Shadow, nf::Global::Gravity};
    constexpr std::array frames{-30, -20, -5};
    constexpr std::array widths{6u, 2u, 6u};
    constexpr unsigned baseRows = 10;
    auto app = NewTestApp();

    for (unsigned track = 0; track < globals.size(); ++track) {
        for (unsigned row = 0; row < frames.size(); ++row) {
            app->LightDirection()[0] = 1.0f + row;
            app->LightDirection()[1] = -1.f;
            app->LightColor()[0] = .125f * (1 + row);
            app->LightColor()[1] = .25f;
            app->LightColor()[2] = .75f;
            app->SelfShadowMode() = int(row);
            app->ShadowDistance() = .125f + .25f * row;
            app->GravityMagnitude() = 4.f + 2.f * row;
            app->GravityDirection()[0] = .25f * row;
            app->GravityDirection()[1] = -1.f;
            app->GravityNoise() = 6 + int(8 * row);
            app->GravityNoiseEnabled() = row != 0;
            Check(nf::RegisterGlobal(app.get(), globals[track], frames[row]), "seed negative environment registration");
        }
    }
    app->CameraFov() = 45;
    Check(nf::RegisterGlobal(app.get(), nf::Global::Camera, -9), "seed unrelated camera registration");

    pmm_extension::Document baseDocument;
    nf::Capture(*app, baseDocument);
    const auto base = pmm_extension::Find(baseDocument, nf::kPmmKey)->value;
    auto selection = pmm_extension::Find(baseDocument, nf::kPmmSelectionKey)->value;
    Check(selection.size() == 12 + baseRows, "environment fixture includes all selection bytes");
    for (unsigned row = 0; row < baseRows; ++row) selection[12 + row] = uint8_t(row % 2);
    pmm_extension::Set(baseDocument, nf::kPmmSelectionKey, selection);
    bone_scale_io::PrefixFingerprint crc;
    crc.Append(base.data(), base.size());
    const auto putU32 = [](std::vector<uint8_t>& out, uint32_t value) {
        for (unsigned byte = 0; byte < 4; ++byte) out.push_back(uint8_t(value >> (8 * byte)));
    };

    const std::array<std::array<double, 6>, 3> middle{{
        {2, -1, 0, .25, .25, .75}, {1, .375}, {6, .25, -1, 0, 14, 1}}};
    const std::array<std::array<double, 6>, 3> last{{
        {3, -1, 0, .375, .25, .75}, {2, .625}, {8, .5, -1, 0, 22, 1}}};
    const std::array<std::array<double, 6>, 3> hiddenValues{{
        {7.75, -1, 0, .25, .25, .75}, {2, .75}, {21.5, .25, -1, 0, 42, 0}}};
    std::array<std::array<au::Ptr, 3>, 3> expected{};
    std::vector<uint8_t> wire;
    putU32(wire, 1);
    putU32(wire, 6);
    putU32(wire, crc.crc32());
    std::size_t lastEntry = 0;
    for (unsigned track = 0; track < families.size(); ++track) {
        au::Track authored;
        authored.family = families[track];
        authored.lanes.resize(widths[track]);
        for (unsigned i = 0; i < authored.lanes.size(); ++i) {
            auto& lane = authored.lanes[i];
            lane.index = i;
            lane.track.discrete = (track == 1 && i == 0) || (track == 2 && i >= 4);
            ac::Key first, end;
            first.frame = -20;
            end.frame = -5;
            first.value = middle[track][i];
            end.value = last[track][i];
            first.tangent = end.tangent = ac::Tangent::Free;
            first.interpolation = end.interpolation = lane.track.discrete ? ac::Interpolation::Step : ac::Interpolation::Linear;
            lane.track.keys.push_back(first);
            if (hiddenValues[track][i] != first.value) {
                auto hidden = first;
                hidden.frame = -10;
                hidden.value = hiddenValues[track][i];
                if (!lane.track.discrete) {
                    hidden.interpolation = ac::Interpolation::Bezier;
                    hidden.inSlope = .25;
                    hidden.outSlope = -.125;
                    hidden.inWeight = .2;
                    hidden.outWeight = .4;
                }
                lane.track.keys.push_back(hidden);
            }
            lane.track.keys.push_back(end);
        }
        auto& metadata = authored.lanes[0];
        metadata.interpolationGroup = "custom-environment";
        metadata.nativeControls = {{{251, 17, 80, 3}}, {{18, 22, 112, 92}}};
        metadata.controlGeometry = {{{-1, 0, -1, 0}}, {{.2, .25, .4, -.125}}};
        expected[track][1] = au::Make(families[track], au::Mode::Native, {});
        expected[track][2] = au::Make(families[track], au::Mode::Authored, {}, au::Freeze(authored));
        for (unsigned row : {1u, 2u}) {
            const auto payload = codec::Encode(*expected[track][row]);
            Check(au::Same(codec::Decode(payload.data(), payload.size(), families[track]), expected[track][row]),
                "environment codec preserves mode, curve values, handles and metadata");
            lastEntry = wire.size();
            putU32(wire, track * 3 + row);
            putU32(wire, uint32_t(payload.size()));
            wire.insert(wire.end(), payload.begin(), payload.end());
        }
    }
    auto document = baseDocument;
    pmm_extension::Set(document, record, wire);

    mdl::LightKey lightZero{};
    lightZero.direction[0] = 1;
    mdl::SelfShadowKey shadowZero{};
    shadowZero.distance = .125f;
    mdl::GravityKey gravityZero{};
    gravityZero.acceleration = 4;
    gravityZero.noise = 2;
    app->LightKeys() = &lightZero;
    app->ShadowKeys() = &shadowZero;
    app->GravityKeys() = &gravityZero;

    const std::array<std::array<double, 6>, 3> zero{{
        {1, 0, 0, 0, 0, 0}, {0, .125}, {4, 0, 0, 0, 2, 0}}};
    const auto makeTail = [&](unsigned track, int firstFrame, int lastFrame) {
        au::Track authored;
        authored.family = families[track];
        authored.lanes.resize(widths[track]);
        const auto& firstValues = track == 1 ? middle[track] : last[track];
        for (unsigned i = 0; i < authored.lanes.size(); ++i) {
            auto& lane = authored.lanes[i];
            lane.index = i;
            lane.track.discrete = au::detail::Discrete(authored.family, i);
            ac::Key first, end;
            first.frame = firstFrame;
            end.frame = lastFrame;
            first.value = firstValues[i];
            end.value = zero[track][i];
            first.interpolation = end.interpolation = lane.track.discrete ? ac::Interpolation::Step : ac::Interpolation::Linear;
            lane.track.keys.push_back(first);
            if (!track && !i) {
                auto hidden = first;
                hidden.frame = -3;
                hidden.value = 7;
                hidden.interpolation = ac::Interpolation::Step;
                lane.track.keys.push_back(hidden);
            }
            lane.track.keys.push_back(end);
        }
        return au::Make(families[track], au::Mode::Authored, {}, au::Freeze(authored));
    };
    const std::array tails{
        makeTail(0, -5, 0), makeTail(1, -20, 0),
        au::Make(au::Family::Gravity, au::Mode::Native, {})};
    const auto tailBytes = [&](const auto& authors) {
        std::vector<uint8_t> bytes;
        putU32(bytes, 1);
        putU32(bytes, uint32_t(authors.size()));
        putU32(bytes, crc.crc32());
        constexpr std::array indices{2u, 4u, 8u};
        for (unsigned track = 0; track < authors.size(); ++track) {
            const auto payload = codec::Encode(*authors[track]);
            putU32(bytes, indices[track]);
            putU32(bytes, uint32_t(payload.size()));
            bytes.insert(bytes.end(), payload.begin(), payload.end());
        }
        return bytes;
    };
    const auto tailWire = tailBytes(tails);

    const auto verify = [&](bool attach, bool attachTail) {
        struct Context {
            decltype(expected)& authors;
            const decltype(tails)& tails;
            const std::vector<uint8_t>& selection;
            bool attach, attachTail;
            unsigned seen = 0;
        } context{expected, tails, selection, attach, attachTail};
        nf::VisitRegisteredEnvironmentKeys(*app, &context, [](void* raw, const nf::detail::Key& row) {
            auto& context = *static_cast<Context*>(raw);
            const auto track = unsigned(row.target - int(nf::Global::Light));
            const unsigned index = row.frame == -30 ? 0 : row.frame == -20 ? 1 : row.frame == -5 ? 2 : 3;
            Check(track < 3 && index < 3, "round trip preserves the signed environment key address");
            const unsigned ordinal = track * 3 + index;
            Check(!(context.seen & (1u << ordinal)) &&
                row.selected == bool(context.selection[12 + ordinal]), "round trip preserves environment selection");
            context.seen |= 1u << ordinal;
            Check(au::Same(row.author, context.attach ? context.authors[track][index] : au::Ptr{}),
                "optional environment authoring attaches only to the exact matching signed row");
            const bool tailOwner = context.attachTail && index == (track == 1 ? 1u : 2u);
            Check(au::Same(row.zeroIncoming, tailOwner ? context.tails[track] : au::Ptr{}) &&
                row.zeroIncomingFrom == (tailOwner ? row.frame : 0),
                "active and dormant frame-zero authors keep their anchor separately from incoming authors");
        });
        Check(context.seen == 0x1ff && nf::Count(app.get()) == baseRows,
            "every environment and unrelated registered row survives load");
    };
    const auto roundtrip = [&](bool attach, bool attachTail = false) {
        verify(attach, attachTail);
        auto saved = document;
        nf::Capture(*app, saved);
        Check(pmm_extension::Find(saved, nf::kPmmKey)->value == base &&
            pmm_extension::Find(saved, nf::kPmmSelectionKey)->value == selection,
            "environment extension preserves legacy key bytes and independent selection");
        const auto* overlay = pmm_extension::Find(saved, record);
        Check(attach ? overlay && overlay->value == wire : !overlay,
            "environment extension capture is lossless or omits the fully rejected optional record");
        const auto* tail = pmm_extension::Find(saved, tailRecord);
        Check(attachTail ? tail && tail->value == tailWire : !tail,
            "frame-zero authoring recaptures both anchor types or drops the rejected record");
        return saved;
    };

    Check(nf::Load(*app, document), "load native and authored environment payloads");
    auto saved = roundtrip(true);
    Check(nf::Load(*app, saved), "reopen the captured environment extension");
    verify(true, false);
    nf::EvaluateGlobals(app.get(), -25);
    Check(app->ShadowDistance() == .125f && app->GravityNoise() == 10 && app->GravityNoiseEnabled() == 1,
        "native shadow step and native gravity interpolation survive reopen");
    nf::EvaluateGlobals(app.get(), -10);
    Check(app->LightDirection()[0] == 7.75f && app->SelfShadowMode() == 2 && app->ShadowDistance() == .75f &&
        app->GravityMagnitude() == 21.5f && app->GravityNoise() == 42 && app->GravityNoiseEnabled() == 0,
        "hidden signed light, shadow and gravity samples survive reopen");

    pmm_extension::Set(document, tailRecord, tailWire);
    Check(nf::Load(*app, document), "load active and dormant environment frame-zero authors");
    saved = roundtrip(true, true);
    Check(nf::Load(*app, saved), "reopen captured frame-zero authors");
    verify(true, true);
    nf::EvaluateGlobals(app.get(), std::nextafter(-3., -4.));
    Check(app->LightDirection()[0] == 3, "frame-zero author holds the value before its hidden cut");
    nf::EvaluateGlobals(app.get(), -3);
    Check(app->LightDirection()[0] == 7 && std::abs(app->ShadowDistance() - .425f) < 1e-6f &&
        !app->GravityNoiseEnabled(), "only active frame-zero authors affect the final negative interval");

    const auto tailFallback = [&](std::vector<uint8_t> bad) {
        auto input = document;
        pmm_extension::Set(input, tailRecord, std::move(bad));
        Check(nf::Load(*app, input), "corrupt frame-zero authors cannot block independent incoming authoring");
        roundtrip(true);
        nf::EvaluateGlobals(app.get(), -3);
        Check(std::abs(app->LightDirection()[0] - 2.2f) < 1e-6f && app->GravityNoiseEnabled(),
            "a rejected frame-zero record applies no author even if an earlier entry was valid");
    };
    auto staleTail = tailWire;
    staleTail[8] ^= 1;
    tailFallback(std::move(staleTail));
    auto wrongBoundary = tails;
    wrongBoundary[1] = makeTail(1, -20, -1);
    tailFallback(tailBytes(wrongBoundary));
    wrongBoundary[1] = makeTail(1, -21, 0);
    tailFallback(tailBytes(wrongBoundary));

    const auto fallback = [&](std::vector<uint8_t> bad) {
        auto input = baseDocument;
        pmm_extension::Set(input, record, std::move(bad));
        Check(nf::Load(*app, input), "corrupt optional environment data cannot block the base project");
        roundtrip(false);
        nf::EvaluateGlobals(app.get(), -25);
        Check(app->ShadowDistance() == .25f && app->GravityNoise() == 6 && app->GravityNoiseEnabled() == 0,
            "rejected environment data restores legacy interpolation for all rows");
    };
    auto bad = wire;
    bad[8] ^= 1;
    fallback(std::move(bad)); // Stale base binding.
    bad = wire;
    bad[lastEntry + 8] ^= 1;
    fallback(std::move(bad)); // Corrupt just the last payload after five valid entries.
    bad = wire;
    bad[lastEntry + 16] = 1;
    fallback(std::move(bad)); // Wrong payload family.
    bad = wire;
    bad[lastEntry] = 7;
    fallback(std::move(bad)); // Duplicate earlier row.
    bad = wire;
    bad[lastEntry] = 9;
    fallback(std::move(bad)); // Wrong base row family.
    bad = wire;
    bad.pop_back();
    fallback(std::move(bad));
    bad = wire;
    bad.push_back(0);
    fallback(std::move(bad));
    Check(nf::Load(*app, baseDocument), "older environment data opens without the optional extension");
    roundtrip(false);
    nf::Reset(app.get());
    nf::Capture(*app, document);
    Check(!pmm_extension::Find(document, record) && !pmm_extension::Find(document, tailRecord) &&
        !pmm_extension::Find(document, nf::kPmmKey) && !pmm_extension::Find(document, nf::kPmmSelectionKey),
        "saving an empty negative timeline removes both environment overlays");
    app->LightKeys() = nullptr;
    app->ShadowKeys() = nullptr;
    app->GravityKeys() = nullptr;
}

static void CheckNegativeAccessoryAuthorPersistence() {
    namespace nf = negative_frames;
    namespace au = nf::authoring;
    namespace ac = animation_curve;
    namespace codec = nf::environment_author_codec;
    constexpr char record[] = "org.mikudancestudio.timeline.negative_accessory_authored.v1";
    constexpr char tailRecord[] = "org.mikudancestudio.timeline.negative_accessory_tail.v1";
    constexpr char environmentRecord[] = "org.mikudancestudio.timeline.negative_environment_authored.v1";
    auto app = NewTestApp();
    std::array<mdl::AccessoryRecord, 2> objects{};
    std::array<mdl::AccessoryKey, 2> zero{};
    auto parent = std::make_unique<mdl::ModelRecord>();
    std::array<mdl::BoneRecord, 3> bones{};
    parent->boneCount = uint32_t(bones.size()); parent->boneTable = bones.data();
    app->ModelSlot(0) = reinterpret_cast<unsigned char*>(parent.get());
    for (unsigned slot = 0; slot < objects.size(); ++slot) {
        app->AccessorySlot(slot) = &objects[slot];
        app->AccessoryKeys(slot) = &zero[slot];
        objects[slot].scale = objects[slot].opacity = 1;
        zero[slot].scale = zero[slot].opacity = 1;
        zero[slot].parentModel = -1;
    }
    auto& target = objects[1];
    objects[0].parentModel = -1;
    Check(nf::RegisterAccessory(app.get(), 0, -14), "seed first accessory negative row");
    target.position[0] = 3; target.parentModel = 0; target.parentBone = 1;
    Check(nf::RegisterAccessory(app.get(), 1, -20), "seed second accessory left row");
    Check(nf::RegisterGlobal(app.get(), nf::Global::Light, -8), "seed unrelated negative light row");
    target.position[0] = 12; target.scale = 2;
    Check(nf::RegisterAccessory(app.get(), 1, -13), "seed second accessory native row");
    target.position[0] = 21; target.scale = 4; target.visible = 1;
    target.shadowEnabled = 1; target.parentModel = 1;
    Check(nf::RegisterAccessory(app.get(), 1, -5), "seed second accessory authored row");

    au::Track curves;
    curves.family = au::Family::Accessory;
    curves.lanes.resize(12);
    constexpr std::array<double, 12> start{12, 0, 0, 0, 0, 0, 2, 1, 0, 0, 0, 1};
    constexpr std::array<double, 12> end{21, 0, 0, 0, 0, 0, 4, 1, 1, 1, 1, 1};
    for (unsigned i = 0; i < curves.lanes.size(); ++i) {
        auto& lane = curves.lanes[i];
        lane.index = i;
        lane.track.discrete = au::detail::Discrete(curves.family, i);
        ac::Key left, right;
        left.frame = -13; right.frame = -5;
        left.value = start[i]; right.value = end[i];
        left.interpolation = right.interpolation = lane.track.discrete ? ac::Interpolation::Step : ac::Interpolation::Linear;
        lane.track.keys = {left, right};
        if (i == 0 || i == 3 || i == 8 || i == 10) {
            auto hidden = left;
            hidden.frame = i == 10 ? -8 : -9;
            hidden.value = i == 0 ? 99 : i == 3 ? 90 : 1;
            lane.track.keys.insert(lane.track.keys.begin() + 1, hidden);
        }
    }
    curves.lanes[0].interpolationGroup = "accessory position";
    curves.lanes[0].controlGeometry.push_back({.25, .125, .4, -.125});
    const auto authored = au::Make(au::Family::Accessory, au::Mode::Authored, {}, au::Freeze(curves));
    const auto native = au::Make(au::Family::Accessory, au::Mode::Native, {});
    const auto wireAuthor = codec::Encode(*authored);
    Check(au::Same(codec::Decode(wireAuthor.data(), wireAuthor.size(), au::Family::Accessory), authored),
        "accessory scalar codec preserves degree lanes, steps and metadata");
    Check(!codec::Decode(wireAuthor.data(), wireAuthor.size(), au::Family::Light),
        "accessory scalar codec family tag cannot bind an environment lane");

    pmm_extension::Document document;
    nf::Capture(*app, document);
    const auto base = pmm_extension::Find(document, nf::kPmmKey)->value;
    const auto selection = pmm_extension::Find(document, nf::kPmmSelectionKey)->value;
    bone_scale_io::PrefixFingerprint crc;
    crc.Append(base.data(), base.size());
    const auto putU32 = [](std::vector<uint8_t>& bytes, uint32_t v) {
        for (unsigned i = 0; i < 4; ++i) bytes.push_back(uint8_t(v >> (8 * i)));
    };
    std::vector<uint8_t> wire;
    putU32(wire, 1); putU32(wire, 3); putU32(wire, crc.crc32());
    for (unsigned row : {0u, 3u}) {
        const auto payload = codec::Encode(*native);
        putU32(wire, row); putU32(wire, uint32_t(payload.size()));
        wire.insert(wire.end(), payload.begin(), payload.end());
    }
    const auto lastEntry = wire.size();
    putU32(wire, 4); putU32(wire, uint32_t(wireAuthor.size()));
    wire.insert(wire.end(), wireAuthor.begin(), wireAuthor.end());
    pmm_extension::Set(document, record, wire);
    const auto lightNative = codec::Encode(*au::Make(au::Family::Light, au::Mode::Native, {}));
    std::vector<uint8_t> environmentWire;
    putU32(environmentWire, 1); putU32(environmentWire, 1); putU32(environmentWire, crc.crc32());
    putU32(environmentWire, 2); putU32(environmentWire, uint32_t(lightNative.size()));
    environmentWire.insert(environmentWire.end(), lightNative.begin(), lightNative.end());
    pmm_extension::Set(document, environmentRecord, environmentWire);

    const auto countAuthors = [&](unsigned slot) {
        unsigned count = 0;
        nf::VisitRegisteredAccessoryKeys(*app, slot, &count, [](void* raw, const nf::detail::Key& row) {
            if (row.author) ++*static_cast<unsigned*>(raw);
        });
        return count;
    };
    Check(nf::Load(*app, document) && countAuthors(0) == 1 && countAuthors(1) == 2,
        "attachment modes resolve to their own negative rows");
    nf::EvaluateGlobals(app.get(), -16.5);
    Check(target.position[0] == 3 && target.scale == 1.5f,
        "native signed attachment holds position and interpolates scale");
    nf::EvaluateGlobals(app.get(), -9);
    Check(target.position[0] == 99 && std::fabs(target.rotation[0] - 1.5707963f) < 1e-6f &&
        target.visible == 1 && target.parentModel == 0 && target.parentBone == 1,
        "authored signed attachment restores hidden position, radians, visibility and parent");
    pmm_extension::Document saved;
    nf::Capture(*app, saved);
    const auto matches = [](const auto& doc, const char* key, const auto& bytes) {
        const auto* found = pmm_extension::Find(doc, key);
        return found && found->value == bytes;
    };
    Check(matches(saved, record, wire) && matches(saved, environmentRecord, environmentWire) &&
        matches(saved, nf::kPmmKey, base) &&
        matches(saved, nf::kPmmSelectionKey, selection),
        "recapture preserves complete accessory wire data, base keys and selection bytes");

    Check(nf::Load(*app, saved, {{0, true, {0, 2, 1}}}), "load attachment with adapted parent model");
    nf::EvaluateGlobals(app.get(), -20);
    Check(target.parentModel == 0 && target.parentBone == 2, "adapt old raw negative accessory bone");
    nf::EvaluateGlobals(app.get(), -9);
    Check(target.parentModel == 0 && target.parentBone == 2, "adapt old authored negative accessory bone");
    nf::EvaluateGlobals(app.get(), -8);
    Check(target.parentModel == 1 && target.parentBone == 1, "model-only author switch restores unmapped bone");
    pmm_extension::Document adapted;
    nf::Capture(*app, adapted);
    Check(nf::Load(*app, adapted), "reopen saved adaptation");
    nf::EvaluateGlobals(app.get(), -9);
    Check(target.parentBone == 2, "remapped accessory parent survives normal reopen once");

    app->AccessorySlot(0) = nullptr;
    Check(nf::Load(*app, document) && countAuthors(0) == 0 && countAuthors(1) == 2,
        "an absent first attachment does not consume later authored bindings");
    nf::Capture(*app, saved);
    Check(pmm_extension::Find(saved, record) && !matches(saved, record, wire) &&
        nf::Load(*app, saved) && countAuthors(1) == 2,
        "saving without first attachment recalculates remaining row indices and CRC");
    app->AccessorySlot(0) = &objects[0];

    const auto fallBack = [&](std::vector<uint8_t> damaged) {
        auto broken = document;
        pmm_extension::Set(broken, record, std::move(damaged));
        Check(nf::Load(*app, broken) && !countAuthors(0) && !countAuthors(1),
            "invalid optional attachment record falls back for all its rows");
        nf::EvaluateGlobals(app.get(), -16.5);
        Check(target.position[0] == 7.5f, "fallback samples the legacy signed accessory interpolation");
        nf::Capture(*app, broken);
        Check(!pmm_extension::Find(broken, record) && matches(broken, environmentRecord, environmentWire) &&
            matches(broken, nf::kPmmKey, base) &&
            matches(broken, nf::kPmmSelectionKey, selection),
            "invalid attachment record is omitted while registered data and selection are retained");
    };
    auto damaged = wire;
    damaged[8] ^= 1; fallBack(damaged);
    damaged = wire;
    damaged[lastEntry] = 3; fallBack(damaged);
    damaged = wire;
    damaged[12] = 2; fallBack(damaged);
    damaged = wire;
    damaged[lastEntry + 16] = 1; fallBack(damaged);
    damaged = wire;
    damaged.pop_back(); fallBack(damaged);

    auto tailCurves = curves;
    for (auto& lane : tailCurves.lanes) {
        auto& points = lane.track.keys;
        points.front().frame = -5;
        points.back().frame = 0;
        if (points.size() == 3) points[1].frame = lane.index == 10 ? -2 : -3;
    }
    const auto freeTail = codec::Encode(*au::Make(au::Family::Accessory, au::Mode::Authored, {}, au::Freeze(tailCurves)));
    const auto nativeTail = codec::Encode(*native);
    const auto appendTail = [&](std::vector<uint8_t>& bytes, uint32_t index, const std::vector<uint8_t>& payload) {
        putU32(bytes, index);
        putU32(bytes, uint32_t(payload.size()));
        bytes.insert(bytes.end(), payload.begin(), payload.end());
    };
    std::vector<uint8_t> tailWire;
    putU32(tailWire, 1); putU32(tailWire, 2); putU32(tailWire, crc.crc32());
    appendTail(tailWire, 0, nativeTail);
    const auto tailEntry = tailWire.size();
    appendTail(tailWire, 4, freeTail);
    pmm_extension::Set(document, tailRecord, tailWire);
    const auto countTails = [&](unsigned slot) {
        unsigned count = 0;
        nf::VisitRegisteredAccessoryKeys(*app, slot, &count, [](void* raw, const nf::detail::Key& row) {
            if (row.zeroIncoming) ++*static_cast<unsigned*>(raw);
        });
        return count;
    };
    Check(nf::Load(*app, document) && countTails(0) == 1 && countTails(1) == 1,
        "native and authored zero leads bind separately to each attachment");
    nf::EvaluateGlobals(app.get(), -3);
    Check(target.position[0] == 99 && target.parentModel == 0 && target.parentBone == 1,
        "zero lead restores the hidden position and paired attachment");
    nf::EvaluateGlobals(app.get(), -5);
    Check(target.position[0] == 21 && target.parentModel == 1,
        "zero lead keeps its exact registered anchor's pose");
    nf::Capture(*app, saved);
    Check(matches(saved, tailRecord, tailWire) && matches(saved, record, wire) &&
        matches(saved, nf::kPmmKey, base) && matches(saved, nf::kPmmSelectionKey, selection) &&
        matches(saved, environmentRecord, environmentWire), "zero lead roundtrip is independent of other registered records");
    Check(nf::Load(*app, saved, {{0, true, {0, 2, 1}}}), "restore zero lead with replacement parent model");
    nf::EvaluateGlobals(app.get(), -3);
    Check(target.parentModel == 0 && target.parentBone == 2, "remap the zero lead's held bone through PMM adaptation");
    nf::EvaluateGlobals(app.get(), -2);
    Check(target.parentModel == 1 && target.parentBone == 1, "preserve bone on the zero lead's hidden model change");
    nf::Capture(*app, adapted);
    Check(nf::Load(*app, adapted), "reopen adapted zero lead");
    nf::EvaluateGlobals(app.get(), -3);
    Check(target.parentBone == 2, "remapped zero lead survives ordinary reopen");

    app->AccessorySlot(0) = nullptr;
    Check(nf::Load(*app, document) && !countTails(0) && countTails(1) == 1,
        "absent first accessory consumes only its own zero lead entry");
    app->AccessorySlot(0) = &objects[0];
    const auto tailFallback = [&](std::vector<uint8_t> damagedTail) {
        auto broken = document;
        pmm_extension::Set(broken, tailRecord, std::move(damagedTail));
        Check(nf::Load(*app, broken) && !countTails(0) && !countTails(1) && countAuthors(1) == 2,
            "invalid accessory zero lead rolls back all its entries and retains ordinary authors");
        nf::Capture(*app, broken);
        Check(!pmm_extension::Find(broken, tailRecord) && matches(broken, record, wire) &&
            matches(broken, nf::kPmmKey, base) && matches(broken, environmentRecord, environmentWire),
            "fallback discards only the invalid accessory extension");
    };
    damaged = tailWire;
    damaged[8] ^= 1; tailFallback(damaged);
    damaged = tailWire;
    damaged.pop_back(); tailFallback(damaged);
    damaged = tailWire;
    damaged.resize(tailEntry);
    appendTail(damaged, 2, nativeTail);
    tailFallback(damaged);
    damaged = tailWire;
    damaged.resize(tailEntry);
    appendTail(damaged, 4, wireAuthor);
    tailFallback(damaged);
    damaged = tailWire;
    damaged.resize(tailEntry);
    damaged[4] = 3;
    appendTail(damaged, 3, nativeTail);
    appendTail(damaged, 4, freeTail);
    tailFallback(damaged);

    Check(nf::Load(*app, document), "restore valid optional attachment before editing anchors");
    target.position[0] = 23;
    Check(nf::RegisterAccessory(app.get(), 1, -1), "insert a later negative attachment key");
    nf::Capture(*app, saved);
    Check(pmm_extension::Find(saved, tailRecord) && nf::Load(*app, saved) && countTails(0) == 1 && countTails(1) == 1,
        "attachment coverage survives save and reopen while a new last key shadows its anchor");
    nf::EvaluateGlobals(app.get(), -3);
    Check(target.position[0] == 22, "dormant coverage does not affect the interval with a newer last key");
    app->CameraMode() = 1;
    nf::SelectRange(app.get(), -1, -1);
    Check(nf::Command(app.get(), 423), "remove the newer last key after reopening the dormant coverage");
    nf::EvaluateGlobals(app.get(), -3);
    Check(target.position[0] == 99, "the retained anchor resumes when it becomes the last key again");
    target.position[0] = 25;
    Check(nf::RegisterAccessory(app.get(), 1, -5) && countTails(1) == 1,
        "registering the same attachment anchor retains its independent coverage");
    nf::EvaluateGlobals(app.get(), -5);
    Check(target.position[0] == 25, "the exact anchor uses the newly registered pose");
    nf::EvaluateGlobals(app.get(), -3);
    Check(target.position[0] == 99, "the open interval retains its hidden shape after same-frame registration");
    nf::Reset(app.get());
    nf::Capture(*app, document);
    Check(!pmm_extension::Find(document, record) && !pmm_extension::Find(document, tailRecord),
        "an empty timeline clears both authored attachment extensions");
    for (unsigned slot = 0; slot < objects.size(); ++slot) {
        app->AccessorySlot(slot) = nullptr;
        app->AccessoryKeys(slot) = nullptr;
    }
    app->ModelSlot(0) = nullptr;
}

static void CheckNegativeCameraAuthorPersistence() {
    namespace nf = negative_frames;
    namespace au = nf::authoring;
    namespace codec = nf::camera_author_codec;
    namespace ac = animation_curve;
    constexpr char key[] = "org.mikudancestudio.timeline.negative_camera_authored.v1";
    auto app = NewTestApp();
    auto parent = std::make_unique<mdl::ModelRecord>();
    std::array<mdl::BoneRecord, 3> bones{};
    parent->boneCount = uint32_t(bones.size()); parent->boneTable = bones.data();
    app->ModelSlot(0) = reinterpret_cast<unsigned char*>(parent.get());
    app->CameraParentModel() = 0; app->CameraParentBone() = 1; app->CameraFov() = 45;
    app->CameraPositionX() = 10;
    Check(nf::RegisterGlobal(app.get(), nf::Global::Camera,-20), "seed lower camera registration");
    app->CameraPositionX() = 20;
    Check(nf::RegisterGlobal(app.get(), nf::Global::Camera,-5), "seed upper camera registration");
    Check(nf::RegisterGlobal(app.get(), nf::Global::Light,-20), "seed unrelated light registration");

    au::Track curves;
    curves.family = au::Family::Camera;
    curves.lanes.resize(11);
    for (unsigned i = 0; i < curves.lanes.size(); ++i) {
        auto& lane = curves.lanes[i];
        lane.index = i;
        lane.track.discrete = i >= 8;
        ac::Key first, last;
        first.frame = -20; last.frame = -5;
        first.interpolation = last.interpolation = i >= 8 ? ac::Interpolation::Step : ac::Interpolation::Linear;
        first.value = last.value = i == 7 ? 45 : i == 10 ? 1 : 0;
        lane.track.keys = {first, last};
    }
    auto extra = curves.lanes[0].track.keys.front();
    extra.frame = -10; extra.value = 97;
    curves.lanes[0].track.keys.insert(curves.lanes[0].track.keys.begin() + 1, extra);
    auto& models = curves.lanes[9].track.keys;
    models.back().frame = -8; models.back().value = 1;
    auto& nativeLane = curves.lanes[3];
    nativeLane.nativeCameraTiming = true;
    nativeLane.interpolationGroup = "rotation";
    nativeLane.nativeControls = {{{20,20,107,107}},{{13,117,104,7}}};
    nativeLane.controlGeometry = {{{0,0,0,0}},{{0,0,0,0}}};
    auto& r = nativeLane.track.keys;
    r[0].value = 10; r[1].value = 70; r[1].interpolation = ac::Interpolation::Bezier;
    curve_editor::NativeCameraInterval interval{};
    interval.first=-20; interval.last=-5; interval.sourceFirst=-21; interval.sourceLast=-4;
    interval.sampleFirst=-20; interval.sampleLast=-6; interval.sourceValueFirst=10; interval.sourceValueLast=70;
    interval.controls={13,117,104,7}; interval.transportTiming=true;
    interval.geometry={r[0].value,r[0].outWeight,r[0].outSlope,r[1].value,r[1].inWeight,r[1].inSlope};
    nativeLane.preservedCameraIntervals = {interval};
    au::NativeData native{};
    native.cameraControlsPresent=true; native.cameraControls[0]=31;
    auto author=au::Make(au::Family::Camera,au::Mode::Authored,native,au::Freeze(curves));
    const auto blob=codec::Encode(*author);
    Check(au::Same(codec::Decode(blob.data(),blob.size()),author),"complete detached camera author round trip");

    pmm_extension::Document document;
    nf::Capture(*app,document);
    const auto base=pmm_extension::Find(document,nf::kPmmKey)->value;
    bone_scale_io::PrefixFingerprint crc; crc.Append(base.data(),base.size());
    const auto u32=[](std::vector<uint8_t>& out, uint32_t value) {
        for(unsigned byte=0;byte<4;++byte)out.push_back(uint8_t(value>>(8*byte)));
    };
    std::vector<uint8_t> wire;
    u32(wire,1);u32(wire,2);u32(wire,crc.crc32());
    for(unsigned i=0;i<2;++i) {u32(wire,i);u32(wire,uint32_t(blob.size()));wire.insert(wire.end(),blob.begin(),blob.end());}
    pmm_extension::Set(document,key,wire);
    const auto authoredCount=[&] {
        unsigned result=0;
        nf::VisitRegisteredCameraKeys(*app,&result,[](void* p,const nf::RegisteredCameraKey& row) {
            if(row.curves && row.curveOverride) ++*static_cast<unsigned*>(p);
        });
        return result;
    };
    Check(nf::Load(*app,document)&&authoredCount()==2,"both staged authors attach to their camera rows");
    nf::EvaluateGlobals(app.get(),-10);
    Check(app->CameraPositionX()==97,"hidden signed point supersedes registered linear interpolation");
    pmm_extension::Document saved;
    nf::Capture(*app,saved);
    Check(pmm_extension::Find(saved,key)&&pmm_extension::Find(saved,key)->value==wire,
          "capture preserves authored bytes, native metadata, handles and preserved intervals");
    Check(nf::Load(*app,saved,{{0,true,{0,2,1}}})&&authoredCount()==2,"loaded author remaps a replaced parent model");
    nf::EvaluateGlobals(app.get(),-9);
    Check(app->CameraParentModel()==0&&app->CameraParentBone()==2,"first model remaps its old bone");
    nf::EvaluateGlobals(app.get(),-8);
    Check(app->CameraParentModel()==1&&app->CameraParentBone()==1,"model-only key changes the remapped bone at the right frame");
    pmm_extension::Document adapted;
    nf::Capture(*app,adapted);
    Check(nf::Load(*app,adapted),"adapted parent data can be reopened without rerunning a remap");
    nf::EvaluateGlobals(app.get(),-9);
    Check(app->CameraParentBone()==2,"reopened author preserves its new bone");

    Check(nf::Load(*app,document),"restore original camera bindings for object removal");
    const auto removal = plugins::CaptureModelRemovalBindings(*app,0);
    std::unique_ptr<plugins::PreparedHistoryChange> pending;
    Check(removal && removal->Prepare(true,pending)==MMS_OK && pending->IsCurrent(),
          "ordinary model removal prepares negative camera bindings together with other scene bindings");
    pending->Publish();
    pending.reset();
    app->ModelSlot(0)=nullptr; // Publish the membership half after the binding half.
    nf::EvaluateGlobals(app.get(),-9);
    Check(app->CameraParentModel()==-1 && app->CameraParentBone()==0,
          "deleted model is detached from the authored camera interval");
    auto replacement=std::make_unique<mdl::ModelRecord>();
    replacement->boneCount=parent->boneCount; replacement->boneTable=bones.data();
    app->ModelSlot(0)=reinterpret_cast<unsigned char*>(replacement.get());
    nf::EvaluateGlobals(app.get(),-9);
    Check(app->CameraParentModel()==-1 && app->CameraParentBone()==0,
          "new model in the same slot does not inherit the camera binding");
    nf::EvaluateGlobals(app.get(),-8);
    Check(app->CameraParentModel()==1 && app->CameraParentBone()==1,
          "model-only switch restores its unrelated bone after the deleted-model section");
    nf::EvaluateGlobals(app.get(),-10);
    Check(app->CameraPositionX()==97,"removal preserves the hidden authored pose");
    app->ModelSlot(0)=nullptr;
    // The enclosing removal transaction publishes references, then restores the
    // retained owner. Its binding participant must prepare without the model.
    Check(removal->Prepare(false,pending)==MMS_OK && pending->IsCurrent(),"model removal undo can prepare while the slot is empty");
    pending->Publish();
    pending.reset();
    app->ModelSlot(0)=reinterpret_cast<unsigned char*>(parent.get());
    nf::EvaluateGlobals(app.get(),-9);
    Check(app->CameraParentModel()==0 && app->CameraParentBone()==1,
          "undo restores the original author's external parent and bone");
    pmm_extension::Document recovered;
    nf::Capture(*app,recovered);
    Check(pmm_extension::Find(recovered,key)&&pmm_extension::Find(recovered,key)->value==wire,
          "undo restores negative registered bindings and authored metadata exactly");

    const auto fallback=[&](std::vector<uint8_t> altered) {
        auto copy=document;
        pmm_extension::Set(copy,key,std::move(altered));
        Check(nf::Load(*app,copy)&&authoredCount()==0&&nf::Count(app.get())==3,
              "bad or stale optional overlay never partially attaches or drops base and unrelated keys");
        nf::EvaluateGlobals(app.get(),-10);
        Check(app->CameraPositionX()!=97,"bad overlay does not supply any hidden curve point");
    };
    auto bad=wire;bad[8]^=1;fallback(std::move(bad)); // Stale row binding.
    bad=wire;bad[20+blob.size()+8]=0;fallback(std::move(bad)); // Malformed second author.
    bad=wire;bad[20+blob.size()]=0;fallback(std::move(bad)); // Duplicate row.
    bad=wire;bad[20+blob.size()]=2;fallback(std::move(bad)); // Light row.
    bad=wire;bad.pop_back();fallback(std::move(bad));
    bad=wire;bad.push_back(0);fallback(std::move(bad));
    nf::Reset(app.get()); app->ModelSlot(0)=nullptr;
}

static void CheckNegativeModelParentRemoval() {
    namespace nf = negative_frames;
    auto app=NewTestApp();
    auto parent=std::make_unique<mdl::ModelRecord>();
    auto follower=std::make_unique<mdl::ModelRecord>();
    auto other=std::make_unique<mdl::ModelRecord>();
    auto replacement=std::make_unique<mdl::ModelRecord>();
    std::array<mdl::BoneRecord,3> parentBones{};
    std::array<mdl::BoneRecord,1> followerBones{},otherBones{},replacementBones{};
    parent->boneTable=parentBones.data();parent->boneCount=uint32_t(parentBones.size());
    follower->boneTable=followerBones.data();follower->boneCount=uint32_t(followerBones.size());
    other->boneTable=otherBones.data();other->boneCount=uint32_t(otherBones.size());
    replacement->boneTable=replacementBones.data();replacement->boneCount=uint32_t(replacementBones.size());
    auto* parentModel=reinterpret_cast<unsigned char*>(parent.get());
    auto* followerModel=reinterpret_cast<unsigned char*>(follower.get());
    app->ModelSlot(0)=parentModel;
    app->ModelSlot(1)=followerModel;
    app->ModelSlot(2)=reinterpret_cast<unsigned char*>(other.get());
    mdl::BoneOrderEntry followerOrder{},parentOrder{};
    mdl::BoneOrder(followerModel)=&followerOrder;follower->boneOrderCount=1;
    mdl::BoneOrder(parentModel)=&parentOrder;parent->boneOrderCount=1;
    auto* previous=g_Block;
    g_Block=app.get();

    for(const auto& [frame,model,bone]:std::array<std::array<int,3>,3>{
            std::array<int,3>{-18,-2,0},{-10,0,2},{-5,2,0}}) {
        followerOrder.linkedModel=model;followerOrder.linkedBone=bone;
        Check(nf::RegisterDisplay(followerModel,frame),"register surviving negative model selector");
    }
    parentOrder.linkedModel=0;parentOrder.linkedBone=1;
    Check(nf::RegisterDisplay(parentModel,-10),"register selector owned by removed model");
    app->CameraFov()=45;app->CameraParentModel()=0;app->CameraParentBone()=1;
    Check(nf::RegisterGlobal(app.get(),nf::Global::Camera,-10),"register negative camera external parent");
    const auto stateCount=nf::Count(app.get());
    const auto followerBefore=nf::ModelSamplingState::Capture(*app,followerModel,1024*1024);
    Check(bool(followerBefore),"freeze original selector source");
    const auto selector=[](const nf::ModelSamplingState& source,int frame,int model,int bone) {
        DisplaySelectorSample sample{};
        source.SampleSelector(0,frame,sample);
        return sample.modelIndex==model&&sample.boneIndex==bone;
    };
    const auto cameraParent=[&](int model,int bone) {
        nf::RegisteredCameraKey current{};
        nf::VisitRegisteredCameraKeys(*app,&current,[](void* data,const nf::RegisteredCameraKey& key) {
            if(key.frame==-10)*static_cast<nf::RegisteredCameraKey*>(data)=key;
        });
        return current.frame==-10&&current.values[9]==model&&current.values[10]==bone;
    };
    const auto removal=plugins::CaptureModelRemovalBindings(*app,0);
    std::unique_ptr<plugins::PreparedHistoryChange> candidate;
    Check(removal&&removal->Prepare(true,candidate)==MMS_OK&&candidate->IsCurrent(),
          "prepare camera and selector model removals in one binding candidate");
    mdl::BoneOrderEntry otherOrder=followerOrder;
    mdl::BoneOrder(followerModel)=&otherOrder;
    Check(!candidate->IsCurrent()&&cameraParent(0,1),
          "a replaced survivor selector table invalidates the entire prepared candidate");
    mdl::BoneOrder(followerModel)=&followerOrder;
    Check(candidate->IsCurrent(),"unchanged selector owner restores candidate validity");
    candidate->Publish();
    candidate.reset();
    app->ModelSlot(0)=nullptr;
    const auto after=nf::ModelSamplingState::Capture(*app,followerModel,1024*1024);
    Check(after&&selector(*after,-10,-1,0)&&cameraParent(-1,0),
          "both kinds of negative binding detach together");
    Check(selector(*after,-18,-2,0)&&selector(*after,-5,2,0)&&selector(*followerBefore,-10,0,2)&&
          nf::Count(app.get())==stateCount,
          "detachment preserves other selectors, the old frozen source and registered keys");
    app->ModelSlot(0)=reinterpret_cast<unsigned char*>(replacement.get());
    const auto reused=nf::ModelSamplingState::Capture(*app,followerModel,1024*1024);
    Check(reused&&selector(*reused,-10,-1,0)&&cameraParent(-1,0),
          "reused slot does not acquire a stale negative binding");
    app->ModelSlot(0)=nullptr;

    app->ModelSlot(1)=nullptr;
    Check(removal->Prepare(false,candidate)==MMS_E_STALE&&!candidate&&cameraParent(-1,0),
          "undo rejects a missing surviving selector owner without changing camera bindings");
    app->ModelSlot(1)=followerModel;
    Check(removal->Prepare(false,candidate)==MMS_OK&&candidate->IsCurrent(),
          "undo prepares while the removed parent slot is still empty");
    candidate->Publish();
    candidate.reset();
    app->ModelSlot(0)=parentModel;
    const auto undo=nf::ModelSamplingState::Capture(*app,followerModel,1024*1024);
    const auto removedOwner=nf::ModelSamplingState::Capture(*app,parentModel,1024*1024);
    Check(undo&&selector(*undo,-10,0,2)&&cameraParent(0,1)&&removedOwner&&selector(*removedOwner,-10,0,1),
          "undo restores external bindings and preserves the restored model's own selector");
    Check(removal->Prepare(true,candidate)==MMS_OK&&candidate->IsCurrent(),
          "redo can prepare after the target model is restored");
    candidate->Publish();
    const auto redo=nf::ModelSamplingState::Capture(*app,followerModel,1024*1024);
    Check(redo&&selector(*redo,-10,-1,0)&&cameraParent(-1,0),
          "redo detaches both negative binding types again");
    nf::Reset(app.get());

    app->CameraMode()=1;
    app->CurrentFrame()=-10;
    const auto registerParents=[&](int slot,int bone) {
        app->CameraParentModel()=followerOrder.linkedModel=slot;
        app->CameraParentBone()=followerOrder.linkedBone=bone;
        Check(nf::RegisterGlobal(app.get(),nf::Global::Camera,-10)&&nf::RegisterDisplay(followerModel,-10),
              "record both parent changes in the private negative history");
    };
    registerParents(0,1);
    registerParents(2,0);
    registerParents(0,2);
    Check(nf::Command(app.get(),400)&&nf::Command(app.get(),400)&&cameraParent(2,0),
          "private history retains references only in undo and redo archives");
    const auto permanent=nf::CaptureModelParentRemoval(*app,{0},true);
    Check(permanent&&permanent->Prepare(false,candidate)==MMS_E_UNSUPPORTED&&!candidate,
          "destructive object removal does not expose a reverse participant");
    Check(permanent->Prepare(true,candidate)==MMS_OK&&candidate->IsCurrent(),
          "irreversible removal prepares even when only private undo and redo refer to the parent");
    candidate->Publish();
    app->ModelSlot(0)=reinterpret_cast<unsigned char*>(replacement.get());
    const auto current=nf::ModelSamplingState::Capture(*app,followerModel,1024*1024);
    Check(current&&selector(*current,-10,2,0)&&cameraParent(2,0),
          "archival detachment preserves the unrelated live bindings");
    Check(nf::Command(app.get(),400)&&nf::Command(app.get(),400),
          "private undo entries remain available after irreversible deletion");
    const auto legacyUndo=nf::ModelSamplingState::Capture(*app,followerModel,1024*1024);
    Check(legacyUndo&&selector(*legacyUndo,-10,-1,0)&&cameraParent(-1,0),
          "private undo cannot restore deleted bindings into a reused slot");
    Check(nf::Command(app.get(),401)&&nf::Command(app.get(),401)&&cameraParent(2,0),
          "private redo can still restore the surviving model");
    Check(nf::Command(app.get(),401)&&nf::Command(app.get(),401),
          "private redo retains later archive entries");
    const auto legacyRedo=nf::ModelSamplingState::Capture(*app,followerModel,1024*1024);
    Check(legacyRedo&&selector(*legacyRedo,-10,-1,0)&&cameraParent(-1,0),
          "private redo cannot restore either deleted binding into a reused slot");
    nf::Reset(app.get());
    app->ModelSlot(0)=app->ModelSlot(1)=app->ModelSlot(2)=nullptr;
    g_Block=previous;
}

static void CheckNegativeAccessoryParentRemoval() {
    namespace nf = negative_frames;
    namespace au = nf::authoring;
    namespace ac = animation_curve;
    auto app = NewTestApp();
    auto removed = std::make_unique<mdl::ModelRecord>();
    auto survivor = std::make_unique<mdl::ModelRecord>();
    auto replacement = std::make_unique<mdl::ModelRecord>();
    std::array<mdl::BoneRecord, 2> bones{};
    for (auto* model : {removed.get(), survivor.get(), replacement.get()}) {
        model->boneCount = uint32_t(bones.size());
        model->boneTable = bones.data();
    }
    const auto token = [](auto* model) { return reinterpret_cast<unsigned char*>(model); };
    app->ModelSlot(0) = token(removed.get());
    app->ModelSlot(1) = token(survivor.get());
    mdl::AccessoryRecord object{};
    mdl::AccessoryKey baseline{};
    baseline.parentModel = -1;
    object.parentModel = 0;
    object.parentBone = 1;
    app->AccessorySlot(0) = &object;
    app->AccessoryKeys(0) = &baseline;
    Check(nf::RegisterAccessory(app.get(), 0, -10) && nf::RegisterAccessory(app.get(), 0, -5),
        "seed authored and raw rows with departing accessory parent");

    au::Track track;
    track.family = au::Family::Accessory;
    track.lanes.resize(12);
    for (unsigned index = 0; index < track.lanes.size(); ++index) {
        auto& lane = track.lanes[index];
        lane.index = index;
        lane.track.discrete = au::detail::Discrete(track.family, index);
        const auto add = [&](int frame, double value) {
            ac::Key key{};
            key.frame = frame;
            key.value = value;
            key.interpolation = lane.track.discrete ? ac::Interpolation::Step : ac::Interpolation::Linear;
            lane.track.keys.push_back(key);
        };
        add(-10, index == 6 || index == 11 ? 1 : 0);
        if (index == 10) {
            add(-8, 1);
            add(-6, 0);
        }
        add(-5, index == 6 || index == 11 ? 1 : 0);
    }
    const auto authored = au::Make(track.family, au::Mode::Authored, {}, au::Freeze(track));
    const auto encoded = nf::environment_author_codec::Encode(*authored);
    pmm_extension::Document document;
    nf::Capture(*app, document);
    const auto& base = pmm_extension::Find(document, nf::kPmmKey)->value;
    bone_scale_io::PrefixFingerprint fingerprint;
    fingerprint.Append(base.data(), base.size());
    std::vector<uint8_t> wire;
    for (uint32_t value : {1u, 1u, fingerprint.crc32(), 1u, uint32_t(encoded.size())})
        for (unsigned i = 0; i < 4; ++i) wire.push_back(uint8_t(value >> (8 * i)));
    wire.insert(wire.end(), encoded.begin(), encoded.end());
    pmm_extension::Set(document, "org.mikudancestudio.timeline.negative_accessory_authored.v1", std::move(wire));
    Check(nf::Load(*app, document), "load accessory authored attachment before removing model");
    const auto parent = [&](int frame, int model, int bone) {
        nf::EvaluateGlobals(app.get(), frame);
        return object.parentModel == model && object.parentBone == bone;
    };
    Check(parent(-9, 0, 1) && parent(-7, 1, 1) && parent(-5, 0, 1),
        "fixture resolves both models and the hidden parent transitions");
    const auto change = nf::CaptureModelParentRemoval(*app, {0});
    std::unique_ptr<plugins::PreparedHistoryChange> prepared;
    Check(change && change->Prepare(true, prepared) == MMS_OK && prepared->IsCurrent(),
        "ordinary model removal prepares attachment rewrite");
    prepared->Publish();
    prepared.reset();
    app->ModelSlot(0) = token(replacement.get());
    Check(parent(-10, -1, 0) && parent(-9, -1, 0) && parent(-7, 1, 1) &&
        parent(-6, -1, 0) && parent(-5, -1, 0) && nf::Count(app.get()) == 2,
        "removal detaches raw and authored parents and preserves surviving hidden bindings under slot reuse");
    app->ModelSlot(0) = nullptr;
    Check(change->Prepare(false, prepared) == MMS_OK && prepared->IsCurrent(),
        "ordinary undo prepares with departing model slot empty");
    prepared->Publish();
    prepared.reset();
    app->ModelSlot(0) = token(removed.get());
    Check(parent(-10, 0, 1) && parent(-9, 0, 1) && parent(-7, 1, 1) && parent(-5, 0, 1),
        "undo restores raw attachment and hidden authored associations");
    Check(change->Prepare(true, prepared) == MMS_OK && prepared->IsCurrent(),
        "ordinary redo prepares after parent restoration");
    prepared->Publish();
    app->ModelSlot(0) = nullptr;
    Check(parent(-9, -1, 0) && parent(-7, 1, 1), "redo preserves only surviving hidden parents");
    nf::Reset(app.get());
    app->ModelSlot(1) = nullptr;
    app->AccessorySlot(0) = nullptr;
    app->AccessoryKeys(0) = nullptr;
}
#endif
static void DuplicateCrossModelNegativePaste() {
    auto app=NewTestApp();
    auto source=std::make_unique<mdl::ModelRecord>();
    auto destination=std::make_unique<mdl::ModelRecord>();
    auto missing=std::make_unique<mdl::ModelRecord>();
    std::array<mdl::BoneRecord,2> sourceBones{};
    std::array<mdl::MorphRecord,2> sourceMorphs{};
    std::array<mdl::BoneRecord,3> targetBones{};
    std::array<mdl::MorphRecord,3> targetMorphs{};
    std::array<mdl::BoneRecord,2> missingBones{};
    std::array<mdl::MorphRecord,3> missingMorphs{};
    for(auto& bone:sourceBones) {std::strcpy(bone.name,"duplicate-bone");bone.rotQuat[3]=1;}
    for(auto& morph:sourceMorphs) std::strcpy(morph.name,"duplicate-morph");
    for(auto& bone:targetBones) bone.rotQuat[3]=1;
    for(auto& bone:missingBones) bone.rotQuat[3]=1;
    std::strcpy(targetBones[0].name,"unrelated");
    std::strcpy(targetBones[1].name,"duplicate-bone");std::strcpy(targetBones[2].name,"duplicate-bone");
    std::strcpy(targetMorphs[0].name,"unrelated");
    std::strcpy(targetMorphs[1].name,"duplicate-morph");std::strcpy(targetMorphs[2].name,"duplicate-morph");
    std::strcpy(missingBones[0].name,"unrelated");std::strcpy(missingBones[1].name,"duplicate-bone");
    std::strcpy(missingMorphs[0].name,"unrelated");
    std::strcpy(missingMorphs[1].name,"duplicate-morph");std::strcpy(missingMorphs[2].name,"duplicate-morph");
    source->boneCount=2;source->boneTable=sourceBones.data();source->morphCount=2;source->morphs=sourceMorphs.data();
    destination->boneCount=3;destination->boneTable=targetBones.data();destination->morphCount=3;destination->morphs=targetMorphs.data();
    missing->boneCount=2;missing->boneTable=missingBones.data();missing->morphCount=3;missing->morphs=missingMorphs.data();
    auto* src=reinterpret_cast<unsigned char*>(source.get());
    auto* dst=reinterpret_cast<unsigned char*>(destination.get());
    auto* incomplete=reinterpret_cast<unsigned char*>(missing.get());
    app->ModelSlot(0)=src;app->ModelSlot(1)=dst;app->ModelSlot(2)=incomplete;
    app->SelectedModelSlot()=0;app->CameraMode()=0;
    auto* previous=g_Block;g_Block=app.get();
    sourceBones[1].trans[0]=7.0f;
    Check(negative_frames::RegisterBone(src,1,-10),"duplicate source second bone registers");
    Check(negative_frames::RegisterMorph(src,1,-10,.75f),"duplicate source second morph registers");
    negative_frames::SelectRange(app.get(),-10,-10);
    Check(negative_frames::Command(app.get(),420),"copy only the second duplicate negative tracks");
    targetBones[1].trans[0]=1.25f;targetMorphs[1].value=.25f;
    app->SelectedModelSlot()=1;app->CurrentFrame()=-20;
    Check(negative_frames::Command(app.get(),421),"cross-model duplicate negative paste is handled");
    negative_frames::EvaluateModel(dst,-20);
    Check(targetBones[2].trans[0]==7.0f && targetMorphs[2].value==.75f,
          "negative paste reaches second same-name destination tracks after unrelated entries");
    Check(targetBones[1].trans[0]==1.25f && targetMorphs[1].value==.25f,
          "negative paste leaves first same-name destination tracks untouched");
    missingBones[1].trans[0]=2.0f;missingMorphs[2].value=.125f;
    const auto before=negative_frames::Count(app.get());
    app->SelectedModelSlot()=2;app->CurrentFrame()=-30;app->SceneModified()=0;
    negative_frames::Command(app.get(),421);
    Check(negative_frames::Count(app.get())==before && app->SceneModified()==0,
          "missing duplicate target rejects the entire negative paste without a new edit");
    negative_frames::EvaluateModel(incomplete,-30);
    Check(missingBones[1].trans[0]==2.0f && missingMorphs[2].value==.125f,
          "missing duplicate target leaves both bone and valid morph unchanged");
    negative_frames::Reset(app.get());bone_scale::Forget(src);bone_scale::Forget(dst);bone_scale::Forget(incomplete);
    g_Block=previous;
}
void CheckSelectionPersistence() {
    constexpr char selectionKey[]="org.mikudancestudio.timeline.negative_selection.v1";
    auto app=NewTestApp();auto record=std::make_unique<mdl::ModelRecord>();
    std::array<mdl::BoneRecord,1> bones{};std::array<mdl::MorphRecord,1> morphs{};
    std::array<std::uint32_t,1> boneRows{1},morphRows{2};
    mdl::IkChain ik{};mdl::BoneOrderEntry parent{};mdl::AccessoryRecord accessory{};
    auto* model=reinterpret_cast<unsigned char*>(record.get());
    record->boneCount=record->morphCount=1;record->boneTable=bones.data();record->morphs=morphs.data();
    record->boneKeyIndices=boneRows.data();record->morphKeyIndices=morphRows.data();
    record->ikChainCount=record->boneOrderCount=1;record->ikChains=&ik;mdl::BoneOrder(model)=&parent;
    record->loadComplete=ik.enabled=1;parent.linkedModel=-1;
    std::strcpy(bones[0].name,"bone");std::strcpy(morphs[0].name,"morph");bones[0].rotQuat[3]=1;
    app->ModelSlot(0)=model;app->AccessorySlot(0)=&accessory;
    app->state.jointLineMap[0]=0;app->state.jointLineMap[1]=-1;
    app->CameraFov()=40;app->CameraParentModel()=-1;accessory.parentModel=-1;
    accessory.scale=accessory.opacity=1;
    auto* previous=g_Block;g_Block=app.get();
    for(int frame:{-10,-20}) {
        bones[0].trans[0] = float(-frame);
        ik.enabled = frame == -10;
        parent.linkedModel = frame == -10 ? -2 : -1;
        Check(negative_frames::RegisterBone(model,0,frame),"selection fixture bone registers");
        Check(negative_frames::RegisterMorph(model,0,frame,frame == -10 ? 1.5f : -.5f),"selection fixture morph registers");
        Check(negative_frames::RegisterDisplay(model,frame),"selection fixture visibility, IK and parent register");
        for(auto kind:{negative_frames::Global::Camera,negative_frames::Global::Light,
                      negative_frames::Global::Shadow,negative_frames::Global::Gravity})
            Check(negative_frames::RegisterGlobal(app.get(),kind,frame),"selection fixture global registers");
        Check(negative_frames::RegisterAccessory(app.get(),0,frame),"selection fixture accessory registers");
    }
    for(int mode:{0,1}) {
        app->CameraMode()=mode;
        for(int row=0;row<(mode?5:3);++row)
            Check(negative_frames::SelectCell(app.get(),-10,row,row!=0),"mixed selection covers every negative track type");
    }
    const auto checkSelection=[&](bool selected) {
        for(int mode:{0,1}) {
            app->CameraMode()=mode;
            for(int row=0;row<(mode?5:3);++row) {
                Check(negative_frames::CellSelected(app.get(),-10,row)==selected,"negative track restores selected state");
                Check(!negative_frames::CellSelected(app.get(),-20,row),"negative track preserves unselected state");
            }
        }
    };
    checkSelection(true);
    pmm_extension::Document document;negative_frames::Capture(*app,document);
    const auto originalKeys=pmm_extension::Find(document,negative_frames::kPmmKey)->value;
    Check(originalKeys.size()==8+20*164 && originalKeys[0]==1,"selection persistence keeps legacy negative key layout");
    negative_frames::Reset(app.get());
    Check(negative_frames::Load(*app,document)&&negative_frames::Count(app.get())==20,"all negative track types roundtrip");
    negative_frames::EvaluateModel(model,std::nextafter(-10.0,-20.0));
    Check(parent.linkedModel==-1,"negative PMM retains inherited selector before cut");
    negative_frames::EvaluateModel(model,-10);
    Check(parent.linkedModel==-2,"negative PMM retains ground selector at cut");
#if !MMD_ORIGINAL_PROFILE
    const auto frozen = negative_frames::ModelSamplingState::Capture(*app, model, 1024 * 1024);
    Check(frozen && frozen->RetainedBytes()>0,"negative model sampling captures owned rows");
#endif
    checkSelection(true);
    const auto* selection=pmm_extension::Find(document,selectionKey);
    Check(selection && selection->value.size()==12+20,"negative selection has an independent versioned extension");
    const auto selectionBytes=selection->value;

    const auto checkIgnored=[&](const pmm_extension::Document& input) {
        Check(negative_frames::Load(*app,input)&&negative_frames::Count(app.get())==20,
              "ignored selection metadata never drops negative keyframes");
        checkSelection(false);
    };
    auto legacy=document;pmm_extension::Erase(legacy,selectionKey);checkIgnored(legacy);
    auto malformed=document;
    for(std::size_t offset:{std::size_t(0),std::size_t(4),std::size_t(8),std::size_t(12)}) {
        auto bytes=selectionBytes;bytes[offset]=offset==12?2:std::uint8_t(bytes[offset]^1);
        pmm_extension::Set(malformed,selectionKey,std::move(bytes));checkIgnored(malformed);
    }
    auto truncated=selectionBytes;truncated.pop_back();
    pmm_extension::Set(malformed,selectionKey,std::move(truncated));checkIgnored(malformed);
    auto oversized=selectionBytes;oversized.push_back(0);
    pmm_extension::Set(malformed,selectionKey,std::move(oversized));checkIgnored(malformed);
    auto stale=document;auto changedKeys=originalKeys;
    changedKeys[8+12]=std::uint8_t(changedKeys[8+12]-1); // Same count, first bone moves from -10 to -11.
    pmm_extension::Set(stale,negative_frames::kPmmKey,std::move(changedKeys));checkIgnored(stale);
    app->CameraMode()=0;
    Check(!negative_frames::CellSelected(app.get(),-11,1),"stale metadata cannot select a key moved by an older writer");

    app->ModelSlot(0)=nullptr;
    Check(negative_frames::Load(*app,document)&&negative_frames::Count(app.get())==10,
          "missing model skips only its negative keys");
    app->CameraMode()=1;
    for(int row=0;row<5;++row) {
        Check(negative_frames::CellSelected(app.get(),-10,row),"skipped keys do not shift later selection flags");
        Check(!negative_frames::CellSelected(app.get(),-20,row),"skipped keys do not select later unselected keys");
    }
    app->ModelSlot(0)=model;
    Check(negative_frames::Load(*app,document),"original selection fixture reloads");
    pmm_extension::Document recaptured;negative_frames::Capture(*app,recaptured);
    Check(pmm_extension::Find(recaptured,negative_frames::kPmmKey)->value==originalKeys,
          "selection roundtrip leaves legacy negative key bytes unchanged");
    Check(pmm_extension::Find(recaptured,selectionKey)->value==selectionBytes,
          "all visibility, IK and parent flags survive selection roundtrip");
#if !MMD_ORIGINAL_PROFILE
    auto target = std::make_unique<mdl::ModelRecord>();
    std::array<mdl::BoneRecord, 2> targetBones{};
    target->boneCount=static_cast<std::uint32_t>(targetBones.size());
    target->boneTable=targetBones.data();
    app->ModelSlot(1)=reinterpret_cast<unsigned char*>(target.get());
    parent.linkedModel=1;
    parent.linkedBone=0;
    Check(negative_frames::RegisterDisplay(model,-30),"register negative parent targeting the replaced model");
    pmm_extension::Document unadapted;
    negative_frames::Capture(*app,unadapted);
    Check(negative_frames::Load(*app,unadapted,{{1,true,{1,0}}}),"load negative selector against adapted target");
    negative_frames::EvaluateModel(model,-30);
    Check(parent.linkedModel==1 && parent.linkedBone==1,"negative selector remaps replacement bone ordinal");
    negative_frames::EvaluateModel(model,-10);
    Check(parent.linkedModel==-2 && parent.linkedBone==0,"negative selector adaptation keeps ground sentinel");
    app->ModelSlot(1)=nullptr;
#endif
    negative_frames::Reset(app.get());negative_frames::Capture(*app,recaptured);
    Check(!pmm_extension::Find(recaptured,negative_frames::kPmmKey) && !pmm_extension::Find(recaptured,selectionKey),
          "empty negative tracks remove both payload and selection metadata");
#if !MMD_ORIGINAL_PROFILE
    app->ModelSlot(0)=nullptr;
    BoneMotionSample pose{};
    pose.physicsDisabled=true;
    float weight=0;
    DisplaySelectorSample selector{23,17,4,99};
    Check(frozen->SampleBone(0,-15,pose) && pose.position[0]==15 && pose.physicsDisabled &&
          frozen->SampleMorph(0,-15,weight) && weight==.5f,
          "detached negative bone and morph interpolate after source eviction");
    frozen->SampleSelector(0,std::nextafter(-10.0,-20.0),selector);
    Check(selector.modelIndex==-1,"detached negative selector stays inherited before cut");
    frozen->SampleSelector(0,-10,selector);
    Check(selector.modelIndex==-2 && selector.boneIndex==0 && selector.windowStart==4 && selector.windowEnd==99,
          "detached negative selector retains ground and baseline windows");
    std::uint8_t enabled=7;
    frozen->SampleIk(0,std::nextafter(-10.0,-20.0),enabled);
    Check(enabled==0,"detached negative IK is disabled before the registered cut");
    frozen->SampleIk(0,-10,enabled);
    Check(enabled==1,"detached negative IK enables at the registered cut");
#endif
    bone_scale::Forget(model);g_Block=previous;
}
static void CheckAccessorySlotIdentity(bool sameFrame) {
    auto app=NewTestApp();
    // Keep both objects alive: switching the slot back must recover A's keys.
    mdl::AccessoryRecord a{},b{};
    a.scale=b.scale=a.opacity=b.opacity=1;
    a.parentModel=b.parentModel=-1;
    a.visible=1;b.shadowEnabled=1;
    auto* previous=g_Block;g_Block=app.get();
    app->CameraFov()=40;app->CameraParentModel()=-1;
    app->CameraPositionX()=300;
    Check(negative_frames::RegisterGlobal(app.get(),negative_frames::Global::Camera,-30),"identity fixture first camera key registers");
    app->CameraPositionX()=340;
    Check(negative_frames::RegisterGlobal(app.get(),negative_frames::Global::Camera,-10),"identity fixture second camera key registers");
    const int firstA=sameFrame?-30:-25,lastA=sameFrame?-10:-15;
    app->AccessorySlot(0)=&a;a.position[0]=10;
    Check(negative_frames::RegisterAccessory(app.get(),0,firstA),"identity fixture first A key registers");
    a.position[0]=30;
    Check(negative_frames::RegisterAccessory(app.get(),0,lastA),"identity fixture second A key registers");
    app->AccessorySlot(0)=&b;b.position[0]=100;
    Check(negative_frames::RegisterAccessory(app.get(),0,-30),"identity fixture first B key registers");
    b.position[0]=200;
    Check(negative_frames::RegisterAccessory(app.get(),0,-10),"identity fixture second B key registers");
    Check(negative_frames::Count(app.get())==6,"slot reuse retains both accessory identities and camera keys");
    const auto evaluate=[&](int frame,float expected,const char* message) {
        auto* active=app->AccessorySlot(0);
        auto* inactive=active==&a?&b:&a;
        const float inactivePosition=inactive->position[0];
        active->position[0]=-999;app->CameraPositionX()=-999;
        negative_frames::EvaluateGlobals(app.get(),frame);
        Check(std::abs(active->position[0]-expected)<1e-5f,message);
        Check(active->visible==(active==&a) && active->shadowEnabled==(active==&b),
              "slot evaluation uses discrete flags from the current accessory only");
        Check(inactive->position[0]==inactivePosition,"slot evaluation leaves detached accessory pose untouched");
        const float camera=frame<=-30?300.0f:300.0f+2.0f*(frame+30);
        Check(std::abs(app->CameraPositionX()-camera)<1e-5f,"accessory slot reuse leaves camera exact keys and interpolation intact");
        Check(negative_frames::Count(app.get())==6,"evaluation retains dormant accessory keys for restoration");
    };
    for(int frame:{-40,-30,-25,-20,-15,-10})
        evaluate(frame,frame<=-30?100.0f:100.0f+5.0f*(frame+30),
                 sameFrame?"same-frame slot reuse evaluates B without A keys":"different-frame slot reuse evaluates B without A keys");
    app->AccessorySlot(0)=&a;
    evaluate(-40,10,"restored A clamps to its own first key without B keys");
    evaluate(firstA,10,"restored A recovers its first exact key");
    evaluate(-20,20,"restored A interpolates only its retained keys");
    evaluate(lastA,30,"restored A recovers its last exact key");
    app->AccessorySlot(0)=&b;
    evaluate(-20,150,"switching back to B recovers its unchanged track");
    negative_frames::Reset(app.get());g_Block=previous;
}
int main(int argc,char** argv) {
#if !MMD_ORIGINAL_PROFILE
    if(argc==2 && std::strcmp(argv[1],"--value-persistence")==0) {
        CheckNegativeValuePersistence();
        std::printf("PASS negative value persistence checks=%u\n",checks);
        return 0;
    }
    if(argc==2 && std::strcmp(argv[1],"--accessory-author-persistence")==0) {
        CheckNegativeAccessoryAuthorPersistence();
        std::printf("PASS negative accessory author checks=%u\n",checks);
        return 0;
    }
    if(argc==2 && std::strcmp(argv[1],"--camera-parent-removal")==0) {
        CheckNegativeCameraAuthorPersistence();
        CheckNegativeModelParentRemoval();
        std::printf("PASS negative parent binding checks=%u\n",checks);
        return 0;
    }
    if(argc==2 && std::strcmp(argv[1],"--accessory-parent-removal")==0) {
        CheckNegativeAccessoryParentRemoval();
        std::printf("PASS negative accessory parent removal checks=%u\n",checks);
        return 0;
    }
#endif
    if(argc==2 && (std::strcmp(argv[1],"--accessory-identity-same-frame")==0 ||
                   std::strcmp(argv[1],"--accessory-identity-different-frame")==0)) {
        CheckAccessorySlotIdentity(std::strcmp(argv[1],"--accessory-identity-same-frame")==0);
        std::printf("PASS accessory identity checks=%u\n",checks);
        return 0;
    }
    int first=0,last=0,value=0;
    Check(frame_limits::ParseSigned("-1",value)&&value==-1,"signed cursor accepts negative frame");
    Check(!frame_limits::Parse("-1",value),"native key parser remains nonnegative");
    Check(!frame_limits::ParseSigned("-2147483648",value),"reserved signed boundary is rejected");
    Check(frame_limits::ResolveRange(0,-1,600,first,last)&&first==0&&last==600,"zero to minus one selects whole positive range");
    Check(frame_limits::ResolveRange(-10,-1,600,first,last)&&first==-10&&last==-1,"ordered negative bounds remain literal");
    Check(frame_limits::ResolveRange(100,5,600,first,last)&&first==100&&last==596,"inverted positive right bound counts from end");
    Check(frame_limits::ResolveRange(100,-5,600,first,last)&&last==596,"inverted negative right bound counts from end");
    Check(frame_limits::ResolveRange(-10,20,600,first,last,true)&&first==0&&last==20,"playback clips negative start");
    Check(!frame_limits::ResolveRange(-10,-1,600,first,last,true),"negative-only range cannot play");
    Check(frame_limits::ResolveRange(0,0,600,first,last)&&last==0,"normal zero endpoints are not expanded");

    auto app=NewTestApp();auto record=std::make_unique<mdl::ModelRecord>();
    std::array<mdl::BoneRecord,2> bones{};std::array<mdl::MorphRecord,2> morphs{};
    std::array<mdl::BoneKey,2> originalBoneKeys{};std::array<mdl::MorphKey,2> originalMorphKeys{};
    std::array<unsigned char,2> selected{},dirty{};
    auto* model=reinterpret_cast<unsigned char*>(record.get());
    record->boneCount=2;record->boneTable=bones.data();record->boneKeys=originalBoneKeys.data();
    record->morphCount=2;record->morphs=morphs.data();record->morphKeys=originalMorphKeys.data();
    record->boneSelection=selected.data();record->bonePhysicsState=dirty.data();
    std::strcpy(bones[0].name,"bone");std::strcpy(morphs[1].name,"morph");
    bones[0].rotQuat[3]=bones[1].rotQuat[3]=1;
    app->ModelSlot(0)=model;app->CurrentFrame()=-10;
    auto* previous=g_Block;g_Block=app.get();
    bones[0].trans[0]=10;
    Check(negative_frames::RegisterBone(model,0,-10),"negative bone key registers outside native pool");
    Check(negative_frames::RegisterMorph(model,1,-10,.8f),"negative morph key registers outside native pool");
    Check(record->maxFrame==0 && originalBoneKeys[0].frame==0 && originalBoneKeys[0].next==0 && originalMorphKeys[1].next==0,
        "negative registration never wraps native frame fields or changes positive duration");
    bones[0].trans[0]=0;morphs[1].value=0;
    negative_frames::EvaluateModel(model,-5);
    Check(std::abs(bones[0].trans[0]-5)<1e-5 && std::abs(morphs[1].value-.4f)<1e-5,
        "negative bone and morph interpolate toward the independent frame-zero baseline");
    app->CameraPositionX()=12;app->CameraFov()=40;app->CameraParentModel()=-1;app->CameraParentBone()=0;app->CameraPerspective()=1;
    Check(negative_frames::RegisterGlobal(app.get(),negative_frames::Global::Camera,-10),"negative camera register");
    app->LightDirection()[0]=.7f;
    Check(negative_frames::RegisterGlobal(app.get(),negative_frames::Global::Light,-10),"negative light register");
    app->CameraPositionX()=0;negative_frames::EvaluateGlobals(app.get(),-10);
    Check(app->CameraPositionX()==12,"negative global seek restores exact key");
    app->CameraMode()=0;negative_frames::SelectRange(app.get(),-10,-1);
    Check(negative_frames::Command(app.get(),420),"negative keyframes copy");
    app->CurrentFrame()=-30;
    Check(negative_frames::Command(app.get(),421),"negative keyframes paste at signed destination");
    Check(negative_frames::Count(app.get())==6,"copy inserts bone and morph at negative frame without changing global keys");
    pmm_extension::Document document;negative_frames::Capture(*app,document);
    Check(pmm_extension::Find(document,negative_frames::kPmmKey)!=nullptr,"negative keys are encoded in MMSXPMM2 namespaced record");
    Check(pmm_extension::Representable(document),"negative extension is representable by existing v2 codec");
    {
        constexpr char nativeKey[]="org.mikudancestudio.timeline.negative_bone_native.v1";
        const auto& base=pmm_extension::Find(document,negative_frames::kPmmKey)->value;
        bone_scale_io::PrefixFingerprint fingerprint;
        fingerprint.Append(base.data(),base.size());
        std::vector<uint8_t> wire(40);
        const auto set=[&](unsigned offset,uint32_t value) {
            for(unsigned byte=0;byte<4;++byte)wire[offset+byte]=uint8_t(value>>(8*byte));
        };
        set(0,1);set(4,1);set(8,fingerprint.crc32());set(16,3);
        wire[20]=17;wire[36]=42;
        auto typed=document;
        pmm_extension::Set(typed,nativeKey,wire);
        const auto hasTyped=[&] {
            bool found=false;
            negative_frames::VisitRegisteredBoneKeys(*app,model,&found,
                [](void* context,const negative_frames::RegisteredBoneKey& key) {
                if(key.frame==-10&&key.nativeControls&&key.physicsKnown&&key.physicsDisabled&&
                   key.interpolation[0]==17&&key.scaleInterpolation[0]==42)*static_cast<bool*>(context)=true;
            });
            return found;
        };
        Check(negative_frames::Load(*app,typed)&&hasTyped(),"bound signed bone metadata loads atomically");
        wire[20]=128;
        pmm_extension::Set(typed,nativeKey,wire);
        app->CurrentFrame()=37;
        Check(!negative_frames::Load(*app,typed)&&hasTyped()&&app->CurrentFrame()==37,
            "malformed signed controls preserve live keys and cursor");
        set(8,fingerprint.crc32()^1u);
        pmm_extension::Set(typed,nativeKey,wire);
        Check(negative_frames::Load(*app,typed)&&!hasTyped()&&negative_frames::Count(app.get())==6,
            "stale signed control record cannot attach to changed base rows");
    }
    negative_frames::Reset(app.get());app->CurrentFrame()=0;
    Check(negative_frames::Load(*app,document)&&negative_frames::Count(app.get())==6&&app->CurrentFrame()==-30,
        "negative keys and signed cursor survive extension roundtrip");
    auto corrupt=document;pmm_extension::Set(corrupt,negative_frames::kPmmKey,{1,2,3});
    app->CurrentFrame()=37;
    Check(!negative_frames::Load(*app,corrupt)&&negative_frames::Count(app.get())==6,"malformed negative payload cannot partially replace tracks");
    Check(app->CurrentFrame()==37,"malformed extension cannot partially restore signed cursor");
    bones[0].trans[0]=0;morphs[1].value=0;negative_frames::EvaluateModel(model,-30);
    Check(bones[0].trans[0]==10 && morphs[1].value==.8f,"roundtrip preserves pasted negative values");
    std::array<std::uint32_t,2> boneRows{1,3},morphRows{4,2};
    record->boneKeyIndices=boneRows.data();record->morphKeyIndices=morphRows.data();
    negative_frames::SelectBox(app.get(),-31,-29,1,2,true,false);
    negative_frames::SelectColumns(app.get());
    Check(negative_frames::Command(app.get(),420),"negative marquee and vertical selection produce clipboard");
    app->CurrentFrame()=-50;negative_frames::Command(app.get(),421);
    Check(negative_frames::Count(app.get())==8,"vertical selection includes both bone and morph at same negative frame");
    negative_frames::SelectBox(app.get(),-11,-9,2,3,true,false);
    negative_frames::Command(app.get(),420);app->CurrentFrame()=-70;negative_frames::Command(app.get(),421);
    Check(negative_frames::Count(app.get())==9,"replacement marquee selects only matching frame and row");
    negative_frames::SelectBox(app.get(),-51,1,1,4,true,false);
    negative_frames::SelectBox(app.get(),-51,-49,1,4,false,true);
    negative_frames::Command(app.get(),420);app->CurrentFrame()=-100;negative_frames::Command(app.get(),421);
    Check(negative_frames::Count(app.get())==13,"cross-zero marquee and subtractive marquee retain remaining negative keys");
    negative_frames::RegisterBone(model,0,-4);
    negative_frames::SelectCell(app.get(),-10,1,false);
    negative_frames::BeginDrag(app.get());negative_frames::Drag(app.get(),100);
    Check(negative_frames::CellSelected(app.get(),-5,1),"negative drag stops before an unselected key without overwriting it");
    negative_frames::Drag(app.get(),0);negative_frames::EndDrag(app.get());
    Check(negative_frames::CellSelected(app.get(),-10,1),"returning to drag anchor restores exact original frame");
    app->CameraMode()=1;app->CurrentFrame()=0;
    negative_frames::SelectCell(app.get(),-10,0,false);
    negative_frames::BeginDrag(app.get());negative_frames::Drag(app.get(),100);negative_frames::EndDrag(app.get());
    Check(negative_frames::CellSelected(app.get(),-1,0),"signed drag preserves the frame zero boundary");
    // A drag plan stores positions in the press-time key vector. Commands that
    // change that vector (delete / undo / redo / clear / restore) must stop the
    // drag so the next mouse move cannot index a stale or unrelated key.
    negative_frames::Reset(app.get());
    app->MainWindow()=nullptr;app->CameraMode()=1;app->CurrentFrame()=-10;
    Check(negative_frames::RegisterGlobal(app.get(),negative_frames::Global::Camera,-10),"drag guard fixture registers a negative key");
    negative_frames::SelectCell(app.get(),-10,0,false);
    negative_frames::BeginDrag(app.get());negative_frames::Drag(app.get(),3);
    Check(negative_frames::CellSelected(app.get(),-7,0),"ordinary drag still moves the selected key");
    negative_frames::Drag(app.get(),0);negative_frames::EndDrag(app.get());
    Check(negative_frames::CellSelected(app.get(),-10,0),"reversing back to the anchor still restores the original frame");
    Check(negative_frames::Command(app.get(),400)&&negative_frames::Count(app.get())==0,
          "a cancelled drag still leaves no empty private history record");

    Check(negative_frames::RegisterGlobal(app.get(),negative_frames::Global::Camera,-10),"delete fixture registers the dragged key");
    Check(negative_frames::RegisterGlobal(app.get(),negative_frames::Global::Camera,-20),"delete fixture registers a bystander key");
    negative_frames::SelectCell(app.get(),-10,0,false);
    negative_frames::BeginDrag(app.get());negative_frames::Drag(app.get(),2);
    Check(negative_frames::CellSelected(app.get(),-8,0),"drag plan is live before delete");
    Check(negative_frames::Command(app.get(),423),"delete during drag succeeds");
    Check(negative_frames::Count(app.get())==1,"delete during drag removes only the selected key");
    negative_frames::Drag(app.get(),6);
    Check(negative_frames::SelectCell(app.get(),-20,0,false),"stale drag cannot move the bystander key");
    Check(negative_frames::Count(app.get())==1,"stale drag cannot restore the deleted key");
    negative_frames::EndDrag(app.get());

    negative_frames::Reset(app.get());
    Check(negative_frames::RegisterGlobal(app.get(),negative_frames::Global::Camera,-10),"undo fixture registers a negative key");
    negative_frames::SelectCell(app.get(),-10,0,false);
    negative_frames::BeginDrag(app.get());negative_frames::Drag(app.get(),2);
    Check(negative_frames::CellSelected(app.get(),-8,0),"drag plan is live before undo");
    Check(negative_frames::Command(app.get(),400),"undo during drag succeeds");
    Check(negative_frames::CellSelected(app.get(),-10,0),"undo during drag restores the pressed frame");
    negative_frames::Drag(app.get(),4);
    Check(negative_frames::CellSelected(app.get(),-10,0)&&!negative_frames::CellSelected(app.get(),-6,0),
          "stale drag after undo cannot overwrite the restored key");
    Check(negative_frames::Command(app.get(),401),"redo during drag is still available");
    Check(negative_frames::CellSelected(app.get(),-8,0),"redo restores the dragged frame as one operation");
    negative_frames::Drag(app.get(),4);negative_frames::EndDrag(app.get());
    Check(negative_frames::CellSelected(app.get(),-8,0),"stale drag after redo cannot move the key again");

    negative_frames::Reset(app.get());
    Check(negative_frames::RegisterGlobal(app.get(),negative_frames::Global::Camera,-10),"clear fixture registers a negative key");
    negative_frames::SelectCell(app.get(),-10,0,false);
    negative_frames::BeginDrag(app.get());negative_frames::Drag(app.get(),2);
    negative_frames::Reset(app.get());
    Check(negative_frames::Count(app.get())==0,"clear drops the dragged key set");
    negative_frames::Drag(app.get(),5);negative_frames::EndDrag(app.get());
    Check(negative_frames::Count(app.get())==0,"stale drag after clear cannot index the dropped key set");

    Check(negative_frames::RegisterGlobal(app.get(),negative_frames::Global::Camera,-10),"restore fixture registers a negative key");
    negative_frames::SelectCell(app.get(),-10,0,false);
    negative_frames::BeginDrag(app.get());negative_frames::Drag(app.get(),2);
    pmm_extension::Document empty;
    Check(negative_frames::Load(*app,empty),"windowless restore replaces the negative tracks");
    Check(negative_frames::Count(app.get())==0,"restore clears the drag-time key set");
    negative_frames::Drag(app.get(),5);negative_frames::EndDrag(app.get());
    Check(negative_frames::Count(app.get())==0,"stale drag after restore cannot index the replaced key set");

    Check(negative_frames::RegisterGlobal(app.get(),negative_frames::Global::Camera,-10),"post-interruption fixture registers a negative key");
    negative_frames::SelectCell(app.get(),-10,0,false);
    negative_frames::BeginDrag(app.get());negative_frames::Drag(app.get(),4);
    Check(negative_frames::CellSelected(app.get(),-6,0),"valid drag still works after every interruption");
    negative_frames::Drag(app.get(),0);negative_frames::EndDrag(app.get());
    Check(negative_frames::CellSelected(app.get(),-10,0),"reversing back still restores the frame after interruptions");
    negative_frames::BeginDrag(app.get());negative_frames::Drag(app.get(),3);negative_frames::EndDrag(app.get());
    Check(negative_frames::Command(app.get(),400)&&negative_frames::CellSelected(app.get(),-10,0),
          "one undo reverts a whole drag");
    Check(negative_frames::Command(app.get(),401)&&negative_frames::CellSelected(app.get(),-7,0),
          "one redo reapplies the whole drag");

    negative_frames::Reset(app.get());bone_scale::Forget(model);g_Block=previous;
    CheckNativeFrameZeroProjection(Check);
    DuplicateCrossModelNegativePaste();
    CheckSelectionPersistence();
    CheckAccessorySlotIdentity(true);
    CheckAccessorySlotIdentity(false);
#if !MMD_ORIGINAL_PROFILE
    CheckNegativeValuePersistence();
    CheckNegativeEnvironmentAuthorPersistence();
    CheckNegativeAccessoryAuthorPersistence();
    CheckNegativeCameraAuthorPersistence();
    CheckNegativeModelParentRemoval();
    CheckNegativeAccessoryParentRemoval();
#endif
    std::printf("PASS negative frames checks=%u\n",checks);
}
