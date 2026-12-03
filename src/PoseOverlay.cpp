#include "PoseOverlay.hpp"

#include "MaskDepth.hpp"

#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace
{
constexpr float kMinVisibility = 0.5f;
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

bool MaskOverlay::draw(sf::RenderTarget& target, const Pose& pose, int frame, sf::FloatRect videoRect, float opacity)
{
    // The texture is built at the size it's shown rather than at the video's resolution, so the
    // painted body parts stay sharp however much the video is scaled up.
    const sf::Vector2u size(static_cast<unsigned>(std::lround(videoRect.size.x)),
                            static_cast<unsigned>(std::lround(videoRect.size.y)));
    if (!pose.detected || pose.mask.empty() || size.x == 0 || size.y == 0)
        return false;

    if (frame != frame_ || texture_.getSize() != size)
    {
        // Map the 256x256 crop-space mask and its depth shade onto the texture. The shade is
        // kMaskDepthScale times finer than the mask, so each of its pixels covers that much less.
        cv::Matx23f maskToPixels = pose.maskToFrame;
        for (int c = 0; c < 3; ++c)
        {
            maskToPixels(0, c) *= static_cast<float>(size.x);
            maskToPixels(1, c) *= static_cast<float>(size.y);
        }
        cv::Matx23f shadeToPixels = maskToPixels;
        for (int r = 0; r < 2; ++r)
            for (int c = 0; c < 2; ++c)
                shadeToPixels(r, c) /= static_cast<float>(kMaskDepthScale);
        const cv::Size cvSize(static_cast<int>(size.x), static_cast<int>(size.y));
        cv::Mat alpha, shade;
        cv::warpAffine(pose.mask, alpha, cv::Mat(maskToPixels), cvSize, cv::INTER_LINEAR, cv::BORDER_CONSTANT, 0);
        cv::warpAffine(maskDepthShade(pose), shade, cv::Mat(shadeToPixels), cvSize, cv::INTER_LINEAR,
                       cv::BORDER_CONSTANT, 0);

        // Closer body parts are brighter. The texture's alpha is the mask itself, so the opacity is
        // applied when drawing.
        std::vector<cv::Mat> channels;
        for (const std::uint8_t c : {kMaskColor.r, kMaskColor.g, kMaskColor.b})
            channels.push_back(shade * (c / 255.0));
        channels.push_back(alpha);
        cv::Mat rgba;
        cv::merge(channels, rgba);

        if (texture_.getSize() != size && !texture_.resize(size))
            return false;
        texture_.update(rgba.data);
        frame_ = frame;
    }

    sf::Sprite sprite(texture_);
    sprite.setColor(sf::Color(255, 255, 255, static_cast<std::uint8_t>(std::round(opacity * 255.f))));
    sprite.setPosition(videoRect.position);
    sprite.setScale({videoRect.size.x / size.x, videoRect.size.y / size.y});
    target.draw(sprite);
    return true;
}

bool drawMaskOnBlack(sf::RenderTarget& target, MaskOverlay& overlay, const Pose* pose, int frame, sf::FloatRect rect)
{
    sf::RectangleShape background(rect.size);
    background.setPosition(rect.position);
    background.setFillColor(sf::Color::Black);
    target.draw(background);

    return pose && overlay.draw(target, *pose, frame, rect, 1.f);
}

void CutoutOverlay::draw(sf::RenderTarget& target, const Cutout& cutout, int key, sf::FloatRect videoRect)
{
    if (cutout.bgra.empty())
        return;
    const sf::Vector2u size(static_cast<unsigned>(cutout.bgra.cols), static_cast<unsigned>(cutout.bgra.rows));
    if (key != key_ || texture_.getSize() != size)
    {
        cv::Mat rgba;
        cv::cvtColor(cutout.bgra, rgba, cv::COLOR_BGRA2RGBA);
        if (texture_.getSize() != size && !texture_.resize(size))
            return;
        texture_.update(rgba.data);
        texture_.setSmooth(true);
        key_ = key;
    }

    const sf::Vector2f position = videoRect.position + sf::Vector2f(cutout.rect.x * videoRect.size.x,
                                                                    cutout.rect.y * videoRect.size.y);
    const sf::Vector2f shown(cutout.rect.width * videoRect.size.x, cutout.rect.height * videoRect.size.y);
    sf::Sprite sprite(texture_);
    sprite.setPosition(position);
    sprite.setScale({shown.x / size.x, shown.y / size.y});
    target.draw(sprite);
}
