#include "mikumikustudio/output_time.hpp"
#include <climits>
#include <cstdio>

using mikumikustudio::playback_timing::OutputTime;
using mikumikustudio::playback_timing::RecordingPosition;

constexpr auto negative = OutputTime::AtFrame(-1, 60);
static_assert(negative.FloorFrame() == -1);
static_assert(OutputTime{-30,60}.FloorFrame() == -1);
static_assert(OutputTime{-30,60}.Physics(30,30,true).step == -1);
static_assert(OutputTime{-30,60}.Physics(30,30,false).step == 0);
static_assert(OutputTime::AtFrame(INT_MAX-1, 120).Physics(1, INT_MAX, false).step ==
              std::int64_t(INT_MAX-1) * INT_MAX);

bool CheckRecordingPositions() {
    // Physics begins at frame -2 and the first image is frame 1. At 60
    // authored frames/s the pre-roll takes 1.5 ticks of the 30 Hz solver.
    for (int i = 0; i <= 8; ++i) {
        const auto position = RecordingPosition(3, i, 120.f, 60, 30);
        const int quarters = 6 + i;
        if (position.step != (quarters + 3) / 4 || position.onStep != (quarters % 4 == 0) ||
            position.fraction != (quarters % 4) * .25f) return false;
    }

    // 29.97f is exactly 15712911/524288. Both an almost aligned
    // sample and the first whole period must pick the right endpoint.
    const auto first = RecordingPosition(0, 1, 29.97f, 30, 30);
    const auto period = RecordingPosition(0, 15712911, 29.97f, 30, 30);
    if (first.step != 2 || first.onStep || first.fraction != 15729.f / 15712911.f ||
        period.step != 30 * 524288 || !period.onStep || period.fraction != 0.f) return false;

    constexpr auto span = 2LL * (INT_MAX - 1);
    const auto far = RecordingPosition(span, 1, 240.f, 1, INT_MAX);
    if (far.step != span * INT_MAX + INT_MAX / 240 + 1 || far.onStep ||
        far.fraction != float(INT_MAX % 240) / 240.f) return false;
    // The slowest rate uses all 33 shift bits for an INT_MAX index.
    const auto slow = RecordingPosition(INT_MAX - 1, INT_MAX, .001f, 240, 30);
    if (slow.step != 64424774785456LL || slow.onStep ||
        slow.fraction != float(1848761100.0 / 2061584400.0)) return false;
    return RecordingPosition(span, INT_MAX, 1.f, 1, INT_MAX).step == -1 &&
           RecordingPosition(0, -1, 60.f, 30, 30).step == -1 &&
           RecordingPosition(0, 1, 0.f, 30, 30).step == -1 &&
           RecordingPosition(0, 1, (std::numeric_limits<float>::quiet_NaN)(), 30, 30).step == -1;
}

int main() {
    for (int fps : {1, 24, 30, 59, 60, 120}) {
        for (int origin : {0, 1, 29, INT_MAX-64}) {
            const auto end = OutputTime::AtFrame(origin+60, fps);
            int n = 0;
            for (auto time = OutputTime::AtFrame(origin, fps); time.ticks <= end.ticks; time.Advance(), ++n) {
                if (time.FloorFrame() != origin + 30*n/fps) return 1;
                for (int playback : {24, 30, 60, 240}) for (int hz : {30, 60, 120, 144}) {
                    const auto numerator = (std::int64_t(origin)*fps + 30*n)*hz;
                    const int divisor = playback*fps;
                    const auto upper = time.Physics(playback, hz, false);
                    const auto nearest = time.Physics(playback, hz, true);
                    if (upper.step != (numerator+divisor-1)/divisor ||
                        nearest.step != (numerator+divisor/2)/divisor ||
                        upper.onStep != (numerator%divisor == 0)) return 2;
                    const auto image = RecordingPosition(origin, n, float(fps), playback, hz);
                    const auto imageTicks = (std::int64_t(origin)*fps + n*playback)*hz;
                    if (image.step != (imageTicks+divisor-1)/divisor ||
                        image.onStep != (imageTicks%divisor == 0) ||
                        image.fraction != float(imageTicks%divisor) / float(divisor)) return 4;
                }
            }
            if (n != 2*fps + 1) return 3;
        }
    }
    if (!CheckRecordingPositions()) return 5;
    std::puts("PASS exact output boundaries, recording pre-roll and fixed physics steps");
}
