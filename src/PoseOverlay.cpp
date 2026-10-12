#include "PoseOverlay.hpp"

#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <vector>

namespace
{
constexpr float kMinVisibility = 0.5f;
constexpr double kMaskOpacity = 0.45;
const sf::Color kLeftColor(255, 150, 40);
const sf::Color kRightColor(40, 190, 255);
const sf::Color kCenterColor(235, 235, 235);
const sf::Color kMaskColor(255, 60, 200);

sf::Color sideColor(BodySide side)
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

// A thick line as two triangles.
void addSegment(sf::VertexArray& triangles, sf::Vector2f a, sf::Vector2f b, float halfWidth, sf::Color color)
{
    const sf::Vector2f d = b - a;
    const float length = d.length();
    if (length < 1e-3f)
        return;
    const sf::Vector2f n = sf::Vector2f(-d.y, d.x) * (halfWidth / length);
    for (sf::Vector2f p : {a + n, b + n, b - n, a + n, b - n, a - n})
        triangles.append({p, color});
}
}

void drawSkeleton(sf::RenderTarget& target, const Pose& pose, sf::FloatRect videoRect)
{
    if (!pose.detected)
        return;

    const auto toWindow = [&](const Landmark& lm) {
        return videoRect.position + sf::Vector2f(lm.x * videoRect.size.x, lm.y * videoRect.size.y);
    };
    const auto visible = [](const Landmark& lm) { return lm.visibility >= kMinVisibility; };
    const float thickness = std::max(2.f, videoRect.size.y / 220.f);

    sf::VertexArray bones(sf::PrimitiveType::Triangles);
    for (const PoseConnection& c : kPoseConnections)
    {
        const Landmark& a = pose.landmarks[c.a];
        const Landmark& b = pose.landmarks[c.b];
        if (visible(a) && visible(b))
            addSegment(bones, toWindow(a), toWindow(b), thickness / 2.f, sideColor(c.side));
    }
    target.draw(bones);

    sf::CircleShape joint(thickness * 0.9f);
    joint.setOrigin({joint.getRadius(), joint.getRadius()});
    joint.setOutlineColor(sf::Color(0, 0, 0, 160));
    joint.setOutlineThickness(1.f);
    for (int i = 0; i < kNumPoseLandmarks; ++i)
    {
        const Landmark& lm = pose.landmarks[i];
        if (!visible(lm))
            continue;
        joint.setFillColor(sideColor(landmarkSide(i)));
        joint.setPosition(toWindow(lm));
        target.draw(joint);
    }
}

void MaskOverlay::draw(sf::RenderTarget& target, const Pose& pose, int frame, sf::Vector2u frameSize,
                       sf::FloatRect videoRect)
{
    if (!pose.detected || pose.mask.empty() || frameSize.x == 0 || frameSize.y == 0)
        return;

    if (frame != frame_ || texture_.getSize() != frameSize)
    {
        // Map the 256x256 crop-space mask onto the full frame, then tint it.
        cv::Matx23f cropToPixels = pose.maskToFrame;
        for (int c = 0; c < 3; ++c)
        {
            cropToPixels(0, c) *= static_cast<float>(frameSize.x);
            cropToPixels(1, c) *= static_cast<float>(frameSize.y);
        }
        const cv::Size size(static_cast<int>(frameSize.x), static_cast<int>(frameSize.y));
        cv::Mat warped;
        cv::warpAffine(pose.mask, warped, cv::Mat(cropToPixels), size, cv::INTER_LINEAR, cv::BORDER_CONSTANT, 0);
        cv::Mat alpha;
        warped.convertTo(alpha, CV_8U, kMaskOpacity);
        const std::vector<cv::Mat> channels{cv::Mat(size, CV_8U, cv::Scalar(kMaskColor.r)),
                                            cv::Mat(size, CV_8U, cv::Scalar(kMaskColor.g)),
                                            cv::Mat(size, CV_8U, cv::Scalar(kMaskColor.b)), alpha};
        cv::Mat rgba;
        cv::merge(channels, rgba);

        if (texture_.getSize() != frameSize && !texture_.resize(frameSize))
            return;
        texture_.update(rgba.data);
        frame_ = frame;
    }

    sf::Sprite sprite(texture_);
    sprite.setPosition(videoRect.position);
    sprite.setScale({videoRect.size.x / frameSize.x, videoRect.size.y / frameSize.y});
    target.draw(sprite);
}
