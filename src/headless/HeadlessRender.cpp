#include "HeadlessRender.hpp"

#include "MaskDepth.hpp"

#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cmath>
#include <vector>

namespace headless
{
namespace
{
constexpr float kMinVisibility = 0.5f;

// OpenCV draws in BGR order. These match the desktop colors in PoseOverlay.cpp.
const cv::Scalar kLeftColor(40, 150, 255);   // RGB (255, 150, 40)
const cv::Scalar kRightColor(255, 190, 40);  // RGB (40, 190, 255)
const cv::Scalar kCenterColor(235, 235, 235);

// The mask's color as B, G, R (desktop: RGB 255, 60, 200).
constexpr float kMaskBgr[3] = {200.f, 60.f, 255.f};

cv::Scalar sideColor(BodySide side)
{
    switch (side)
    {
    case BodySide::Left:
        return kLeftColor;
    case BodySide::Right:
        return kRightColor;
    default:
        return kCenterColor;
    }
}
}

void drawSkeleton(cv::Mat& bgr, const Pose& pose, cv::Point origin, cv::Size size)
{
    if (!pose.detected)
        return;

    const auto toPixel = [&](const Landmark& lm) {
        return cv::Point(origin.x + cvRound(lm.x * size.width), origin.y + cvRound(lm.y * size.height));
    };
    const auto visible = [](const Landmark& lm) { return lm.visibility >= kMinVisibility; };
    // Same as the desktop: a line thickness of about 1/220 of the video's height, at least 2 px.
    const int thickness = std::max(2, cvRound(size.height / 220.0));
    const int jointRadius = cvRound(thickness * 0.9);

    for (const PoseConnection& c : kPoseConnections)
    {
        const Landmark& a = pose.landmarks[c.a];
        const Landmark& b = pose.landmarks[c.b];
        if (visible(a) && visible(b))
            cv::line(bgr, toPixel(a), toPixel(b), sideColor(c.side), thickness, cv::LINE_AA);
    }
    for (int i = 0; i < kNumPoseLandmarks; ++i)
    {
        const Landmark& lm = pose.landmarks[i];
        if (visible(lm))
            cv::circle(bgr, toPixel(lm), jointRadius, sideColor(landmarkSide(i)), cv::FILLED, cv::LINE_AA);
    }
}

void drawMask(cv::Mat& bgr, const Pose& pose, cv::Rect roi, float opacity)
{
    // `roi` is where the whole frame is shown; it may reach past `bgr` (a zoomed-in camera), so only the
    // visible part is drawn, but the mask is mapped against the whole of `roi`.
    const cv::Rect visible = roi & cv::Rect(0, 0, bgr.cols, bgr.rows);
    if (!pose.detected || pose.mask.empty() || visible.empty())
        return;
    const cv::Size size = visible.size();

    // Map the 256x256 crop-space mask and its depth shade onto the region, as MaskOverlay::draw does.
    cv::Matx23f maskToPixels = pose.maskToFrame;
    for (int c = 0; c < 3; ++c)
    {
        maskToPixels(0, c) *= static_cast<float>(roi.width);
        maskToPixels(1, c) *= static_cast<float>(roi.height);
    }
    maskToPixels(0, 2) += static_cast<float>(roi.x - visible.x);
    maskToPixels(1, 2) += static_cast<float>(roi.y - visible.y);
    roi = visible;
    cv::Matx23f shadeToPixels = maskToPixels;
    for (int r = 0; r < 2; ++r)
        for (int c = 0; c < 2; ++c)
            shadeToPixels(r, c) /= static_cast<float>(kMaskDepthScale);

    cv::Mat alpha, shade;
    cv::warpAffine(pose.mask, alpha, cv::Mat(maskToPixels), size, cv::INTER_LINEAR, cv::BORDER_CONSTANT, 0);
    cv::warpAffine(maskDepthShade(pose), shade, cv::Mat(shadeToPixels), size, cv::INTER_LINEAR,
                   cv::BORDER_CONSTANT, 0);

    // Blend like the desktop sprite: out = src * a + dst * (1 - a), where src = shade * color / 255 and
    // a = mask alpha * opacity. Done in float, then written back into the region.
    cv::Mat a;
    alpha.convertTo(a, CV_32F, opacity / 255.0);
    cv::Mat shadeF;
    shade.convertTo(shadeF, CV_32F, 1.0 / 255.0);
    const cv::Mat coverage = shadeF.mul(a);      // shade * a, in 0..1
    const cv::Mat keep = cv::Mat::ones(a.size(), CV_32F) - a;

    cv::Mat pane = bgr(roi);
    cv::Mat paneF;
    pane.convertTo(paneF, CV_32FC3);
    std::vector<cv::Mat> planes;
    cv::split(paneF, planes);
    for (int c = 0; c < 3; ++c)
        planes[c] = planes[c].mul(keep) + coverage * kMaskBgr[c];
    cv::merge(planes, paneF);
    paneF.convertTo(pane, CV_8UC3);
}
}
