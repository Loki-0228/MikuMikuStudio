#pragma once
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace mikumikustudio::motion_math {
inline float CurveTime(const std::array<std::uint8_t,4>& curve, float t) noexcept {
    if (curve[0] == curve[1] && curve[2] == curve[3]) return t;
    // Native 0..127 Bezier control bytes, in (x1, y1, x2, y2) order.
#if defined(_M_IX86)
    const double scale = 0.02362200058996677;   // flt dword_52xxxx image
    const double x1c=static_cast<double>(static_cast<signed char>(curve[0]))*scale;
    const double x2c=static_cast<double>(static_cast<signed char>(curve[2]))*scale;
    float u=0.5f,step=0.5f;
    for (int i=0;i<12;++i) {
        const float om=1.0f-u;
        const double xu=(double)om*(double)om*(double)u*x1c+
                        (double)om*(double)u*(double)u*x2c+
                        (double)u*(double)u*(double)u;
        if (xu==(double)t) break;
        step*=0.5f;
        u=xu>=(double)t?(float)(u-step):(float)(u+step);
    }
    const float om=1.0f-u;
    const double y1c=static_cast<double>(static_cast<signed char>(curve[1]))*scale;
    const double y2c=static_cast<double>(static_cast<signed char>(curve[3]))*scale;
    return static_cast<float>((double)u*((double)u*(double)u)+
                              (double)om*(double)om*(double)u*y1c+
                              (double)om*(double)u*(double)u*y2c);
#else
    const float scale=0.02362200058996677f;     // kCpScaleF, 0x3CC182ED
    const float x1c=static_cast<float>(static_cast<signed char>(curve[0]))*scale;
    const float x2c=static_cast<float>(static_cast<signed char>(curve[2]))*scale;
    const float y1b=static_cast<float>(static_cast<signed char>(curve[1]));
    const float y2b=static_cast<float>(static_cast<signed char>(curve[3]));
    float u=0.5f,step=0.5f;
    for (int i=0;i<12;++i) {
        const float om=1.0f-u;
        const float gx=(om*om*u)*x1c+(om*u*u)*x2c+u*u*u;
        if (gx==t) break;
        step*=0.5f;
        u=gx>=t?u-step:u+step;
    }
    const float om=1.0f-u;
    return (om*om*u)*y1b*scale+(om*u*u)*y2b*scale+u*u*u;
#endif
}

inline void SeekSlerp(const float* previous, const float* next, float time, float* out) noexcept {
    // Keep the direct-seek operation order. The playback routine uses a
    // reciprocal multiply instead of this divide and is not interchangeable.
#if defined(_M_IX86)
    const float dot = float(double(previous[0]) * next[0] + double(previous[1]) * next[1] +
        double(previous[2]) * next[2] + double(previous[3]) * next[3]);
    if (float(1.0 - double(dot) * dot) == 0.0f) {
        std::memcpy(out, previous, 4 * sizeof(float)); return;
    }
    const float clamped = dot > 1.0f ? 0.999999f : dot < -1.0f ? -0.999999f : dot;
    const float theta = float(std::acos(double(clamped)));
    const bool reverse = double(theta) > double(3.141592f) * 0.5 && clamped < 0;
    const float angle = reverse ? float(std::acos(-double(clamped))) : theta;
    const float sine = float(std::sin(double(angle)));
    const float a0 = float((1.0 - double(time)) * angle), a1 = float(double(time) * angle);
    const float w0 = float(double(float(std::sin(double(a0)))) / sine);
    const float w1 = float(double(float(std::sin(double(a1)))) / sine);
    for (unsigned n = 0; n < 4; ++n)
        out[n] = reverse ? float(double(previous[n]) * w0 - double(w1) * next[n]) :
            float(double(previous[n]) * w0 + double(w1) * next[n]);
#else
    const float dot = previous[0] * next[0] + previous[1] * next[1] +
        previous[2] * next[2] + previous[3] * next[3];
    if (1.0f - dot * dot == 0.0f) {
        std::memcpy(out, previous, 4 * sizeof(float)); return;
    }
    const float clamped = dot > 1.0f ? 0.999999f : dot < -1.0f ? -0.999999f : dot;
    const float theta = std::acos(clamped);
    const bool reverse = theta > 1.570796012878418f && clamped < 0;
    const float angle = reverse ? std::acos(-clamped) : theta;
    const float sine = std::sin(angle);
    const float w0 = std::sin((1.0f - time) * angle) / sine;
    const float w1 = std::sin(time * angle) / sine;
    for (unsigned n = 0; n < 4; ++n)
        out[n] = reverse ? previous[n] * w0 - w1 * next[n] : previous[n] * w0 + w1 * next[n];
#endif
}
} // namespace mikumikustudio::motion_math
