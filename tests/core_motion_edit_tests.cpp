#include "core/motion_edit.hpp"
#include "mikumikustudio/frame_limits.hpp"
#include "mikumikustudio/motion_math.hpp"

#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using namespace mikumikustudio;
using namespace mikumikustudio::core;
constexpr auto name = U"左腕";
constexpr Quat identity{0, 0, 0, 1};

void Check(bool pass, const char* message) {
    if (!pass) throw std::runtime_error(message);
}

bool Same(const BoneKey& a, const BoneKey& b) {
    return a.frame == b.frame && a.translation == b.translation && a.rotation == b.rotation &&
           a.interpolation == b.interpolation && a.physics == b.physics;
}

void Sampling() {
    MotionEdit edit;
    auto first = edit.Sample(name, 0);
    Check(first.translation == Vec3{} && first.rotation == identity && first.physics &&
          first.interpolation[0] == 20 && first.interpolation[15] == 107, "missing track rest pose");
    auto last = edit.Sample(name, 8);
    last.translation = {8, 8, 8};
    // The negative quaternion represents a quarter turn about +Z.
    last.rotation = {0, 0, -.7071067812f, -.7071067812f};
    last.interpolation = {20,20,20,20, 0,20,107,107, 107,107,107,107, 20,107,127,127};
    Check(edit.Set(name, last), "insert last");
    Check(Same(edit.Sample(name, 0), first), "missing zero key");
    first.physics = false;
    Check(edit.Set(name, first), "insert before first");
    auto mid = edit.Sample(name, 4);
    const float ease = motion_math::CurveTime({20,107,107,127}, .5f);
    Check(mid.frame == 4 && !mid.physics && mid.interpolation == last.interpolation,
          "active switch or incoming curve");
    Check(mid.translation[0] < 4 && mid.translation[1] == 4 && mid.translation[2] == 8 * ease,
          "independent XYZ easing");
    Check(std::abs(mid.rotation[2] - std::sin(.7853981634f * ease)) < 1e-5f &&
          std::abs(mid.rotation[3] - std::cos(.7853981634f * ease)) < 1e-5f,
          "shortest arc rotation easing");
    Check(Same(edit.Sample(name, 8), last), "exact endpoint");
    auto held = last;
    held.frame = 9;
    Check(Same(edit.Sample(name, 9), held), "hold after final key");

    Model model;
    model.bones.emplace_back().name = name;
    const auto pose = [&] {
        Pose result;
        std::string error;
        if (!Evaluate(model, edit.Data(), 4, result, error)) throw std::runtime_error(error);
        return result.skin.at(0);
    };
    const auto original = pose();
    Check(edit.Set(name, mid) && pose() == original, "sample registration changed current pose");
    const auto& keys = edit.Data().bones.at(0).keys;
    Check(keys.size() == 3 && Same(keys.front(), first) && Same(keys[1], mid) && Same(keys.back(), last),
          "insert ordering or adjacent keys changed");
    auto changed = mid;
    changed.translation[0] += 2;
    changed.physics = true;
    changed.interpolation = {};
    Check(edit.Set(name, changed), "overwrite");
    auto expected = mid;
    expected.translation = changed.translation;
    Check(Same(keys[1], expected) && !edit.Set(name, changed), "overwrite changed stored metadata");
    const auto modified = pose();
    Check(original != modified && edit.Undo() && pose() == original && Same(keys[1], mid), "undo pose");
    Check(edit.Undo() && keys.size() == 2 && pose() == original, "undo insertion");
    Check(edit.Redo() && edit.Redo() && pose() == modified && Same(keys[1], expected), "replay pose");
}

void History() {
    Motion seed;
    seed.bones.push_back({U"empty", {}});
    seed.morphs.push_back({U"smile", {{3, .5f}}});
    seed.ik.push_back({U"leg", {{10, false}}});
    MotionEdit edit(seed);
    Check(!edit.Dirty() && !edit.Undo() && !edit.Redo(), "new document history");
    auto key = edit.Sample(name, 10);
    Check(edit.Set(U"empty", key) && edit.Set(name, key), "two tracks");
    edit.MarkSaved();
    Check(!edit.Dirty() && edit.CanUndo() && !edit.CanRedo(), "saved");
    key.translation[1] = 2;
    Check(edit.Set(name, key) && edit.Dirty() && edit.Undo() && !edit.Dirty(), "undo to saved");
    Check(edit.Undo() && edit.Dirty() && edit.Data().bones.size() == 1, "undo track creation");
    Check(edit.Undo() && edit.Data().bones.at(0).keys.empty() && !edit.CanUndo(), "empty track lost");
    Check(edit.Redo() && edit.Redo() && !edit.Dirty() && edit.CanRedo(), "redo to saved");
    Check(!edit.Set(name, edit.Data().bones.back().keys.front()) && edit.CanRedo() && !edit.Dirty(),
          "no-op removed redo branch");
    Check(edit.Undo() && edit.Set(U"branch", key) && !edit.CanRedo() && edit.Dirty(),
          "same-depth branch incorrectly treated as saved");
    Check(edit.Undo() && edit.Dirty() && edit.Redo() && edit.Dirty(), "discarded save point revived");
    edit.MarkSaved();
    Check(edit.Set(name, key) && edit.Undo() && edit.Set(U"alternate", key) && edit.Undo() &&
          !edit.Dirty() && edit.CanRedo(), "branch at saved state");
    edit.MarkSaved();
    Check(edit.CanRedo() && edit.Redo() && edit.Dirty(), "save erased redo");
    Check(edit.Data().ik.at(0).keys.at(0).enabled == false &&
          edit.Data().morphs.at(0).keys.at(0).weight == .5f && seed.bones.at(0).keys.empty(),
          "unrelated data changed");
}

void Rejections() {
    MotionEdit edit;
    const auto valid = edit.Sample(name, frame_limits::maximum);
    Check(edit.Set(name, valid) && edit.Undo(), "maximum legal frame");
    auto bad = valid;
    ++bad.frame;
    Check(!edit.Set(name, bad), "out-of-range frame");
    bool threw = false;
    try { edit.Sample(name, bad.frame); }
    catch (const std::out_of_range&) { threw = true; }
    Check(threw, "out-of-range sample");
    bad = valid;
    bad.rotation[0] = std::numeric_limits<float>::quiet_NaN();
    Check(!edit.Set(name, bad), "NaN quaternion");
    bad.rotation = {};
    Check(!edit.Set(name, bad), "zero quaternion");
    bad = valid;
    bad.translation[2] = std::numeric_limits<float>::infinity();
    Check(!edit.Set(name, bad), "infinite translation");
    bad = valid;
    bad.interpolation[7] = 128;
    Check(!edit.Set(name, bad), "invalid curve control");
    Check(!edit.Set(U"", valid) && !edit.Set(std::u32string(U"a\0b", 3), valid) &&
          !edit.Set(std::u32string(1, 0xd800), valid), "invalid name");
    Check(edit.Data().bones.empty() && !edit.Dirty() && !edit.CanUndo() &&
          edit.Redo() && Same(edit.Sample(name, valid.frame), valid), "invalid input changed history");
    Motion malformed;
    malformed.bones.push_back({name, {valid, valid}});
    try { MotionEdit duplicate(malformed); }
    catch (const std::invalid_argument&) { return; }
    throw std::runtime_error("duplicate input keys");
}
} // namespace

int main() try {
    Sampling();
    History();
    Rejections();
    std::cout << "PASS bone sampling, registration, undo, redo, save points and invalid input\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
