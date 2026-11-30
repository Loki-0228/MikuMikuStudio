#define NOMINMAX
#include "bake_fbx.hpp"
#include "bake_fbx_source.hpp"
#include "mikumikustudio/bone_scene_evaluation.hpp"
#include "mikumikustudio/bone_transform_context.hpp"
#include "mikumikustudio/frame_limits.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/text_encoding.hpp"
#include "../media/staged_output_publication.hpp"
#include "ufbx.h"
#include "../../third_party/bullet3/src/LinearMath/btImplicitQRSVD.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <locale>
#include <memory>
#include <stdexcept>

namespace mikumikustudio::model_motion_bake {
namespace {
constexpr int64_t ticks = 46186158000LL / 30;
struct Pose {
    ufbx_vec3 position, rotation, scale;
};
struct Track {
    std::string name;
    int parent;
    bool helper;
    std::vector<Pose> keys;
    std::array<animation_curve::Track, 9> curves;
    ufbx_rotation_order order = UFBX_ROTATION_ORDER_XYZ;
};
std::string Name(const mdl::BoneRecord &bone, int index) {
    const auto name = text_encoding::BoneName(bone, false);
    if (name.empty()) return "Bone_" + std::to_string(index);
    std::string utf;
    if (!text_encoding::EncodeExact(name.c_str(), CP_UTF8, utf))
        throw std::runtime_error("invalid bone name");
    std::string result;
    for (size_t i = 0; i < utf.size(); ++i) {
        if (utf[i] == '"')
            result += "&quot;";
        else if (utf[i] == '\r')
            result += "&cr;";
        else if (utf[i] == '\n')
            result += "&lf;";
        else if (static_cast<unsigned char>(utf[i]) < 32)
            throw std::runtime_error("unsupported control character in bone name");
        else
            result += utf[i];
    }
    return result;
}
ufbx_vec3 Rotation(const btMatrix3x3 &matrix, ufbx_rotation_order order) {
    btQuaternion q;
    matrix.getRotation(q);
    q.normalize();
    return ufbx_quat_to_euler({q.x(), q.y(), q.z(), q.w()}, order);
}
void Append(Track &track, Pose pose) {
    if (!track.keys.empty())
        for (int i = 0; i < 3; ++i) {
            const double previous = track.keys.back().rotation.v[i];
            pose.rotation.v[i] = previous + std::remainder(pose.rotation.v[i] - previous, 360.);
        }
    track.keys.push_back(pose);
}
// A single FBX TRS cannot express shear. Factor the evaluated local affine
// into T U S and V-transpose on two nodes, each using normal scale inheritance.
bool SameAffine(const ufbx_matrix &a, const ufbx_matrix &b) {
    for (int i = 0; i < 12; ++i)
        if (!std::isfinite(a.v[i]) || std::abs(a.v[i] - b.v[i]) > 1e-6 * (1 + std::abs(b.v[i])))
            return false;
    return true;
}
btMatrix3x3 Basis(const ufbx_matrix &m) {
    return btMatrix3x3(m.m00, m.m01, m.m02, m.m10, m.m11, m.m12, m.m20, m.m21, m.m22);
}
ufbx_matrix Relative(const ufbx_matrix &parent, const ufbx_matrix &world) {
    if (std::abs(ufbx_matrix_determinant(&parent)) > 1e-15) {
        auto inverse = ufbx_matrix_invert(&parent);
        return ufbx_matrix_mul(&inverse, &world);
    }
    // A zero scale removes dimensions. Recover a local pose in the remaining
    // subspace and verify the entire affine product, including translation.
    btMatrix3x3 u, v;
    btVector3 sigma;
    singularValueDecomposition(Basis(parent), u, sigma, v);
    const auto maxScale = std::max({std::abs(sigma[0]), std::abs(sigma[1]), std::abs(sigma[2])});
    for (int i = 0; i < 3; ++i)
        sigma[i] = std::abs(sigma[i]) > 1e-7 * maxScale ? 1 / sigma[i] : 0;
    const btMatrix3x3 linear = v.scaled(sigma) * u.transpose();
    ufbx_matrix inverse{};
    for (int c = 0; c < 3; ++c)
        for (int r = 0; r < 3; ++r)
            inverse.cols[c].v[r] = linear[r][c];
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c)
            inverse.cols[3].v[r] -= linear[r][c] * parent.cols[3].v[c];
    auto local = ufbx_matrix_mul(&inverse, &world);
    if (!SameAffine(ufbx_matrix_mul(&parent, &local), world))
        throw std::runtime_error("bone transform is outside its singular parent's range");
    return local;
}
void Split(const ufbx_matrix &local, Track &helper, Track &joint) {
    // When the evaluated local matrix is already TRS, use that native
    // representation. Sorting SVD axes on ordinary scales that cross can
    // otherwise introduce unnecessary helper rotations between sampled keys.
    const auto trs = ufbx_matrix_to_transform(&local);
    if (SameAffine(ufbx_transform_to_matrix(&trs), local)) {
        Append(helper, {{0, 0, 0}, {0, 0, 0}, {1, 1, 1}});
        Append(joint,
               {trs.translation, ufbx_quat_to_euler(trs.rotation, joint.order), trs.scale});
        return;
    }
    const btMatrix3x3 m = Basis(local);
    btMatrix3x3 u, v;
    btVector3 s;
    singularValueDecomposition(m, u, s, v);
    const btMatrix3x3 reconstructed = u.scaled(s) * v.transpose();
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) {
            const double error = std::abs(reconstructed[i][j] - m[i][j]);
            if (!std::isfinite(error) || error > 0.0003 * (1 + std::abs(m[i][j])))
                throw std::runtime_error("cannot encode the bone scale matrix accurately");
        }
    Append(helper, {local.cols[3], Rotation(u, helper.order), {s.x(), s.y(), s.z()}});
    Append(joint, {{0, 0, 0}, Rotation(v.transpose(), joint.order), {1, 1, 1}});
}
struct Stage {
    std::filesystem::path path;
    std::ofstream out;
    explicit Stage(const std::wstring &dest) {
        static std::atomic<unsigned> seq{};
        for (;;) {
            path = dest + L".bake-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(seq++) +
                   L".tmp";
            HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                      FILE_ATTRIBUTE_NORMAL, nullptr);
            if (file != INVALID_HANDLE_VALUE) {
                CloseHandle(file);
                break;
            }
            if (GetLastError() != ERROR_FILE_EXISTS)
                throw std::runtime_error("cannot create FBX staging file");
        }
    }
    ~Stage() {
        out.exceptions(std::ios::goodbit);
        if (out.is_open())
            out.close();
        if (!path.empty())
            DeleteFileW(path.c_str());
    }
};
int Id(size_t track, int field) { return int(100 + track * 32 + field); }
const char *const properties[] = {"Lcl Translation", "Lcl Rotation", "Lcl Scaling"};
const char *const channels[] = {"T", "R", "S"};
ufbx_vec3 Value(const Pose &key, int group) {
    return group == 0 ? key.position : group == 1 ? key.rotation : key.scale;
}
template <class F> void Array(std::ostream &out, const char *name, size_t count, F value,
                             const std::function<void()> &poll) {
    out << name << ": *" << count << " {\n a: ";
    for (size_t i = 0; i < count; ++i) {
        if (i % 1024 == 0) poll();
        if (i)
            out << ',';
        out << value(i);
    }
    out << "\n}\n";
}
struct CurvePoint { double x, y; };
using Cubic = std::array<CurvePoint, 4>;

double BezierParameter(const Cubic &p, double x) {
    if (x <= 0. || x >= 1.) return x;
    double lo = 0., hi = 1.;
    for (int i = 0; i < 64; ++i) {
        const double t = (lo + hi) * .5, u = 1. - t;
        const double at = 3. * u * t * (u * p[1].x + t * p[2].x) + t * t * t;
        if (at == x) return t;
        if (at < x) lo = t;
        else hi = t;
    }
    return (lo + hi) * .5;
}

// De Casteljau with three parameters (the cubic blossom). On [a,b] the
// controls are B(a,a,a), B(a,a,b), B(a,b,b), B(b,b,b).
CurvePoint Blossom(Cubic p, double a, double b, double c) {
    size_t count = p.size();
    for (const double t : {a, b, c}) {
        --count;
        for (size_t i = 0; i < count; ++i)
            p[i] = {(1. - t) * p[i].x + t * p[i + 1].x, (1. - t) * p[i].y + t * p[i + 1].y};
    }
    return p.front();
}

bool ClipBezier(animation_curve::Key &left, animation_curve::Key &right, int first, int last) {
    const double span = double(right.frame) - left.frame;
    const Cubic controls{{{0., left.value}, {left.outWeight, left.value + left.outSlope * left.outWeight * span},
        {1. - right.inWeight, right.value - right.inSlope * right.inWeight * span}, {1., right.value}}};
    const double a = BezierParameter(controls, (first - left.frame) / span);
    const double b = BezierParameter(controls, (last - left.frame) / span);
    const auto start = Blossom(controls, a, a, a), out = Blossom(controls, a, a, b);
    const auto in = Blossom(controls, a, b, b), end = Blossom(controls, b, b, b);
    const auto handle = [&](double dx, double dy, double &weight, double &slope) {
        weight = dx * span / (last - first);
        // A restricted crossed handle can exceed the new span. FBX stores
        // up to 6.5535 spans per side in its unsigned 16-bit decimal weight.
        if (!(weight >= 0. && weight <= 6.5535) || (weight < .00005 && dy != 0.)) return false;
        slope = dx > 0. ? dy / (dx * span) : 0.;
        return std::isfinite(slope);
    };
    if (!handle(out.x - start.x, out.y - start.y, left.outWeight, left.outSlope) ||
        !handle(end.x - in.x, end.y - in.y, right.inWeight, right.inSlope)) return false;
    left.value = start.y;
    right.value = end.y;
    return std::isfinite(left.value) && std::isfinite(right.value);
}

bool ClipCurve(animation_curve::Track &curve, int first, int last) {
    namespace ac = animation_curve;
    // The MMS editor additionally requires facing handles not to cross.
    // Source VMD curves can use the full time-control square in FBX.
    int previous = -1;
    for (const auto &key : curve.keys) {
        if (key.frame <= previous || key.frame > frame_limits::maximum || !std::isfinite(key.value) ||
            !std::isfinite(key.inSlope) || !std::isfinite(key.outSlope) ||
            !(key.inWeight >= 0. && key.inWeight <= 1.) || !(key.outWeight >= 0. && key.outWeight <= 1.) ||
            (key.interpolation != ac::Interpolation::Step && key.interpolation != ac::Interpolation::Linear &&
             key.interpolation != ac::Interpolation::Bezier))
            throw std::invalid_argument("invalid FBX source curve");
        previous = key.frame;
    }
    if (curve.keys.empty()) return false;
    if (first == last || curve.keys.back().frame <= first || curve.keys.front().frame >= last) {
        ac::Key hold;
        hold.value = ac::Evaluate(curve, first).value;
        hold.frame = first;
        curve.keys.assign(1, hold);
        return true;
    }
    const auto begin = std::upper_bound(curve.keys.begin(), curve.keys.end(), first,
        [](int frame, const ac::Key &key) { return frame < key.frame; });
    const auto end = std::lower_bound(curve.keys.begin(), curve.keys.end(), last,
        [](const ac::Key &key, int frame) { return key.frame < frame; });
    auto lo = begin == curve.keys.begin() ? begin : begin - 1;
    auto hi = end == curve.keys.end() ? end - 1 : end;
    if (lo != curve.keys.begin() || hi + 1 != curve.keys.end()) {
        std::vector<ac::Key> clipped(lo, hi + 1);
        curve.keys.swap(clipped);
    }
    // FBX constant extrapolation already handles a clip extending past the
    // outer keys. Only the first and last retained intervals can need surgery.
    for (size_t i = 1; i < curve.keys.size(); ++i) {
        auto &left = curve.keys[i - 1], &right = curve.keys[i];
        const int start = std::max(first, left.frame), finish = std::min(last, right.frame);
        if (start == left.frame && finish == right.frame) continue;
        if (!curve.discrete && right.interpolation == ac::Interpolation::Bezier) {
            if (!ClipBezier(left, right, start, finish)) return false;
        } else {
            const double from = left.value, to = right.value, span = double(right.frame) - left.frame;
            const auto sample = [&](int frame) {
                if (frame == right.frame) return to;
                if (curve.discrete || right.interpolation == ac::Interpolation::Step) return from;
                return from + (to - from) * ((frame - left.frame) / span);
            };
            left.value = sample(start);
            right.value = sample(finish);
        }
        left.frame = start;
        right.frame = finish;
    }
    return true;
}
void WriteSourceCurve(std::ostream &o, const animation_curve::Track &curve, int first,
                      const std::function<void()> &poll) {
    using animation_curve::Interpolation;
    const auto &keys = curve.keys;
    const size_t count = keys.size();
    const auto segment = [&](size_t k) {
        if (k + 1 == count) return Interpolation::Linear;
        return curve.discrete ? Interpolation::Step : keys[k + 1].interpolation;
    };
    Array(o, "KeyTime", count, [&](size_t k) { return (int64_t(keys[k].frame) - first) * ticks; }, poll);
    Array(o, "KeyValueFloat", count, [&](size_t k) {
        const auto value = static_cast<float>(keys[k].value);
        if (!std::isfinite(value)) throw std::runtime_error("FBX key value exceeds float range");
        return value;
    }, poll);
    Array(o, "KeyAttrFlags", count, [&](size_t k) {
        switch (segment(k)) {
        case Interpolation::Step: return 0x2;
        case Interpolation::Linear: return 0x4;
        // Cubic, user, broken tangents and both normalized tangent weights.
        default: return 0x03000c08;
        }
    }, poll);
    // FBX 7.4 ASCII stores the bit patterns as signed integers. Each row
    // carries this key's right tangent and the following key's left tangent.
    Array(o, "KeyAttrDataFloat", count * 4, [&](size_t index) -> int32_t {
        const size_t k = index / 4, field = index % 4;
        if (segment(k) != Interpolation::Bezier || field == 3) return 0;
        if (field == 2) {
            const uint32_t right = static_cast<uint32_t>(std::lround(keys[k].outWeight * 10000));
            const uint32_t left = static_cast<uint32_t>(std::lround(keys[k + 1].inWeight * 10000));
            return static_cast<int32_t>(right | (left << 16));
        }
        const float slope = static_cast<float>(30.0 * (field == 0 ? keys[k].outSlope : keys[k + 1].inSlope));
        if (!std::isfinite(slope)) throw std::runtime_error("FBX tangent exceeds float range");
        int32_t bits;
        std::memcpy(&bits, &slope, sizeof(bits));
        return bits;
    }, poll);
    Array(o, "KeyAttrRefCount", count, [](size_t) { return 1; }, poll);
}
void Write(std::ostream &o, const std::vector<Track> &tracks, int first, int last,
           const std::function<void()> &poll) {
    const auto stop = (int64_t(last) - first) * ticks;
    o << "; FBX 7.4.0 project file\nFBXHeaderExtension: {\n FBXHeaderVersion: 1003\n FBXVersion: 7400\n}\n"
         "GlobalSettings: {\n Version: 1000\n Properties70: {\n"
         " P: \"UpAxis\",\"int\",\"Integer\",\"\",1\n P: \"UpAxisSign\",\"int\",\"Integer\",\"\",1\n"
         " P: \"FrontAxis\",\"int\",\"Integer\",\"\",2\n P: \"FrontAxisSign\",\"int\",\"Integer\",\"\",1\n"
         " P: \"CoordAxis\",\"int\",\"Integer\",\"\",0\n P: \"CoordAxisSign\",\"int\",\"Integer\",\"\",1\n"
         " P: \"TimeMode\",\"enum\",\"\",\"\",6\n }\n}\nObjects: {\n";
    o << "AnimationStack: 1,\"AnimStack::Bake\",\"\" {\n Properties70: {\n P: "
         "\"LocalStart\",\"KTime\",\"Time\",\"\",0\n"
         " P: \"LocalStop\",\"KTime\",\"Time\",\"\","
      << stop << "\n }\n}\nAnimationLayer: 2,\"AnimLayer::Base\",\"\" {}\n";
    for (size_t i = 0; i < tracks.size(); ++i) {
        poll();
        const auto &t = tracks[i];
        const auto initial = [&](int g, int a) {
            const auto &keys = t.curves[g * 3 + a].keys;
            return keys.empty() ? Value(t.keys.front(), g).v[a] : keys.front().value;
        };
        o << "Model: " << Id(i, 0) << ",\"Model::" << t.name << "\",\"" << (t.helper ? "Null" : "LimbNode")
          << "\" {\n Version: 232\n Properties70: {\n"
             " P: \"InheritType\",\"enum\",\"\",\"\",1\n";
        if (t.order != UFBX_ROTATION_ORDER_XYZ)
            o << " P: \"RotationOrder\",\"enum\",\"\",\"\"," << int(t.order) << "\n";
        for (int g = 0; g < 3; ++g) {
            o << " P: \"" << properties[g] << "\",\"" << properties[g] << "\",\"\",\"A\"," << initial(g, 0) << ','
              << initial(g, 1) << ',' << initial(g, 2) << "\n";
        }
        o << " }\n}\n";
        if (!t.helper)
            o << "NodeAttribute: " << Id(i, 1) << ",\"NodeAttribute::" << t.name
              << "\",\"LimbNode\" {\n TypeFlags: \"Skeleton\"\n}\n";
        for (int g = 0; g < 3; ++g) {
            o << "AnimationCurveNode: " << Id(i, 2 + g) << ",\"AnimCurveNode::" << channels[g]
              << "\",\"\" {\n Properties70: {\n";
            for (int a = 0; a < 3; ++a)
                o << " P: \"d|" << "XYZ"[a] << "\",\"Number\",\"\",\"A\"," << initial(g, a)
                  << "\n";
            o << " }\n}\n";
            for (int a = 0; a < 3; ++a) {
                o << "AnimationCurve: " << Id(i, 5 + g * 3 + a)
                  << ",\"AnimCurve::\",\"\" {\n Default: " << initial(g, a) << "\n KeyVer: 4008\n";
                const auto &curve = t.curves[g * 3 + a];
                if (!curve.keys.empty()) {
                    WriteSourceCurve(o, curve, first, poll);
                    o << "}\n";
                    continue;
                }
                const size_t count = t.keys.size();
                Array(o, "KeyTime", count, [](size_t k) { return int64_t(k) * ticks; }, poll);
                Array(o, "KeyValueFloat", count, [&](size_t k) { return Value(t.keys[k], g).v[a]; }, poll);
                o << "KeyAttrFlags: *1 { a: 4 }\nKeyAttrDataFloat: *4 { a: 0,0,0,0 }\nKeyAttrRefCount: *1 { "
                     "a: "
                  << count << " }\n}\n";
            }
        }
    }
    o << "}\nConnections: {\n C: \"OO\",2,1\n";
    for (size_t i = 0; i < tracks.size(); ++i) {
        poll();
        const auto &t = tracks[i];
        o << " C: \"OO\"," << Id(i, 0) << ',' << (t.parent < 0 ? 0 : Id(t.parent, 0)) << "\n";
        if (!t.helper)
            o << " C: \"OO\"," << Id(i, 1) << ',' << Id(i, 0) << "\n";
        for (int g = 0; g < 3; ++g) {
            o << " C: \"OO\"," << Id(i, 2 + g) << ",2\n C: \"OP\"," << Id(i, 2 + g) << ',' << Id(i, 0)
              << ",\"" << properties[g] << "\"\n";
            for (int a = 0; a < 3; ++a)
                o << " C: \"OP\"," << Id(i, 5 + g * 3 + a) << ',' << Id(i, 2 + g) << ",\"d|" << "XYZ"[a]
                  << "\"\n";
        }
    }
    o << "}\nTakes: {\n Current: \"Bake\"\n Take: \"Bake\" {\n LocalTime: 0," << stop
      << "\n ReferenceTime: 0," << stop << "\n }\n}\n";
}
ufbx_matrix World(const BoneEvaluationFrame &frame, int bone) {
    BoneEvaluationPose pose;
    if (!frame.BoneAt(bone, pose)) throw std::runtime_error("bone evaluation failed");
    ufbx_matrix world{};
    for (int c = 0; c < 3; ++c)
        for (int r = 0; r < 3; ++r)
            world.cols[c].v[r] = pose.scaled[c * 4 + r];
    for (int r = 0; r < 3; ++r) world.cols[3].v[r] = pose.jointPosition[r];
    return world;
}
void SampleBones(MMDApp &app, const Request &req, const std::function<void(int)> &tick,
                 const std::vector<int> &bones, const std::vector<int> &indices, std::vector<Track> &tracks) {
    auto *raw = app.SelectedModel();
    const auto &model = *mdl::Mdl(raw);
    const uint64_t count = uint64_t(int64_t(req.last) - req.first + 1);
    if (count > (512ull << 20) / (sizeof(Pose) * 2) / bones.size())
        throw std::runtime_error("FBX animation exceeds sampling memory limit");
    for (int bone : bones) {
        const int joint = indices[bone];
        tracks[joint - 1].keys.reserve(size_t(count));
        tracks[joint].keys.reserve(size_t(count));
    }
    std::vector<BoneSceneModelInput> inputs;
    unsigned modelIndex = 0;
    for (unsigned i = 0; i < kModelSlotCount; ++i)
        if (auto *m = app.ModelSlot(i)) {
            if (m == raw)
                modelIndex = unsigned(inputs.size());
            inputs.push_back({i, {i + 1u, 0, 1}, m, &app});
        }
    auto scene = BoneSceneSource::Capture(inputs.data(), unsigned(inputs.size()));
    auto math = BoneTransformContext::Create();
    if (!scene || !math)
        throw std::runtime_error("cannot capture FBX skeleton");
    for (int f = req.first; f <= req.last; ++f) {
        tick(f);
        const auto frame = scene->Evaluate(double(f), *math);
        const auto *child = frame ? frame->ModelFrame(modelIndex) : nullptr;
        if (!child) throw std::runtime_error("bone evaluation failed");
        for (int bone : bones) {
            auto local = World(*child, bone);
            const int parent = model.boneTable[bone].parent;
            if (parent >= 0) local = Relative(World(*child, parent), local);
            const int joint = indices[bone];
            Split(local, tracks[joint - 1], tracks[joint]);
        }
    }
    if (req.mode == Mode::FbxSourceCurves) {
        for (int bone : bones) {
            auto &keys = tracks[indices[bone] - 1].keys;
            const auto samePose = [&](const Pose &pose) {
                for (int g = 0; g < 3; ++g)
                    for (int axis = 0; axis < 3; ++axis)
                        if (Value(pose, g).v[axis] != Value(keys.front(), g).v[axis]) return false;
                return true;
            };
            if (std::all_of(keys.begin() + 1, keys.end(), samePose)) keys.resize(1);
        }
    }
}
} // namespace
void ExportFbx(MMDApp &app, const Request &req, Result &result, const std::function<void(int)> &tick) {
    auto *raw = app.SelectedModel();
    const auto &model = *mdl::Mdl(raw);
    if (!model.boneTable || !model.boneKeys)
        throw std::runtime_error("cannot read FBX skeleton");
    std::vector<int> indices(model.boneCount, -1), bones;
    std::vector<Track> tracks;
    for (int selected : req.bones) {
        std::vector<int> path;
        for (int i = selected; i >= 0; i = model.boneTable[i].parent) {
            if (unsigned(i) >= model.boneCount || path.size() >= model.boneCount)
                throw std::runtime_error("invalid bone hierarchy");
            if (indices[i] >= 0)
                break;
            path.push_back(i);
        }
        for (auto it = path.rbegin(); it != path.rend(); ++it) {
            const int bone = *it, parent = model.boneTable[bone].parent, joint = int(tracks.size()) + 1;
            tracks.push_back(
                {"MMS_scale_basis_" + std::to_string(bone), parent < 0 ? -1 : indices[parent], true});
            tracks.push_back({Name(model.boneTable[bone], bone), joint - 1, false});
            indices[bone] = joint;
            bones.push_back(bone);
        }
    }
    std::vector<int> sampled;
    const bool sourceMode = req.mode == Mode::FbxSourceCurves;
    const size_t frames = size_t(int64_t(req.last) - req.first + 1);
    if (sourceMode) {
        const auto morphInfluences = ReadFbxMorphInfluences(raw, req.first, req.last);
        for (int bone : bones) {
            tick(req.first);
            auto source = ReadFbxSourceCurves(raw, bone, req.first, req.last, morphInfluences[bone]);
            const int joint = indices[bone];
            auto &track = tracks[joint];
            track.order = source.rotationZXY ? UFBX_ROTATION_ORDER_ZXY : UFBX_ROTATION_ORDER_XYZ;
            track.curves = std::move(source.channels);
            size_t missing = 0;
            for (auto &curve : track.curves) {
                result.before += curve.keys.size();
                if (curve.keys.empty() || !ClipCurve(curve, req.first, req.last)) {
                    curve.keys.clear();
                    ++missing;
                    continue;
                }
                result.after += curve.keys.size();
            }
            if (missing) {
                sampled.push_back(bone);
                result.fbxBakedChannels += missing;
                result.after += missing * frames;
            } else {
                tracks[joint - 1].keys.push_back({{0, 0, 0}, {0, 0, 0}, {1, 1, 1}});
            }
        }
    } else {
        sampled = bones;
        result.before = result.after = frames * bones.size();
    }
    if (!sampled.empty()) SampleBones(app, req, tick, sampled, indices, tracks);
    tick(req.last);
    Stage stage(req.destination->path);
    stage.out.exceptions(std::ios::badbit | std::ios::failbit);
    stage.out.open(stage.path, std::ios::binary);
    stage.out.imbue(std::locale::classic());
    stage.out << std::setprecision(12);
    Write(stage.out, tracks, req.first, req.last, [&] { tick(req.last); });
    stage.out.close();
    tick(req.last);
    if (FAILED(staged_output::Publish(stage.path.wstring(), req.destination->path, req.destination->existing,
                                      stage.path.wstring() + L".previous", result.retainedOutput)))
        throw std::runtime_error("FBX destination changed or could not be published");
    stage.path.clear();
}
} // namespace mikumikustudio::model_motion_bake
