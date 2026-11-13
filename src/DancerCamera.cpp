#include "DancerCamera.hpp"

#include "BlazePoseMath.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace
{
bool usable(const Pose* pose)
{
    return pose && pose->tracked && pose->detected;
}
}

std::optional<cv::Point2f> DancerCamera::center(const PoseCache& poses, int frame, double fps) const
{
    const int reach = std::max(1, static_cast<int>(std::lround(kSmoothSeconds * fps)));
    const double sigma = reach / 2.0;

    // Gaussian-weighted average of the body centers around `frame`.
    cv::Point2d sum;
    double weights = 0.0;
    for (int f = frame - reach; f <= frame + reach; ++f)
    {
        const Pose* pose = poses.find(f);
        if (!usable(pose))
            continue;
        const double weight = std::exp(-0.5 * (f - frame) * (f - frame) / (sigma * sigma));
        sum += weight * cv::Point2d(pose->roiHint[0]);
        weights += weight;
    }
    if (weights > 0.0)
        return cv::Point2f(static_cast<float>(sum.x / weights), static_cast<float>(sum.y / weights));

    // Lost around here: stay where the dancer was seen nearest in time.
    const int hold = static_cast<int>(std::lround(kHoldSeconds * fps));
    for (int distance = reach + 1; distance <= hold; ++distance)
        for (const int f : {frame - distance, frame + distance})
            if (const Pose* pose = poses.find(f); usable(pose))
                return pose->roiHint[0];
    return std::nullopt;
}

float DancerCamera::bodyRadius(const PoseCache& poses, cv::Size frameSize)
{
    if (poses.revision() == revision_ && frameSize == size_)
        return radius_;
    revision_ = poses.revision();
    size_ = frameSize;

    std::vector<float> radii;
    poses.forEach([&](int, const Pose& pose) {
        if (!usable(&pose))
            return;
        const cv::Point2f d = pose.roiHint[1] - pose.roiHint[0];
        radii.push_back(std::hypot(d.x * frameSize.width, d.y * frameSize.height));
    });
    radius_ = 0.f;
    if (!radii.empty())
    {
        std::nth_element(radii.begin(), radii.begin() + radii.size() / 2, radii.end());
        radius_ = radii[radii.size() / 2];
    }
    return radius_;
}

std::optional<cv::Rect2f> DancerCamera::shot(cv::Size frameSize, cv::Rect2f pane, cv::Point2f center, float bodyRadius)
{
    if (bodyRadius <= 0.f || frameSize.width <= 0 || frameSize.height <= 0)
        return std::nullopt;
    // The body box is 2 radii across, enlarged by the model's margin.
    const float bodyBox = 2.f * bodyRadius * blazepose::kRoiScale;
    const float zoom = std::min(kMaxZoom, kFill * std::min(pane.width, pane.height) / bodyBox);
    const cv::Size2f size(frameSize.width * zoom, frameSize.height * zoom);
    const cv::Point2f paneCenter(pane.x + pane.width / 2.f, pane.y + pane.height / 2.f);
    const cv::Point2f origin(paneCenter.x - center.x * size.width, paneCenter.y - center.y * size.height);
    return cv::Rect2f(origin, size);
}
