#include "Cutout.hpp"

#include "MaskDepth.hpp"

#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cmath>
#include <vector>

namespace
{
// Mask values above this count as the dancer when finding the crop (the edges stay soft in the alpha).
constexpr int kCropThreshold = 32;
// Margin around the dancer, as a fraction of their larger side.
constexpr double kMarginFraction = 0.03;

// The 256x256 crop-space mask, mapped onto a whole frame of `size` (as the overlays do). Also gives the
// mapping, so the depth shade can follow it.
cv::Mat maskInFrame(const Pose& pose, cv::Size size, cv::Matx23f* mapping = nullptr)
{
    cv::Matx23f maskToPixels = pose.maskToFrame;
    for (int c = 0; c < 3; ++c)
    {
        maskToPixels(0, c) *= static_cast<float>(size.width);
        maskToPixels(1, c) *= static_cast<float>(size.height);
    }
    cv::Mat alpha;
    cv::warpAffine(pose.mask, alpha, cv::Mat(maskToPixels), size, cv::INTER_LINEAR, cv::BORDER_CONSTANT, 0);
    if (mapping)
        *mapping = maskToPixels;
    return alpha;
}

// The dancer's box in `alpha`, with a small margin; empty if there's no dancer.
cv::Rect dancerBox(const cv::Mat& alpha)
{
    const cv::Size size = alpha.size();
    // The dancer's bounding box (a plain scan: OpenCV 5 moved boundingRect into a module not linked here).
    int left = size.width, top = size.height, right = -1, bottom = -1;
    for (int y = 0; y < size.height; ++y)
    {
        const uchar* row = alpha.ptr<uchar>(y);
        for (int x = 0; x < size.width; ++x)
        {
            if (row[x] > kCropThreshold)
            {
                left = std::min(left, x);
                right = std::max(right, x);
                top = std::min(top, y);
                bottom = std::max(bottom, y);
            }
        }
    }
    if (right < 0)
        return {};
    cv::Rect box(left, top, right - left + 1, bottom - top + 1);
    const int margin = std::max(4, static_cast<int>(std::lround(kMarginFraction * std::max(box.width, box.height))));
    return cv::Rect(box.x - margin, box.y - margin, box.width + 2 * margin, box.height + 2 * margin) &
           cv::Rect(0, 0, size.width, size.height);
}

cv::Rect2f normalized(cv::Rect box, cv::Size size)
{
    return {static_cast<float>(box.x) / size.width, static_cast<float>(box.y) / size.height,
            static_cast<float>(box.width) / size.width, static_cast<float>(box.height) / size.height};
}
}

std::optional<Cutout> makeCutout(const cv::Mat& frameBgr, const Pose& pose)
{
    if (!pose.detected || pose.mask.empty() || frameBgr.empty() || frameBgr.type() != CV_8UC3)
        return std::nullopt;
    const cv::Size size = frameBgr.size();
    const cv::Mat alpha = maskInFrame(pose, size);
    const cv::Rect box = dancerBox(alpha);
    if (box.empty())
        return std::nullopt;

    Cutout cutout;
    std::vector<cv::Mat> channels;
    cv::split(frameBgr(box), channels);
    channels.push_back(alpha(box).clone());
    cv::merge(channels, cutout.bgra);
    cutout.rect = normalized(box, size);
    return cutout;
}

std::optional<Cutout> makeSilhouette(const Pose& pose, cv::Size frameSize, cv::Scalar colorBgr)
{
    if (!pose.detected || pose.mask.empty() || frameSize.empty())
        return std::nullopt;
    cv::Matx23f maskToPixels;
    const cv::Mat alpha = maskInFrame(pose, frameSize, &maskToPixels);
    const cv::Rect box = dancerBox(alpha);
    if (box.empty())
        return std::nullopt;

    // The depth shade (finer than the mask) mapped the same way: nearer limbs are brighter.
    cv::Matx23f shadeToPixels = maskToPixels;
    for (int r = 0; r < 2; ++r)
        for (int c = 0; c < 2; ++c)
            shadeToPixels(r, c) /= static_cast<float>(kMaskDepthScale);
    cv::Mat shade;
    cv::warpAffine(maskDepthShade(pose), shade, cv::Mat(shadeToPixels), frameSize, cv::INTER_LINEAR,
                   cv::BORDER_CONSTANT, 0);

    std::vector<cv::Mat> channels(4);
    for (int c = 0; c < 3; ++c)
        shade(box).convertTo(channels[c], CV_8U, colorBgr[c] / 255.0);
    channels[3] = alpha(box).clone();
    Cutout silhouette;
    cv::merge(channels, silhouette.bgra);
    silhouette.rect = normalized(box, frameSize);
    return silhouette;
}

void drawCutout(cv::Mat& bgr, const Cutout& cutout, cv::Rect video, float opacity)
{
    if (cutout.bgra.empty() || bgr.empty() || bgr.type() != CV_8UC3 || video.empty())
        return;

    // Where the crop lands, at the size the frame is shown.
    const cv::Rect target(video.x + static_cast<int>(std::lround(cutout.rect.x * video.width)),
                          video.y + static_cast<int>(std::lround(cutout.rect.y * video.height)),
                          std::max(1, static_cast<int>(std::lround(cutout.rect.width * video.width))),
                          std::max(1, static_cast<int>(std::lround(cutout.rect.height * video.height))));
    const cv::Rect visible = target & cv::Rect(0, 0, bgr.cols, bgr.rows);
    if (visible.empty())
        return;

    cv::Mat scaled;
    const bool shrinking = target.width < cutout.bgra.cols;
    cv::resize(cutout.bgra, scaled, target.size(), 0, 0, shrinking ? cv::INTER_AREA : cv::INTER_LINEAR);
    const cv::Mat source = scaled(cv::Rect(visible.x - target.x, visible.y - target.y, visible.width, visible.height));
    cv::Mat destination = bgr(visible);

    for (int y = 0; y < visible.height; ++y)
    {
        const cv::Vec4b* s = source.ptr<cv::Vec4b>(y);
        cv::Vec3b* d = destination.ptr<cv::Vec3b>(y);
        for (int x = 0; x < visible.width; ++x)
        {
            const int a = cvRound(s[x][3] * opacity);
            if (a == 0)
                continue;
            for (int c = 0; c < 3; ++c)
                d[x][c] = static_cast<uchar>((s[x][c] * a + d[x][c] * (255 - a) + 127) / 255);
        }
    }
}
