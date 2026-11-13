#pragma once

#include "Pose.hpp"

#include <opencv2/core.hpp>

#include <filesystem>
#include <memory>
#include <optional>
#include <string>

// Follows one dancer through consecutive frames (see PoseEstimator::track). Start a new one for each
// run of frames, and for a run going the other way.
struct TrackState
{
    Pose last;                       // the dancer's latest pose found, however long ago
    int lostFrames = 0;              // frames since `last` was found (0 when it's from the previous frame)
    std::optional<cv::Point2f> pick; // normalized: with no `last` yet, follow the person here, not the most confident
};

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

    // Finds the dancer `state` is following in the next frame of a run, and updates `state`. It looks
    // where they were (running only the landmark model, which is also faster than a full detection); if
    // they're not there it detects everyone and takes the person nearest to where they were, so a group
    // doesn't make it jump between dancers. With nobody followed yet it takes `state.pick` or, failing
    // that, the most confident person. The pose isn't `detected` when the dancer can't be found.
    // May throw Ort::Exception.
    Pose track(const cv::Mat& bgr, TrackState& state);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
