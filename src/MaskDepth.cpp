#include "MaskDepth.hpp"

#include "BlazePoseMath.hpp"

#include <opencv2/geometry/2d.hpp> // only for cv::DIST_L2, which OpenCV 5 moved here (header only)
#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <vector>

namespace
{
// Brightness (0..1) of a part at the hips' depth, how much brighter it gets per torso length closer
// to the camera, and the dimmest a far part gets.
constexpr float kHipShade = 0.65f;
constexpr float kShadePerTorsoLength = 0.4f;
constexpr float kMinShade = 0.25f;

// Part sizes, in torso lengths (shoulder midpoint to hip midpoint).
constexpr float kHeadRadius = 0.25f;
constexpr float kTorsoRounding = 0.08f;

struct Bone
{
    PoseLandmark a;
    PoseLandmark b;
    float radius; // in torso lengths
};

constexpr Bone kLimbs[] = {
    {LeftShoulder, LeftElbow, 0.13f},   {LeftElbow, LeftWrist, 0.11f},   {LeftWrist, LeftIndex, 0.09f},
    {RightShoulder, RightElbow, 0.13f}, {RightElbow, RightWrist, 0.11f}, {RightWrist, RightIndex, 0.09f},
    {LeftHip, LeftKnee, 0.18f},         {LeftKnee, LeftAnkle, 0.13f},    {LeftHeel, LeftFootIndex, 0.08f},
    {RightHip, RightKnee, 0.18f},       {RightKnee, RightAnkle, 0.13f},  {RightHeel, RightFootIndex, 0.08f},
};

// A body part in shade pixels (crop pixels * kMaskDepthScale): a point (head), a bone (limb) or an
// outline (torso), thickened by `radius`.
struct BodyPart
{
    std::vector<cv::Point> shape;
    int radius = 0;
    float depth = 0.f; // smaller = closer to the camera
};
}

cv::Mat maskDepthShade(const Pose& pose)
{
    if (pose.mask.empty())
        return {};

    // Landmarks in the mask's crop pixels. z is in normalized-x units, so it's scaled by how many
    // normalized x units one crop pixel spans, which puts all three axes in crop pixels.
    const cv::Matx23f& m = pose.maskToFrame;
    const cv::Matx33f cropToFrame3(m(0, 0), m(0, 1), m(0, 2), m(1, 0), m(1, 1), m(1, 2), 0.f, 0.f, 1.f);
    const cv::Matx23f frameToCrop = cropToFrame3.inv().get_minor<2, 3>(0, 0);
    const float zToCrop = 1.f / std::hypot(m(0, 0), m(0, 1));
    std::array<cv::Point3f, kNumPoseLandmarks> p;
    for (int i = 0; i < kNumPoseLandmarks; ++i)
    {
        const Landmark& lm = pose.landmarks[i];
        const cv::Point2f xy = blazepose::transformPoint(frameToCrop, {lm.x, lm.y});
        p[i] = {xy.x, xy.y, lm.z * zToCrop};
    }
    const cv::Point3f shoulders = (p[LeftShoulder] + p[RightShoulder]) * 0.5f;
    const cv::Point3f hips = (p[LeftHip] + p[RightHip]) * 0.5f;
    const float torsoLength = std::max(1.f, std::hypot(shoulders.x - hips.x, shoulders.y - hips.y));

    std::vector<BodyPart> parts;
    const auto addPart = [&](std::initializer_list<cv::Point3f> points, float radius) {
        BodyPart part;
        for (const cv::Point3f& q : points)
        {
            part.shape.emplace_back(cvRound(q.x * kMaskDepthScale), cvRound(q.y * kMaskDepthScale));
            part.depth += q.z / static_cast<float>(points.size());
        }
        part.radius = std::max(1, cvRound(radius * torsoLength * kMaskDepthScale));
        parts.push_back(std::move(part));
    };
    addPart({p[LeftShoulder], p[RightShoulder], p[RightHip], p[LeftHip]}, kTorsoRounding);
    addPart({(p[Nose] + p[LeftEar] + p[RightEar]) * (1.f / 3.f)}, kHeadRadius);
    for (const Bone& b : kLimbs)
        addPart({p[b.a], p[b.b]}, b.radius);

    // Paint the parts farthest first, so where two overlap the nearer one ends up on top.
    std::sort(parts.begin(), parts.end(), [](const BodyPart& a, const BodyPart& b) { return a.depth > b.depth; });
    cv::Mat shade(pose.mask.size() * kMaskDepthScale, CV_8U, cv::Scalar(0)); // 0 = no part here
    for (const BodyPart& part : parts)
    {
        const float closer = (hips.z - part.depth) / torsoLength;
        const float brightness = std::clamp(kHipShade + kShadePerTorsoLength * closer, kMinShade, 1.f);
        const cv::Scalar value(std::round(brightness * 255.f));
        const std::vector<std::vector<cv::Point>> outline{part.shape};
        if (part.shape.size() >= 3)
            cv::fillPoly(shade, outline, value);
        cv::polylines(shade, outline, true, value, 2 * part.radius);
    }

    // Pixels no part reaches (hair, loose clothes, a limb wider than its bone, the background) take the
    // brightness of the nearest part. That's worked out at the mask's own resolution, which is plenty
    // for those areas and far cheaper, then scaled up into the gaps. distanceTransform gives each
    // painted pixel its own label and hands the same label to every pixel closest to it, so the labels
    // lead back to a brightness.
    cv::Mat coarse;
    cv::resize(shade, coarse, pose.mask.size(), 0, 0, cv::INTER_NEAREST);
    cv::Mat distance, labels;
    cv::distanceTransform(coarse == 0, distance, labels, cv::DIST_L2, cv::DIST_MASK_5, cv::DIST_LABEL_PIXEL);
    std::vector<std::uint8_t> shadeOfLabel(coarse.total() + 1, 0);
    for (int y = 0; y < coarse.rows; ++y)
    {
        const std::uint8_t* s = coarse.ptr<std::uint8_t>(y);
        const int* label = labels.ptr<int>(y);
        for (int x = 0; x < coarse.cols; ++x)
            if (s[x] != 0)
                shadeOfLabel[label[x]] = s[x];
    }
    for (int y = 0; y < coarse.rows; ++y)
    {
        std::uint8_t* s = coarse.ptr<std::uint8_t>(y);
        const int* label = labels.ptr<int>(y);
        for (int x = 0; x < coarse.cols; ++x)
            if (s[x] == 0)
                s[x] = shadeOfLabel[label[x]];
    }
    // Only possible when every part landed outside the crop.
    coarse.setTo(cv::Scalar(std::round(kHipShade * 255.f)), coarse == 0);

    cv::Mat filled;
    cv::resize(coarse, filled, shade.size(), 0, 0, cv::INTER_LINEAR);
    filled.copyTo(shade, shade == 0);
    return shade;
}
