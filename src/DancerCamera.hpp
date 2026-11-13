#pragma once

#include "PoseCache.hpp"

#include <opencv2/core.hpp>

#include <optional>

// A camera that follows the dancer the tracker found, so a view of the video or the pose can hold them
// still in the middle of it while the dancer travels across the stage or through a formation. The shot
// on a frame depends only on that frame (and the poses around it), never on what was played before, so
// scrubbing and seeking show the same as playing.
class DancerCamera
{
public:
    // The camera's position is the dancer's, averaged over this many seconds either side of the frame:
    // a little of their travel is left in, so it moves like a camera operator rather than a lock.
    static constexpr double kSmoothSeconds = 0.5;
    // How far the camera will look from a frame for a pose when there's none nearby (the dancer was lost).
    static constexpr double kHoldSeconds = 2.0;
    // The dancer's region (the pose model's body box, which has room for their arms) fills this much of the
    // shorter side of the view.
    static constexpr float kFill = 0.85f;
    static constexpr float kMaxZoom = 12.f;

    // Where the camera looks on `frame`, normalized to the video frame: the tracked dancer's body center
    // smoothed over the frames around it. Frames without a tracked pose are skipped, and with none nearby
    // the nearest one in time is used. Empty when no frame within kHoldSeconds has one.
    std::optional<cv::Point2f> center(const PoseCache& poses, int frame, double fps) const;

    // The dancer's usual size in video pixels: the median over the tracked poses of the distance from
    // their hips to the point the model uses to size them. 0 if there are none. Worked out again only
    // when `poses` has changed.
    float bodyRadius(const PoseCache& poses, cv::Size frameSize);

    // Where to draw a video frame of `frameSize` so that `center` (normalized) lands in the middle of
    // `pane` and a dancer of `bodyRadius` pixels fills it. Empty if `bodyRadius` isn't positive.
    static std::optional<cv::Rect2f> shot(cv::Size frameSize, cv::Rect2f pane, cv::Point2f center, float bodyRadius);

private:
    unsigned revision_ = ~0u;
    cv::Size size_;
    float radius_ = 0.f;
};
