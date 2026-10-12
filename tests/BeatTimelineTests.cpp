// Minimal self-contained tests for BeatTimeline. Run with: ctest --preset <preset> or the exe directly.
#include "BeatTimeline.hpp"

#include <cmath>
#include <cstdio>

namespace
{
int failures = 0;

void check(bool condition, const char* what, int line)
{
    if (!condition)
    {
        std::printf("FAIL (line %d): %s\n", line, what);
        ++failures;
    }
}
#define CHECK(cond) check((cond), #cond, __LINE__)

bool near(double a, double b)
{
    return std::abs(a - b) < 1e-9;
}
}

int main()
{
    BeatTimeline beats;
    beats.reset(10.0);

    // Default 120 BPM from t = 0: one keyframe every 0.5 s across the 10 s video.
    CHECK(beats.keyframes().size() == 20);
    CHECK(near(beats.keyframes()[3].time, 1.5));
    CHECK(BeatTimeline::countInEight(9) == 2 && BeatTimeline::eightCount(9) == 2);

    // Moving the start beat shifts the whole grid.
    beats.setStartTime(0.25);
    CHECK(near(beats.keyframes()[0].time, 0.25));
    CHECK(near(beats.keyframes()[4].time, 2.25));
    CHECK(beats.keyframes().size() == 20); // last beat at 9.75

    // Moving keyframe 0 through moveKeyframe also shifts the grid.
    beats.moveKeyframe(0, 0.5);
    CHECK(near(beats.startTime(), 0.5));
    CHECK(beats.keyframes().size() == 19); // last beat at 9.5

    // Nudging a single keyframe only moves that one, and survives grid shifts.
    beats.moveKeyframe(5, 3.1); // grid time 3.0
    CHECK(beats.keyframes()[5].moved);
    CHECK(near(beats.keyframes()[5].time, 3.1));
    CHECK(near(beats.keyframes()[6].time, 3.5));
    CHECK(beats.movedCount() == 1);
    beats.setStartTime(1.0);
    CHECK(near(beats.keyframes()[5].time, 3.6)); // still +0.1 off its grid slot

    // A keyframe can't be dragged past its neighbours.
    beats.moveKeyframe(5, 10.0);
    CHECK(beats.keyframes()[5].time < beats.keyframes()[6].time);

    // Reset puts it back on the grid.
    beats.resetKeyframe(5);
    CHECK(!beats.keyframes()[5].moved && near(beats.keyframes()[5].time, 3.5));

    // BPM change regenerates the grid.
    beats.setBpm(60.0);
    CHECK(near(beats.keyframes()[2].time, 3.0));
    beats.setBpm(5.0); // clamped
    CHECK(near(beats.bpm(), BeatTimeline::kMinBpm));
    beats.setBpm(120.0);

    // keyframeAt finds the keyframe at or before a time.
    CHECK(beats.keyframeAt(0.5) == -1);
    CHECK(beats.keyframeAt(1.0) == 0);
    CHECK(beats.keyframeAt(1.49) == 0);
    CHECK(beats.keyframeAt(1.5) == 1);

    // Making a later keyframe the start beat re-counts from there and keeps later nudges.
    beats.moveKeyframe(6, 4.1); // grid 4.0
    beats.makeStartBeat(4);     // keyframe 4 at 3.0
    CHECK(near(beats.startTime(), 3.0));
    CHECK(beats.keyframes()[2].moved && near(beats.keyframes()[2].time, 4.1));
    CHECK(beats.movedCount() == 1);

    if (failures == 0)
        std::printf("All BeatTimeline tests passed\n");
    return failures == 0 ? 0 : 1;
}
