#define NOMINMAX
#include "mikumikustudio/motion_reduction.hpp"
#include "mikumikustudio/bone_key_sampling.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

using namespace mikumikustudio;
namespace mr = motion_reduction;
namespace ac = animation_curve;
namespace {
void Check(bool ok, const char* message) {
    if (!ok) { std::fprintf(stderr,"FAIL: %s\n",message); std::exit(1); }
}
ac::Key Key(int frame, double value) {
    ac::Key k;
    k.frame = frame; k.value = value;
    k.interpolation = ac::Interpolation::Linear; k.tangent = ac::Tangent::Free;
    return k;
}
bone_curve::Tracks Base() {
    bone_curve::Tracks tracks;
    for (int i=0; i<9; ++i) tracks[i].keys.push_back(Key(0,i>=6?1:0));
    return tracks;
}
double ErrorAngle(const float* a, const float* b) {
    double aa=0, bb=0, dot=0;
    for (int i=0; i<4; ++i) { aa+=double(a[i])*a[i]; bb+=double(b[i])*b[i]; dot+=double(a[i])*b[i]; }
    return 114.591559026 * std::acos(std::clamp(std::abs(dot)/std::sqrt(aa*bb),0.0,1.0));
}
void Legacy() {
    std::vector<mr::LegacySample> source;
    constexpr double pi=3.141592653589793;
    const bone_scale::Curve ease{42,0,85,127};
    for (int f=0; f<=80; ++f) {
        const auto t=bone_scale::CurveTime(ease,f/80.0f);
        mr::LegacySample row;
        row.key.frame=unsigned(f); row.key.allocated=1;
        row.key.position[0]=8*t; row.key.position[1]=f*0.25f;
        row.key.rotation[1]=float(std::sin(pi*0.3*t)); row.key.rotation[3]=float(std::cos(pi*0.3*t));
        if (f%2) for (float& component:row.key.rotation) component=-component;
        row.scale.v[4]=1+0.2f*t;
        source.push_back(row);
    }
    const mr::Tolerances t{0.04,0.5,0.003};
    std::vector<mr::LegacySample> reduced;
    std::string error;
    Check(mr::ReduceLegacy(source,t,reduced,error),error.c_str());
    Check(reduced.size()==2,"ease reconstructed by two legacy VMD keys");
    Check(!bone_scale::Linear({reduced[1].key.interpolation[0],reduced[1].key.interpolation[4],
         reduced[1].key.interpolation[8],reduced[1].key.interpolation[12]}),"position uses quantized speed handles");
    for (int f=1; f<80; ++f) {
        const float time=f/80.0f;
        const auto& a=reduced[0]; const auto& b=reduced[1];
        const float x=bone_key_sampling::Ease(b.key,0,time)*b.key.position[0];
        Check(std::abs(x-source[f].key.position[0]) <= t.position,"native byte position verification");
        float q[4]; bone_key_sampling::SeekSlerp(a.key.rotation,b.key.rotation,
                                                  bone_key_sampling::Ease(b.key,3,time),q);
        Check(ErrorAngle(q,source[f].key.rotation)<=t.angleDegrees,"native q/-q orientation verification");
        const auto scale=bone_scale::Interpolate(a.scale,b.scale,bone_scale::CurveTime(b.scaleCurve,time));
        Check(std::abs(scale.v[4]-source[f].scale.v[4])<=t.scale,"native scale verification");
    }
    source[18].key.physicsDisabled=1;
    Check(mr::ReduceLegacy(source,t,reduced,error),error.c_str());
    for (unsigned transition:{18u,19u})
        Check(std::any_of(reduced.begin(),reduced.end(),[&](const auto& r){return r.key.frame==transition;}),
              "single-frame physics event survives reduction");
    const auto oldSize=reduced.size();
    source.back().key.frame=1;
    Check(!mr::ReduceLegacy(source,t,reduced,error)&&reduced.size()==oldSize,"bad input does not publish");
}
void Scalar() {
    auto source=Base();
    source[0].keys.clear(); source[3].keys.clear();
    for (int f=0; f<=48; f+=2) {
        auto k=Key(f,0.006*f*f-0.0001*f*f*f);
        k.inSlope=k.outSlope=0.012*f-0.0003*f*f;
        k.interpolation=ac::Interpolation::Bezier; source[0].keys.push_back(k);
        source[3].keys.push_back(Key(f,15.0*f));
    }
    auto step=Key(8,2); step.interpolation=ac::Interpolation::Step;
    source[2].keys.push_back(step); source[2].keys.push_back(Key(13,3));
    mr::Tolerances t{0.0001,0.001,0.001};
    bone_curve::Tracks out; std::string error;
    Check(mr::ReduceAuthored(source,false,4,40,t,out,error),error.c_str());
    Check(out[0].keys.size()==8,"cubic preserves outside keys and two selected endpoints");
    Check(out[0].keys[3].interpolation==ac::Interpolation::Bezier,"nonlinear scalar segment retains Bezier handles");
    Check(out[1].keys.size()==1,"independent constant lane remains sparse");
    Check(out[2].keys[1].interpolation==ac::Interpolation::Step,"step cut retained");
    for (int i=0; i<=48*32; ++i) {
        const double f=i/32.0;
        const double expected=ac::Evaluate(source[0],f).value, actual=ac::Evaluate(out[0],f).value;
        Check(std::abs(actual-expected)<((f<4||f>40)?1e-10:t.position),"weighted scalar shape, partial range");
        Check(std::abs(ac::Evaluate(out[3],f).value-15*f)<1e-9,"Euler whole turns preserved");
    }
    source[0].keys.clear();
    for (int f=0; f<5; ++f) {
        auto k=Key(f,0); k.interpolation=ac::Interpolation::Bezier;
        k.inSlope=k.outSlope=f%2?30:-30; source[0].keys.push_back(k);
    }
    Check(mr::ReduceAuthored(source,false,0,4,t,out,error),error.c_str());
    for (double f=0; f<4; f+=0.01)
        Check(std::abs(ac::Evaluate(out[0],f).value-ac::Evaluate(source[0],f).value)<=t.position,
              "equal endpoint overshoots survive between integer frames");
}
void Quaternion() {
    auto source=Base();
    for (int f=1; f<=40; ++f) source[4].keys.push_back(Key(f,18.0*f));
    mr::Tolerances t;
    bone_curve::Tracks out; std::string error;
    Check(mr::ReduceAuthored(source,true,0,40,t,out,error),error.c_str());
    Check(out[4].keys.size()>4 && out[4].keys.size()<20,"quaternion rotations retain long-arc direction");
    Check(out[3].keys.size()==1 && out[5].keys.size()==1,"constant quaternion lanes stay sparse");
    for (int i=0; i<40*32; ++i) {
        float a[4],b[4]; bone_curve::SampleQuaternion(source,i/32.0,a); bone_curve::SampleQuaternion(out,i/32.0,b);
        Check(ErrorAngle(a,b)<=t.angleDegrees,"quaternion reduced arc verification");
    }
}
}
int main() {
    Legacy(); Scalar(); Quaternion();
    std::puts("motion_reduction_tests passed");
}
