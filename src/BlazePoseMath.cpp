#include "BlazePoseMath.hpp"

#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace blazepose
{
namespace
{
// SSD anchor layout of pose_detection: one layer per stride; layers sharing a stride
// are merged, and each layer contributes 2 anchors per cell (its scale + an interpolated one).
constexpr int kAnchorStrides[] = {8, 16, 32, 32, 32};
constexpr float kAnchorOffset = 0.5f;
constexpr float kScoreClip = 100.f;

float normalizeRadians(float angle)
{
    constexpr float kPi = std::numbers::pi_v<float>;
    return angle - 2.f * kPi * std::floor((angle + kPi) / (2.f * kPi));
}

float iou(const cv::Rect2f& a, const cv::Rect2f& b)
{
    const float inter = (a & b).area();
    const float uni = a.area() + b.area() - inter;
    return uni > 0.f ? inter / uni : 0.f;
}
}

float sigmoid(float x)
{
    return 1.f / (1.f + std::exp(-x));
}

Roi fullFrameRoi(cv::Size frame)
{
    return {{frame.width / 2.f, frame.height / 2.f}, static_cast<float>(std::max(frame.width, frame.height)), 0.f};
}

Roi alignedRoi(cv::Point2f center, cv::Point2f scalePoint)
{
    const cv::Point2f d = scalePoint - center;
    Roi roi;
    roi.center = center;
    roi.size = 2.f * std::hypot(d.x, d.y) * kRoiScale;
    // Rotate so the scale point ends up straight above the center (screen y points down).
    roi.rotation = normalizeRadians(std::numbers::pi_v<float> / 2.f - std::atan2(-d.y, d.x));
    return roi;
}

cv::Matx23f cropToFrame(const Roi& roi, int cropSize)
{
    // frame = center + size * R(rotation) * (crop / cropSize - 0.5)
    const float c = std::cos(roi.rotation), s = std::sin(roi.rotation);
    const float k = roi.size / static_cast<float>(cropSize);
    const float half = roi.size / 2.f;
    return {k * c, -k * s, roi.center.x - half * (c - s),
            k * s, k * c,  roi.center.y - half * (s + c)};
}

cv::Point2f transformPoint(const cv::Matx23f& m, cv::Point2f p)
{
    return {m(0, 0) * p.x + m(0, 1) * p.y + m(0, 2), m(1, 0) * p.x + m(1, 1) * p.y + m(1, 2)};
}

cv::Mat extractCrop(const cv::Mat& frame, const Roi& roi, int cropSize)
{
    cv::Mat crop;
    // WARP_INVERSE_MAP: the matrix maps output (crop) pixels to input (frame) pixels.
    cv::warpAffine(frame, crop, cv::Mat(cropToFrame(roi, cropSize)), {cropSize, cropSize},
                   cv::INTER_LINEAR | cv::WARP_INVERSE_MAP, cv::BORDER_CONSTANT, cv::Scalar::all(0));
    return crop;
}

std::vector<cv::Point2f> generateAnchors()
{
    std::vector<cv::Point2f> anchors;
    anchors.reserve(kNumAnchors);
    const int numLayers = static_cast<int>(std::size(kAnchorStrides));
    for (int layer = 0; layer < numLayers;)
    {
        const int stride = kAnchorStrides[layer];
        int sameStride = 0;
        while (layer + sameStride < numLayers && kAnchorStrides[layer + sameStride] == stride)
            ++sameStride;
        const int anchorsPerCell = 2 * sameStride;
        const int cells = (kDetectorInputSize + stride - 1) / stride;

        for (int y = 0; y < cells; ++y)
            for (int x = 0; x < cells; ++x)
                for (int i = 0; i < anchorsPerCell; ++i)
                    anchors.emplace_back((x + kAnchorOffset) / cells, (y + kAnchorOffset) / cells);
        layer += sameStride;
    }
    return anchors;
}

std::vector<Detection> decodeDetections(const float* rawBoxes, const float* rawScores,
                                        const std::vector<cv::Point2f>& anchors, float minScore)
{
    constexpr float kScale = static_cast<float>(kDetectorInputSize);
    std::vector<Detection> detections;
    for (std::size_t i = 0; i < anchors.size(); ++i)
    {
        const float score = sigmoid(std::clamp(rawScores[i], -kScoreClip, kScoreClip));
        if (score < minScore)
            continue;

        const float* r = rawBoxes + i * kDetectorValuesPerBox;
        const cv::Point2f& a = anchors[i];
        const float cx = r[0] / kScale + a.x, cy = r[1] / kScale + a.y;
        const float w = r[2] / kScale, h = r[3] / kScale;

        Detection d;
        d.box = {cx - w / 2.f, cy - h / 2.f, w, h};
        for (int k = 0; k < 4; ++k)
            d.keypoints[k] = {r[4 + 2 * k] / kScale + a.x, r[5 + 2 * k] / kScale + a.y};
        d.score = score;
        detections.push_back(d);
    }
    return detections;
}

std::vector<Detection> weightedNms(std::vector<Detection> detections, float iouThreshold)
{
    std::sort(detections.begin(), detections.end(),
              [](const Detection& a, const Detection& b) { return a.score > b.score; });

    std::vector<Detection> result;
    while (!detections.empty())
    {
        const Detection best = detections.front();
        std::vector<Detection> rest;
        float totalScore = 0.f;
        cv::Point2f topLeft, bottomRight;
        std::array<cv::Point2f, 4> keypoints{};

        // Average everything overlapping the best box (itself included), weighted by score.
        for (std::size_t i = 0; i < detections.size(); ++i)
        {
            const Detection& d = detections[i];
            if (i > 0 && iou(best.box, d.box) <= iouThreshold)
            {
                rest.push_back(d);
                continue;
            }
            totalScore += d.score;
            topLeft += d.score * d.box.tl();
            bottomRight += d.score * d.box.br();
            for (int k = 0; k < 4; ++k)
                keypoints[k] += d.score * d.keypoints[k];
        }

        Detection merged = best;
        if (totalScore > 0.f)
        {
            merged.box = cv::Rect2f(topLeft / totalScore, bottomRight / totalScore);
            for (int k = 0; k < 4; ++k)
                merged.keypoints[k] = keypoints[k] / totalScore;
        }
        result.push_back(merged);
        detections = std::move(rest);
    }
    return result;
}

int nearestCandidate(const std::vector<Candidate>& candidates, cv::Point2f from, float maxDistance)
{
    int nearest = -1;
    float best = maxDistance;
    for (std::size_t i = 0; i < candidates.size(); ++i)
    {
        const cv::Point2f d = candidates[i].roi.center - from;
        const float distance = std::hypot(d.x, d.y);
        if (distance <= best)
        {
            best = distance;
            nearest = static_cast<int>(i);
        }
    }
    return nearest;
}

int candidateAt(const std::vector<Candidate>& candidates, cv::Point2f point)
{
    int inside = -1, nearest = -1;
    float bestInside = std::numeric_limits<float>::max(), bestOverall = bestInside;
    for (std::size_t i = 0; i < candidates.size(); ++i)
    {
        const cv::Rect2f& box = candidates[i].box;
        const cv::Point2f d = box.tl() + cv::Point2f(box.width, box.height) * 0.5f - point;
        const float distance = std::hypot(d.x, d.y);
        if (box.contains(point) && distance < bestInside)
        {
            bestInside = distance;
            inside = static_cast<int>(i);
        }
        if (distance < bestOverall)
        {
            bestOverall = distance;
            nearest = static_cast<int>(i);
        }
    }
    return inside >= 0 ? inside : nearest;
}

void decodeLandmarks(const float* raw, const Roi& roi, cv::Size frame, Pose& pose)
{
    const cv::Matx23f toFrame = cropToFrame(roi, kLandmarkInputSize);
    const float invW = 1.f / frame.width, invH = 1.f / frame.height;
    auto normalized = [&](const float* p) {
        const cv::Point2f f = transformPoint(toFrame, {p[0], p[1]});
        return cv::Point2f(f.x * invW, f.y * invH);
    };

    for (int i = 0; i < kNumPoseLandmarks; ++i)
    {
        const float* p = raw + i * kLandmarkValuesPerPoint;
        Landmark& lm = pose.landmarks[i];
        const cv::Point2f xy = normalized(p);
        lm.x = xy.x;
        lm.y = xy.y;
        // z is in crop pixels like x; express it in the same units as the normalized x.
        lm.z = p[2] / kLandmarkInputSize * roi.size * invW;
        lm.visibility = sigmoid(p[3]);
        lm.presence = sigmoid(p[4]);
    }
    for (int i = 0; i < 2; ++i)
        pose.roiHint[i] = normalized(raw + (kNumPoseLandmarks + i) * kLandmarkValuesPerPoint);
}
}
