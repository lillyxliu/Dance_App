#pragma once

// Saves dancer cutouts (see Cutout.hpp) as transparent PNG files: one per keyframe that has a pose with a
// mask. writeCutoutPngs does the work on the calling thread (the web server uses it as is);
// CutoutExporter runs it in the background for the desktop app.

#include "Pose.hpp"

#include <atomic>
#include <filesystem>
#include <functional>
#include <mutex>
#include <stop_token>
#include <string>
#include <thread>
#include <vector>

struct CutoutFrame
{
    int frame = 0;    // video frame index
    Pose pose;        // found on that frame; needs its mask
    std::string name; // file name without the .png
};

// Reads each frame from the video, cuts the dancer out and writes `folder`/`name`.png (the folder is
// created if needed). `frames` should be in frame order. Frames without a usable mask are skipped.
// Returns the files written. If it stops early (stop requested, unreadable video, unwritable folder)
// `error` says why; files written before that are kept and returned. `onProgress(done, total)` is
// called after each frame.
std::vector<std::filesystem::path> writeCutoutPngs(const std::string& videoPath, const std::vector<CutoutFrame>& frames,
                                                   const std::filesystem::path& folder, std::string& error,
                                                   std::stop_token stop = {},
                                                   const std::function<void(int, int)>& onProgress = {});

class CutoutExporter
{
public:
    ~CutoutExporter() { cancel(); }

    // Starts writing in the background, stopping any job already running.
    void start(const std::string& videoPath, std::vector<CutoutFrame> frames, std::filesystem::path folder);
    void cancel();

    bool isRunning() const { return running_; }
    int done() const { return done_; }
    int total() const { return total_; }
    // The last job's results: the folder, how many files were written, and why it stopped early (or empty).
    const std::filesystem::path& folder() const { return folder_; }
    int written() const;
    std::string error() const;

private:
    std::filesystem::path folder_;
    std::atomic<bool> running_{false};
    std::atomic<int> done_{0};
    std::atomic<int> total_{0};
    mutable std::mutex mutex_; // guards written_ and error_
    int written_ = 0;
    std::string error_;
    std::jthread worker_; // declared last so it stops and joins before the rest is destroyed
};
