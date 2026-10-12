#pragma once

#include "Pose.hpp"

#include <opencv2/core.hpp>

#include <filesystem>
#include <memory>
#include <string>

// Runs MediaPipe's BlazePose (person detector + full-body landmark model) with ONNX Runtime.
// Not thread-safe: use one instance per thread.
class PoseEstimator
{
public:
    PoseEstimator();
    ~PoseEstimator();
    PoseEstimator(const PoseEstimator&) = delete;
    PoseEstimator& operator=(const PoseEstimator&) = delete;

    // Loads pose_detection.onnx and pose_landmark_full.onnx from modelsDir.
    bool load(const std::filesystem::path& modelsDir, std::string& error);
    bool isLoaded() const;

    // Finds the dancer in a BGR frame. When the detector finds nobody, `previous` (a recent
    // pose of the same dancer) is used to look again where they were. May throw Ort::Exception.
    Pose estimate(const cv::Mat& bgr, const Pose* previous = nullptr);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
