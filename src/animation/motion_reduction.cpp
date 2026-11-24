#include "mikumikustudio/motion_reduction.hpp"
#include "mikumikustudio/bone_key_sampling.hpp"
#include "mikumikustudio/frame_limits.hpp"
#include <algorithm>
#include <cmath>
#include <limits>

namespace mikumikustudio::motion_reduction {
namespace {
namespace ac = animation_curve;
using Curve = bone_scale::Curve;
constexpr double kDegrees = 57.2957795130823208768;

bool Valid(const Tolerances& t) {
    return std::isfinite(t.position) && t.position > 0 && std::isfinite(t.angleDegrees) &&
        t.angleDegrees > 0 && std::isfinite(t.scale) && t.scale > 0;
}

double Length(const float* q) {
    double norm = 0;
    for (int i = 0; i < 4; ++i) norm += double(q[i]) * q[i];
    return std::sqrt(norm);
}

double Angle(const float* a, const float* b) {
    const double la = Length(a), lb = Length(b);
    if (!(la > 0 && lb > 0)) return std::numeric_limits<double>::infinity();
    double minus = 0, plus = 0;
    for (int i = 0; i < 4; ++i) {
        const double x = a[i] / la, y = b[i] / lb;
        minus += (x - y) * (x - y);
        plus += (x + y) * (x + y);
    }
    return 4 * kDegrees * std::atan2(std::sqrt(std::min(minus, plus)), std::sqrt(std::max(minus, plus)));
}

// With Bezier x controls at 1/3 and 2/3, x(t) = t. Fit the two
// unconstrained ordinates while keeping both endpoint values exact.
struct CubicFit {
    double aa = 0, ab = 0, bb = 0, ay = 0, by = 0;
    void Add(double t, double y, double from, double to) {
        const double s = 1 - t, a = 3*s*s*t, b = 3*s*t*t;
        const double residual = y - s*s*s*from - t*t*t*to;
        aa += a*a; ab += a*b; bb += b*b;
        ay += a*residual; by += b*residual;
    }
    bool Solve(double& y1, double& y2) const {
        const double det = aa*bb - ab*ab;
        if (!(det > 1e-12 * aa*bb)) return false;
        y1 = (bb*ay - ab*by)/det;
        y2 = (aa*by - ab*ay)/det;
        return std::isfinite(y1) && std::isfinite(y2);
    }
};

Curve Controls(const LegacySample& sample, int lane) {
    if (lane == 4) return sample.scaleCurve;
    Curve c{};
    for (int i = 0; i < 4; ++i) c[i] = sample.key.interpolation[lane+4*i];
    return c;
}

void StoreControls(LegacySample& sample, int lane, const Curve& c) {
    if (lane == 4) sample.scaleCurve = c;
    else for (int i = 0; i < 4; ++i) sample.key.interpolation[lane+4*i] = c[i];
}

double NativeProgress(const LegacySample& a, const LegacySample& b, const LegacySample& p, int lane) {
    if (lane < 3) {
        const double span = double(b.key.position[lane]) - a.key.position[lane];
        return span ? (double(p.key.position[lane]) - a.key.position[lane])/span : 0;
    }
    if (lane == 3) {
        const double angle = Angle(a.key.rotation, b.key.rotation);
        return angle > 1e-8 ? Angle(a.key.rotation, p.key.rotation) / angle : 0;
    }
    double dot = 0, norm = 0;
    for (int i = 0; i < 9; ++i) {
        const double span = double(b.scale.v[i]) - a.scale.v[i];
        dot += (double(p.scale.v[i]) - a.scale.v[i])*span;
        norm += span*span;
    }
    return norm ? dot/norm : 0;
}

double NativeResidual(const LegacySample& a, const LegacySample& b, const LegacySample& p,
                      int lane, float progress) {
    if (lane < 3) {
        const float delta = b.key.position[lane] - a.key.position[lane];
        const float value = float(double(progress)*delta + a.key.position[lane]);
        return std::abs(double(value) - p.key.position[lane]);
    }
    if (lane == 3) {
        float predicted[4];
        bone_key_sampling::SeekSlerp(a.key.rotation, b.key.rotation, progress, predicted);
        return Angle(predicted, p.key.rotation);
    }
    const auto predicted = bone_scale::Interpolate(a.scale, b.scale, progress);
    double worst = 0;
    for (int i = 0; i < 9; ++i)
        worst = std::max(worst, std::abs(double(predicted.v[i]) - p.scale.v[i]));
    return worst;
}

struct Worst {
    double error = 0;
    std::size_t at = 0;
    void Update(double e, std::size_t i) {
        if (e > error) { error = e; at = i; }
    }
};

// Balance subdivisions even when an isolated outlier is very close to an end.
// This bounds stack depth and avoids repeatedly scanning almost the same clip.
std::size_t Split(std::size_t left, std::size_t right, std::size_t worst) {
    const auto margin = (right-left)/4;
    if (worst <= left || worst >= right || worst < left+margin || worst > right-margin)
        return left + (right-left)/2;
    return worst;
}

Worst FitNative(const std::vector<LegacySample>& rows, std::size_t left, std::size_t right,
                int lane, double tolerance, Curve& best) {
    const auto& a = rows[left]; const auto& b = rows[right];
    const float span = float(b.key.frame - a.key.frame);
    const auto check = [&](const Curve& c) {
        Worst worst;
        for (auto i = left+1; i < right; ++i) {
            const float time = float(rows[i].key.frame-a.key.frame)/span;
            const float rate = bone_scale::CurveTime(c, time);
            worst.Update(NativeResidual(a, b, rows[i], lane, rate), i);
        }
        return worst;
    };
    best = bone_scale::LinearCurve();
    auto worst = check(best);
    if (worst.error <= tolerance) return worst;
    const auto original = Controls(b, lane);
    if (!bone_scale::Linear(original)) {
        auto candidate = check(original);
        if (candidate.error < worst.error) { worst = candidate; best = original; }
        if (worst.error <= tolerance) return worst;
    }
    CubicFit fit;
    for (auto i = left+1; i < right; ++i) {
        const double time = double(rows[i].key.frame-a.key.frame)/span;
        fit.Add(time, NativeProgress(a, b, rows[i], lane), 0, 1);
    }
    double c1, c2;
    if (fit.Solve(c1,c2)) {
        const auto byte = [](double y) { return std::uint8_t(std::lround(127*std::clamp(y, 0.0, 1.0))); };
        const Curve fitted{42, byte(c1), 85, byte(c2)};
        auto candidate = check(fitted);
        if (candidate.error < worst.error) { worst = candidate; best = fitted; }
    }
    return worst;
}

void NativeSpan(const std::vector<LegacySample>& rows, std::size_t left, std::size_t right,
                const Tolerances& tolerance, std::vector<LegacySample>& result) {
    auto end = rows[right];
    if (right-left > 1) {
        Worst worst;
        for (int lane = 0; lane < 5; ++lane) {
            const double limit = lane < 3 ? tolerance.position/std::sqrt(3.0) :
                lane == 3 ? tolerance.angleDegrees : tolerance.scale;
            Curve controls;
            const auto residual = FitNative(rows, left, right, lane, limit, controls);
            StoreControls(end, lane, controls);
            worst.Update(residual.error/limit, residual.at);
        }
        if (worst.error > 1) {
            const auto split = Split(left, right, worst.at);
            NativeSpan(rows, left, split, tolerance, result);
            NativeSpan(rows, split, right, tolerance, result);
            return;
        }
    }
    end.key.previous = end.key.next = 0;
    result.push_back(end);
}

struct Point { double x, y; };
using Cubic = std::array<Point,4>;
Point Mix(Point a, Point b, double t) {
    return {(1-t)*a.x+t*b.x, (1-t)*a.y+t*b.y};
}
Cubic LeftPart(const Cubic& c, double t, Cubic& right) {
    const auto a = Mix(c[0], c[1], t), b = Mix(c[1], c[2], t), d = Mix(c[2], c[3], t);
    const auto ab = Mix(a,b,t), bd = Mix(b,d,t), mid = Mix(ab,bd,t);
    right = {mid,bd,d,c[3]};
    return {c[0],a,ab,mid};
}
Cubic Interval(const ac::Key& a, const ac::Key& b) {
    const Point p{double(a.frame), a.value}, q{double(b.frame), b.value};
    if (b.interpolation != ac::Interpolation::Bezier)
        return {p,Mix(p,q,1.0/3),Mix(p,q,2.0/3),q};
    const double span = q.x-p.x;
    return {p,Point{p.x+a.outWeight*span,p.y+a.outWeight*span*a.outSlope},
        Point{q.x-b.inWeight*span,q.y-b.inWeight*span*b.inSlope},q};
}

// The candidate has uniform time. Compare both Beziers to the same chord.
// The convex hull of their control-point residuals bounds their separation
// at every time, including fractional-frame overshoots between input keys.
bool Within(const Cubic& source, const Cubic& candidate, double tolerance, unsigned depth = 0) {
    if (std::abs(source[0].y-candidate[0].y) > tolerance ||
        std::abs(source[3].y-candidate[3].y) > tolerance) return false;
    const auto& a = candidate[0]; const auto& b = candidate[3];
    const double span = b.x-a.x;
    if (!(span > 0)) return false;
    const double slope = (b.y-a.y)/span;
    auto bounds = [&](const Cubic& c) {
        std::array<double,2> range{std::numeric_limits<double>::infinity(),
                                 -std::numeric_limits<double>::infinity()};
        for (const auto& p : c) {
            const double d = (p.y-a.y)-(p.x-a.x)*slope;
            range[0] = std::min(range[0], d); range[1] = std::max(range[1], d);
        }
        return range;
    };
    const auto s = bounds(source), c = bounds(candidate);
    if (std::max(s[1]-c[0], c[1]-s[0]) <= tolerance) return true;
    if (depth == 12) return false;
    Cubic sr, cr;
    const auto sl = LeftPart(source, 0.5, sr);
    const auto cl = LeftPart(candidate, (sl[3].x-a.x)/span, cr);
    return Within(sl,cl,tolerance,depth+1) && Within(sr,cr,tolerance,depth+1);
}

Cubic Piece(const Cubic& c, double x0, double x1) {
    const double span = c[3].x-c[0].x;
    Cubic discarded, tail;
    if (x0 == c[0].x) tail = c;
    else LeftPart(c, (x0-c[0].x)/span, tail);
    if (x1 == c[3].x) return tail;
    return LeftPart(tail, (x1-x0)/(c[3].x-x0), discarded);
}

bool AcceptScalar(const ac::Track& track, std::size_t left, std::size_t right,
                  const Cubic& candidate, double tolerance, std::size_t& failed) {
    for (auto i = left+1; i <= right; ++i) {
        const auto& a = track.keys[i-1]; const auto& b = track.keys[i];
        if (b.interpolation == ac::Interpolation::Step && a.value != b.value) { failed = i; return false; }
        if (!Within(Interval(a,b), Piece(candidate, a.frame, b.frame), tolerance)) { failed = i; return false; }
    }
    return true;
}

void ScalarSpan(const ac::Track& track, std::size_t left, std::size_t right, double tolerance,
                bool scale, std::vector<ac::Key>& result) {
    const auto& a = track.keys[left]; const auto& b = track.keys[right];
    if (right-left <= 1) { result.push_back(b); return; }
    const Point p{double(a.frame), a.value}, q{double(b.frame), b.value};
    Cubic candidate{p,Mix(p,q,1.0/3),Mix(p,q,2.0/3),q};
    std::size_t failed = left;
    const bool linear = AcceptScalar(track, left, right, candidate, tolerance, failed);
    if (!linear) {
        CubicFit fit;
        for (auto i = left+1; i <= right; ++i) {
            const auto original = Interval(track.keys[i-1], track.keys[i]);
            Cubic other;
            const auto mid = LeftPart(original, 0.5, other)[3];
            fit.Add((mid.x-p.x)/(q.x-p.x),mid.y,p.y,q.y);
            fit.Add((original[3].x-p.x)/(q.x-p.x),original[3].y,p.y,q.y);
        }
        double c1, c2;
        bool accepted = fit.Solve(c1,c2);
        if (accepted && scale) accepted = c1 >= 0.001 && c1 <= 1000 && c2 >= 0.001 && c2 <= 1000;
        if (accepted) {
            candidate[1].y = c1; candidate[2].y = c2;
            accepted = AcceptScalar(track, left, right, candidate, tolerance, failed);
        }
        if (!accepted) {
            const auto split = Split(left, right, failed);
            ScalarSpan(track,left,split,tolerance,scale,result);
            ScalarSpan(track,split,right,tolerance,scale,result);
            return;
        }
    }
    auto& start = result.back();
    auto end = b;
    start.outWeight = end.inWeight = 1.0/3;
    start.outSlope = 3*(candidate[1].y-p.y)/(q.x-p.x);
    end.inSlope = 3*(q.y-candidate[2].y)/(q.x-p.x);
    start.tangent = end.tangent = ac::Tangent::Free;
    end.interpolation = linear ? ac::Interpolation::Linear : ac::Interpolation::Bezier;
    result.push_back(end);
}

void ReduceLane(const ac::Track& source, int first, int last, double tolerance, bool scale, ac::Track& out) {
    const auto& keys = source.keys;
    const auto begin = std::lower_bound(keys.begin(),keys.end(),first,[](const auto& k,int f){return k.frame<f;});
    const auto end = std::upper_bound(begin,keys.end(),last,[](int f,const auto& k){return f<k.frame;});
    if (end-begin < 3) return;
    std::vector<ac::Key> result(keys.begin(),begin+1);
    ScalarSpan(source,begin-keys.begin(),end-keys.begin()-1,tolerance,scale,result);
    result.insert(result.end(),end,keys.end());
    out.keys.swap(result);
}

using Quat = std::array<float,4>;
Quat Orientation(const bone_curve::Tracks& tracks, double frame) {
    Quat q{};
    bone_curve::SampleQuaternion(tracks,frame,q.data());
    return q;
}

bool RotationWithin(const bone_curve::Tracks& source, const bone_curve::Tracks& candidate,
                    double first, double last, const Quat& a, const Quat& b,
                    const Quat& p, const Quat& q, double tolerance, int depth = 0) {
    const double error = std::max(Angle(a.data(),p.data()), Angle(b.data(),q.data()));
    if (error > tolerance) return false;
    const double sa = Angle(a.data(),b.data())/kDegrees, ca = Angle(p.data(),q.data())/kDegrees;
    // Compare the two lifted arcs against their endpoint chords. For SLERP
    // the deviation from its chord is at most arc^2/8 on the unit sphere.
    // The factor below also covers the runtime's near-parallel normalized
    // lerp. A short combined arc admits one consistent quaternion sign.
    const double chord = 2*std::sin(error/(4*kDegrees));
    const double allowed = 2*std::sin(std::min(tolerance,180.0)/(4*kDegrees));
    if (sa+ca < 2.5 && chord + sa*sa + ca*ca <= allowed) return true;
    if (depth == 12) return false;
    const double middle = (first+last)/2;
    const auto sourceMid = Orientation(source,middle), candidateMid = Orientation(candidate,middle);
    return RotationWithin(source,candidate,first,middle,a,sourceMid,p,candidateMid,tolerance,depth+1) &&
           RotationWithin(source,candidate,middle,last,sourceMid,b,candidateMid,q,tolerance,depth+1);
}

struct RotationRow {
    int frame;
    std::array<double,3> angles;
    Quat orientation;
};

void RotationSpan(const bone_curve::Tracks& source, const std::vector<RotationRow>& rows,
                  std::size_t left, std::size_t right, double tolerance, std::vector<std::size_t>& kept) {
    if (right-left <= 1) { kept.push_back(right); return; }
    bone_curve::Tracks candidate;
    for (int axis = 0; axis < 3; ++axis) {
        ac::Key a, b;
        a.frame = rows[left].frame; a.value = rows[left].angles[axis];
        b.frame = rows[right].frame; b.value = rows[right].angles[axis];
        b.interpolation = ac::Interpolation::Linear;
        candidate[3+axis].keys = {a,b};
    }
    auto previous = rows[left].orientation;
    for (auto i = left+1; i <= right; ++i) {
        const auto q = Orientation(candidate,rows[i].frame);
        if (!RotationWithin(source,candidate,rows[i-1].frame,rows[i].frame,
                            rows[i-1].orientation,rows[i].orientation,previous,q,tolerance)) {
            const auto split = Split(left,right,i);
            RotationSpan(source,rows,left,split,tolerance,kept);
            RotationSpan(source,rows,split,right,tolerance,kept);
            return;
        }
        previous = q;
    }
    kept.push_back(right);
}

void ReduceRotation(const bone_curve::Tracks& source, int first, int last, double tolerance,
                    bone_curve::Tracks& out) {
    std::vector<int> times;
    for (int axis = 3; axis < 6; ++axis)
        for (const auto& k : source[axis].keys)
            if (k.frame >= first && k.frame <= last) times.push_back(k.frame);
    std::sort(times.begin(),times.end());
    times.erase(std::unique(times.begin(),times.end()),times.end());
    if (times.size() < 3) return;
    std::vector<RotationRow> rows;
    rows.reserve(times.size());
    for (int f : times) {
        RotationRow row{f, {}, Orientation(source,f)};
        for (int axis = 0; axis < 3; ++axis) row.angles[axis] = ac::Evaluate(source[axis+3],f).value;
        rows.push_back(row);
    }
    std::vector<std::size_t> kept{0};
    RotationSpan(source,rows,0,rows.size()-1,tolerance,kept);
    if (kept.size() == rows.size()) return;
    // Synchronize the retained rotations. Constant, unkeyed lanes do not need
    // extra rows. Split the two boundaries before replacing the interior so
    // the Euler values at adjacent out-of-range union frames remain exact.
    std::array<ac::Track,3> rotation;
    std::size_t before = 0, after = 0;
    for (int axis = 0; axis < 3; ++axis) {
        auto& track = rotation[axis] = source[axis+3];
        before += track.keys.size();
        if (track.keys.size() == 1) { ++after; continue; }
        std::size_t a, b;
        std::string error;
        if (ac::InsertPreservingShape(track,times.front(),a,error) == ac::InsertResult::Rejected ||
            ac::InsertPreservingShape(track,times.back(),b,error) == ac::InsertResult::Rejected) return;
        std::vector<ac::Key> keys(track.keys.begin(),track.keys.begin()+a+1);
        keys.back().outWeight = 1.0/3;
        keys.back().tangent = ac::Tangent::Free;
        for (std::size_t index = 1; index < kept.size(); ++index) {
            const auto& row = rows[kept[index]];
            auto k = index+1 == kept.size() ? track.keys[b] : ac::Key{};
            k.frame = row.frame; k.value = row.angles[axis];
            k.inWeight = 1.0/3;
            k.interpolation = ac::Interpolation::Linear; k.tangent = ac::Tangent::Free;
            keys.push_back(k);
        }
        keys.insert(keys.end(),track.keys.begin()+b+1,track.keys.end());
        track.keys.swap(keys);
        after += track.keys.size();
    }
    if (after > before) return;
    for (int axis = 0; axis < 3; ++axis) out[axis+3] = std::move(rotation[axis]);
}
}

bool ReduceLegacy(const std::vector<LegacySample>& samples, const Tolerances& tolerance,
                  std::vector<LegacySample>& output, std::string& error) {
    if (samples.empty() || !Valid(tolerance)) { error = "Invalid motion samples or error tolerance."; return false; }
    for (std::size_t i = 0; i < samples.size(); ++i) {
        const auto& s = samples[i];
        if ((i && s.key.frame <= samples[i-1].key.frame) || s.key.frame > unsigned(frame_limits::maximum) ||
            !std::all_of(s.key.position,s.key.position+3,[](float v){return std::isfinite(v);}) ||
            !(std::abs(Length(s.key.rotation)-1) < 1e-3) || !bone_scale::Valid(s.scale) ||
            std::any_of(s.key.interpolation,s.key.interpolation+16,[](auto b){return b > 127;}) ||
            std::any_of(s.scaleCurve.begin(),s.scaleCurve.end(),[](auto b){return b > 127;})) {
            error = "Invalid sampled bone pose, controls or frame order."; return false;
        }
    }
    std::vector<LegacySample> result{samples.front()};
    result.front().key.previous = result.front().key.next = 0;
    std::size_t start = 0;
    for (std::size_t i = 1; i < samples.size(); ++i) {
        if (samples[i].key.physicsDisabled != samples[i-1].key.physicsDisabled || i+1 == samples.size()) {
            NativeSpan(samples,start,i,tolerance,result); start = i;
        }
    }
    output.swap(result); error.clear(); return true;
}

bool ReduceAuthored(const bone_curve::Tracks& source, bool quaternion, int first, int last,
                    const Tolerances& tolerance, bone_curve::Tracks& output, std::string& error) {
    if (first < 0 || last < first || last > frame_limits::maximum || !Valid(tolerance)) {
        error = "Invalid motion reduction range or error tolerance."; return false;
    }
    if (!bone_curve::ValidateFreeTracks(source,error)) return false;
    auto result = source;
    for (int lane = 0; lane < 9; ++lane) {
        if (quaternion && lane >= 3 && lane < 6) continue;
        const double limit = lane < 3 ? tolerance.position/std::sqrt(3.0) :
            lane < 6 ? tolerance.angleDegrees/3 : tolerance.scale;
        ReduceLane(source[lane],first,last,limit,lane >= 6,result[lane]);
    }
    if (quaternion) ReduceRotation(source,first,last,tolerance.angleDegrees,result);
    if (!bone_curve::ValidateFreeTracks(result,error)) return false;
    output.swap(result); error.clear(); return true;
}
}
