#define NOMINMAX
#include "bake_fbx.hpp"
#include "mikumikustudio/bone_scene_evaluation.hpp"
#include "mikumikustudio/bone_transform_context.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/text_encoding.hpp"
#include "../media/staged_output_publication.hpp"
#include "ufbx.h"
#include "../../third_party/bullet3/src/LinearMath/btImplicitQRSVD.h"
#include <algorithm>
#include <atomic>
#include <cmath>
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
ufbx_vec3 Rotation(const btMatrix3x3 &matrix) {
    btQuaternion q;
    matrix.getRotation(q);
    q.normalize();
    return ufbx_quat_to_euler({q.x(), q.y(), q.z(), q.w()}, UFBX_ROTATION_ORDER_XYZ);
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
               {trs.translation, ufbx_quat_to_euler(trs.rotation, UFBX_ROTATION_ORDER_XYZ), trs.scale});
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
    Append(helper, {local.cols[3], Rotation(u), {s.x(), s.y(), s.z()}});
    Append(joint, {{0, 0, 0}, Rotation(v.transpose()), {1, 1, 1}});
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
template <class F> void Array(std::ostream &out, const char *name, size_t count, F value) {
    out << name << ": *" << count << " {\n a: ";
    for (size_t i = 0; i < count; ++i) {
        if (i)
            out << ',';
        out << value(i);
    }
    out << "\n}\n";
}
void Write(std::ostream &o, const std::vector<Track> &tracks) {
    const size_t count = tracks.front().keys.size();
    const auto stop = (count - 1) * ticks;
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
        const auto &t = tracks[i];
        o << "Model: " << Id(i, 0) << ",\"Model::" << t.name << "\",\"" << (t.helper ? "Null" : "LimbNode")
          << "\" {\n Version: 232\n Properties70: {\n"
             " P: \"InheritType\",\"enum\",\"\",\"\",1\n";
        for (int g = 0; g < 3; ++g) {
            auto v = Value(t.keys.front(), g);
            o << " P: \"" << properties[g] << "\",\"" << properties[g] << "\",\"\",\"A\"," << v.x << ','
              << v.y << ',' << v.z << "\n";
        }
        o << " }\n}\n";
        if (!t.helper)
            o << "NodeAttribute: " << Id(i, 1) << ",\"NodeAttribute::" << t.name
              << "\",\"LimbNode\" {\n TypeFlags: \"Skeleton\"\n}\n";
        for (int g = 0; g < 3; ++g) {
            o << "AnimationCurveNode: " << Id(i, 2 + g) << ",\"AnimCurveNode::" << channels[g]
              << "\",\"\" {\n Properties70: {\n";
            for (int a = 0; a < 3; ++a)
                o << " P: \"d|" << "XYZ"[a] << "\",\"Number\",\"\",\"A\"," << Value(t.keys[0], g).v[a]
                  << "\n";
            o << " }\n}\n";
            for (int a = 0; a < 3; ++a) {
                o << "AnimationCurve: " << Id(i, 5 + g * 3 + a)
                  << ",\"AnimCurve::\",\"\" {\n Default: " << Value(t.keys[0], g).v[a] << "\n KeyVer: 4008\n";
                Array(o, "KeyTime", count, [](size_t k) { return int64_t(k) * ticks; });
                Array(o, "KeyValueFloat", count, [&](size_t k) { return Value(t.keys[k], g).v[a]; });
                o << "KeyAttrFlags: *1 { a: 4 }\nKeyAttrDataFloat: *4 { a: 0,0,0,0 }\nKeyAttrRefCount: *1 { "
                     "a: "
                  << count << " }\n}\n";
            }
        }
    }
    o << "}\nConnections: {\n C: \"OO\",2,1\n";
    for (size_t i = 0; i < tracks.size(); ++i) {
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
} // namespace
void ExportFbx(MMDApp &app, const Request &req, Result &result, const std::function<void(int)> &tick) {
    auto *raw = app.SelectedModel();
    const auto &model = *mdl::Mdl(raw);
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
    const uint64_t samples = uint64_t(req.last - req.first + 1) * tracks.size();
    if (samples > (512ull << 20) / sizeof(Pose))
        throw std::runtime_error("FBX animation exceeds sampling memory limit");
    for (auto &track : tracks)
        track.keys.reserve(req.last - req.first + 1);
    std::vector<ufbx_matrix> worlds(model.boneCount);
    for (int f = req.first; f <= req.last; ++f) {
        tick(f);
        auto frame = scene->Evaluate(double(f), *math);
        auto child = frame->ModelFrame(modelIndex);
        for (int bone : bones) {
            BoneEvaluationPose pose;
            if (!child || !child->BoneAt(bone, pose))
                throw std::runtime_error("bone evaluation failed");
            auto &world = worlds[bone];
            for (int c = 0; c < 3; ++c)
                for (int r = 0; r < 3; ++r)
                    world.cols[c].v[r] = pose.scaled[c * 4 + r];
            for (int r = 0; r < 3; ++r)
                world.cols[3].v[r] = pose.jointPosition[r];
            auto local = world;
            int parent = model.boneTable[bone].parent;
            if (parent >= 0)
                local = Relative(worlds[parent], world);
            const int joint = indices[bone];
            Split(local, tracks[joint - 1], tracks[joint]);
        }
    }
    tick(req.last);
    Stage stage(req.destination->path);
    stage.out.exceptions(std::ios::badbit | std::ios::failbit);
    stage.out.open(stage.path, std::ios::binary);
    stage.out.imbue(std::locale::classic());
    stage.out << std::setprecision(12);
    Write(stage.out, tracks);
    stage.out.close();
    std::wstring retained;
    if (FAILED(staged_output::Publish(stage.path.wstring(), req.destination->path, req.destination->existing,
                                      stage.path.wstring() + L".previous", retained)))
        throw std::runtime_error("FBX destination changed or could not be published");
    stage.path.clear();
    result.before = result.after = samples / 2;
}
} // namespace mikumikustudio::model_motion_bake
