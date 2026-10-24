#pragma once

#include "Pose.hpp"

#include <opencv2/core.hpp>

// The depth shade is this many times finer than the mask in each direction, so the edges between
// body parts stay sharp when the 256x256 mask is shown much larger.
constexpr int kMaskDepthScale = 4;

// How bright each pixel of the pose's segmentation mask should be so overlapping body parts read as
// layers. Every limb is painted as a thick bone with a brightness set by its depth (closer to the
// camera = brighter), farthest first, so a limb in front of another covers it. Pixels no part reaches
// take the brightness of the nearest part. Returns a CV_8U image (1..255) covering the mask's crop at
// kMaskDepthScale times its resolution (crop pixel x maps to shade pixel x * kMaskDepthScale); empty
// without a mask.
cv::Mat maskDepthShade(const Pose& pose);
