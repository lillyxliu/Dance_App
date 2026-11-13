#pragma once

#include "Pose.hpp"

#include <opencv2/core.hpp>

#include <array>
#include <vector>

// The geometry and tensor decoding around MediaPipe's BlazePose models, kept free of
// ONNX Runtime so it can be unit-tested. Values follow MediaPipe's pose_detection and
// pose_landmark graphs.
namespace blazepose
{
constexpr int kDetectorInputSize = 224;
constexpr int kLandmarkInputSize = 256;
constexpr int kNumAnchors = 2254;
constexpr int kDetectorValuesPerBox = 12; // box x, y, w, h, then 4 keypoints (x, y)
constexpr int kLandmarkModelPoints = 39;  // 33 pose landmarks + 6 auxiliary
constexpr int kLandmarkValuesPerPoint = 5; // x, y, z, visibility, presence
constexpr float kMinDetectionScore = 0.5f;
constexpr float kNmsIouThreshold = 0.3f;
constexpr float kRoiScale = 1.25f;

// A square, rotated region of the frame that gets resampled into a model input.
// Center and size are in frame pixels; rotation is in radians, clockwise on screen.
struct Roi
{
    cv::Point2f center;
    float size = 0.f;
    float rotation = 0.f;
};

// The whole frame letterboxed into a square (padding split evenly on both sides).
Roi fullFrameRoi(cv::Size frame);

// MediaPipe's alignment: centered on `center`, rotated so `scalePoint` points straight up,
// sized 2 * |scalePoint - center| and then enlarged by kRoiScale.
Roi alignedRoi(cv::Point2f center, cv::Point2f scalePoint);

// Maps crop pixels (0..cropSize) to frame pixels.
cv::Matx23f cropToFrame(const Roi& roi, int cropSize);
cv::Point2f transformPoint(const cv::Matx23f& m, cv::Point2f p);

// Resamples `roi` from `frame` into a cropSize x cropSize image (black outside the frame).
cv::Mat extractCrop(const cv::Mat& frame, const Roi& roi, int cropSize);

// SSD anchor centers in normalized detector-input coordinates (anchor sizes are fixed at 1).
std::vector<cv::Point2f> generateAnchors();

// A person found by the detector, in normalized detector-input coordinates.
// Keypoint 0 = mid-hip, 1 = a point setting full-body size and rotation,
// 2 = mid-shoulder, 3 = a point setting upper-body size.
struct Detection
{
    cv::Rect2f box;
    std::array<cv::Point2f, 4> keypoints;
    float score = 0.f;
};

// rawBoxes holds kNumAnchors * kDetectorValuesPerBox floats, rawScores kNumAnchors logits.
std::vector<Detection> decodeDetections(const float* rawBoxes, const float* rawScores,
                                        const std::vector<cv::Point2f>& anchors,
                                        float minScore = kMinDetectionScore);

// Merges overlapping detections into score-weighted averages, best first.
std::vector<Detection> weightedNms(std::vector<Detection> detections, float iouThreshold = kNmsIouThreshold);

// A person the detector found, in frame pixels.
struct Candidate
{
    cv::Rect2f box;
    Roi roi; // where to run the landmark model; its center is the mid-hip
};

// The candidate whose mid-hip is nearest `from` and within `maxDistance` pixels of it, or -1 if there isn't one.
// Following a dancer means staying with whoever is nearest where they were, not whoever is most confident.
int nearestCandidate(const std::vector<Candidate>& candidates, cv::Point2f from, float maxDistance);

// The candidate meant by a click at `point`: of those whose box holds it, the one whose box center is
// nearest (so a click on a head picks that dancer, not a neighbor's hips); if no box does, the nearest
// box center. -1 if there are no candidates.
int candidateAt(const std::vector<Candidate>& candidates, cv::Point2f point);

// Fills a Pose from the landmark model's raw output (kLandmarkModelPoints * 5 floats,
// in crop pixels) for the crop taken at `roi`. Also sets roiHint for tracking.
void decodeLandmarks(const float* raw, const Roi& roi, cv::Size frame, Pose& pose);

float sigmoid(float x);
}
