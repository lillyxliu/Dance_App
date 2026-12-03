#pragma once

#include "Pose.hpp"
#include "PoseEstimator.hpp"
#include "TimeFormat.hpp"

#include <opencv2/videoio.hpp>

#include <atomic>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

class PoseCache;

// Which dancer to follow: the person at `point` (normalized to the frame) on video frame `frame`.
struct TrackSeed
{
    int frame = 0;
    cv::Point2f point;
};

// Finds poses for a list of video frames on a background thread, so the UI stays responsive.
// It decodes the video with its own capture, so it never disturbs the player.
class PoseExtractor
{
public:
    explicit PoseExtractor(std::filesystem::path modelsDir);
    ~PoseExtractor();

    // Starts a job for `frames` (sorted ascending), stopping any job already running.
    void start(const std::string& videoPath, std::vector<int> frames);
    // Starts a job that follows one dancer through every frame of `span`, stopping any job already running.
    // `seeds` are the dancers clicked on, each at some frame. From each seed on, the person picked there
    // is followed (forward) until the next seed, which starts over with whoever was picked at it; that's
    // how tracking is put back on the right dancer after two people cross. Frames before the first seed
    // are followed backward from it. With no seeds, the most confident person at the start is followed.
    // To redo only part of the video, pass a `span` that starts at a seed (e.g. a new seed to the frame
    // before the next one): frames outside `span` are left alone.
    // Every frame gets a pose (`tracked`, and not `detected` where the dancer was lost), but only the
    // frames in `keyframes` (sorted) keep their mask: one for every frame would take a lot of memory.
    void startTracking(const std::string& videoPath, FrameSpan span, std::vector<TrackSeed> seeds,
                       std::vector<int> keyframes);
    // Stops the job; poses found so far are still handed out by drainResults().
    void cancel();
    // Stops the job and drops its results (e.g. when a different video is loaded).
    void reset();

    bool isRunning() const { return running_; }
    int done() const { return done_; }
    int total() const { return total_; }

    // Moves finished poses into the cache. Call once per UI frame.
    void drainResults(PoseCache& cache);
    // Why the last job failed (models missing, video unreadable...), or empty.
    std::string error() const;

private:
    void run(std::stop_token stop, std::string videoPath, std::vector<int> frames);
    void runTracking(std::stop_token stop, std::string videoPath, FrameSpan span, std::vector<TrackSeed> seeds,
                     std::vector<int> keyframes);
    // Loads the models and opens the video for a job. Reports why and returns false if it can't.
    bool prepare(const std::string& videoPath, cv::VideoCapture& capture);
    void fail(std::string message);

    std::filesystem::path modelsDir_;
    PoseEstimator estimator_; // only touched by the worker thread

    std::atomic<bool> running_{false};
    std::atomic<int> done_{0};
    std::atomic<int> total_{0};

    mutable std::mutex mutex_; // guards results_ and error_
    std::vector<std::pair<int, Pose>> results_;
    std::string error_;

    std::jthread worker_; // declared last so it stops and joins before the rest is destroyed
};
