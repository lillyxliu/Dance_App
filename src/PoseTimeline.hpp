#pragma once

// A Just Dance-style pose timeline: the poses coming up slide along a lane in the bottom-right corner of
// the video, right to left, and reach a target ring at its left end exactly on their beat (the ring
// pulses), so a dancer can see the next moves coming and hit them in time. Ticks mark the lane's beats.
//
// The lane can show every beat's pose or only every 2nd or 4th (its "stride"): fewer poses, spread
// further apart and moving more slowly, separately from how many poses per beat the rest of the video
// uses. Keyframes switched off for the lane (BeatTimeline::setOnLane) are left out.
//
// layout() works out where everything is at a moment; draw() paints it with OpenCV (the exports), and
// the desktop app paints the same layout with SFML for its live view.

#include "BeatTimeline.hpp"
#include "Cutout.hpp"
#include "PoseCache.hpp"

#include <opencv2/core.hpp>

#include <cstddef>
#include <string>
#include <vector>

class PoseTimeline
{
public:
    // How many lane beats ahead the poses appear (with a stride of 2, that's 6 beats of the song).
    static constexpr double kLookahead = 3.0;

    struct Pictogram
    {
        double time = 0.0; // seconds: the beat it's for
        Cutout image;      // the dancer (a silhouette or the real cutout); only its pixels are used
    };

    // Where everything is at one moment. `lane` is relative to the area the lane is drawn in; the rest
    // is relative to the lane.
    struct Layout
    {
        cv::Rect lane;
        cv::Point target; // the ring's center
        int ring = 0;     // the ring's radius
        double glow = 0;  // 0..1: how lit the ring is (a pose is on it)
        std::vector<int> ticks;
        struct Item
        {
            std::size_t pictogram; // index into pictogram()
            cv::Rect rect;
            float opacity = 1.f;
        };
        std::vector<Item> items; // farthest first, so drawing in order puts the next pose on top
    };

    PoseTimeline() = default;
    // `tickTimes`: the lane's beats. `pictograms`: the poses, each at its beat. `laneBeatSeconds`: time
    // between lane beats.
    PoseTimeline(std::vector<double> tickTimes, std::vector<Pictogram> pictograms, double laneBeatSeconds);

    // The lane's beats are every `stride`-th keyframe (1, 2 or 4...), starting at the start beat. A pose
    // is shown for each of those keyframes that has a pose with a mask and is switched on for the lane.
    // `realDancer`: the real dancer cut out of the video (reads those frames from `videoPath`); otherwise
    // pink silhouettes, which need only the poses.
    static PoseTimeline build(const BeatTimeline& beats, const PoseCache& poses, double fps, int frameCount,
                              cv::Size frameSize, int stride, bool realDancer, const std::string& videoPath = {});

    Layout layout(cv::Size area, double now) const;
    // Paints the lane into the bottom-right corner of `area` (part of `canvas`, 8-bit BGR) at `now`.
    void draw(cv::Mat& canvas, double now, cv::Rect area) const;

    const Pictogram& pictogram(std::size_t i) const { return pictograms_[i]; }
    std::size_t size() const { return pictograms_.size(); }

    // Where the lane goes in an area of `size`.
    static cv::Rect laneRect(cv::Size size);

private:
    std::vector<double> ticks_;
    std::vector<Pictogram> pictograms_;
    double beatSeconds_ = 0.5;
};
