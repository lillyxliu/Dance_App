#pragma once

// OpenCV versions of the overlays in PoseOverlay.cpp, for the web server: no SFML, no OpenGL, so they
// run on a machine without a display or GPU. Same colors, layout and blend as the desktop drawing.

#include "Pose.hpp"

#include <opencv2/core.hpp>

namespace headless
{
// Tint strength when the mask is laid over the video (matches MaskOverlay::kTintOpacity).
constexpr float kMaskTintOpacity = 0.45f;

// Draws the skeleton over the video, which fills `size` pixels of `bgr` starting at `origin`. Left side
// orange, right side blue, center white; landmarks the model can't see are skipped.
void drawSkeleton(cv::Mat& bgr, const Pose& pose, cv::Point origin, cv::Size size);

// Blends the dancer's depth-shaded mask into the region `roi` of `bgr` (which must be BGR, 8-bit). The
// mask is shown at `opacity` (0..1); the pixels outside the mask are left as they are.
void drawMask(cv::Mat& bgr, const Pose& pose, cv::Rect roi, float opacity);
}
