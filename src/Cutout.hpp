#pragma once

// The dancer cut out of a video frame: their own pixels, with the pose model's segmentation mask as the
// transparency. OpenCV only, so the desktop app and the web server share it.

#include "Pose.hpp"

#include <opencv2/core.hpp>

#include <optional>

struct Cutout
{
    cv::Mat bgra;    // cropped to the dancer plus a small margin; alpha 255 = dancer, 0 = background
    cv::Rect2f rect; // where the crop sits in its frame, normalized to [0, 1]
};

// Cuts the dancer out of `frameBgr`, the frame `pose` was found on. Nothing when the pose has no mask
// (only keyframes keep theirs) or the mask is empty.
std::optional<Cutout> makeCutout(const cv::Mat& frameBgr, const Pose& pose);

// Blends the cutout into `bgr` (8-bit, 3 channels), placed where it was in its frame, with that frame
// shown at `video` (pixels; it may be scaled). Anything outside `bgr` is clipped.
void drawCutout(cv::Mat& bgr, const Cutout& cutout, cv::Rect video);
