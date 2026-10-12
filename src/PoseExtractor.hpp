#pragma once

#include "Pose.hpp"
#include "PoseEstimator.hpp"

#include <atomic>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

class PoseCache;

// Finds poses for a list of video frames on a background thread, so the UI stays responsive.
// It decodes the video with its own capture, so it never disturbs the player.
class PoseExtractor
{
public:
    explicit PoseExtractor(std::filesystem::path modelsDir);
    ~PoseExtractor();

    // Starts a job for `frames` (sorted ascending), stopping any job already running.
    void start(const std::string& videoPath, std::vector<int> frames);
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
