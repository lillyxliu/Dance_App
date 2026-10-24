#pragma once

#include <opencv2/core.hpp>
#include <opencv2/videoio.hpp>

#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

// Writes frames to an MP4 file (H.264) on a background thread, so encoding never stalls the UI.
class Mp4Writer
{
public:
    enum class State
    {
        Idle,
        Recording,
        Saving // stopped, still writing the frames it was given
    };

    // Finishes writing the current file, if any.
    ~Mp4Writer();

    // Starts a file of `size` frames (rounded down to even sizes, which H.264 needs) at `fps`, once
    // any previous file has finished saving. Returns false if the file can't be created.
    bool start(const std::string& path, cv::Size size, double fps);
    // Adds a BGR frame `copies` times in a row. A frame of another size is scaled to fit, centered on
    // black. It's encoded later on the background thread, so don't modify `bgr` afterwards.
    void write(cv::Mat bgr, int copies = 1);
    // Ends the file. The frames already given are still written; state() is Idle once it's saved.
    void stop();

    State state() const { return state_; }
    const std::string& path() const { return path_; } // the current or last file; empty if none
    int frameCount() const { return frameCount_; }    // frames in the current or last file, copies included
    double fps() const { return fps_; }

private:
    void run();

    cv::VideoWriter writer_; // only the worker touches it while a file is open
    cv::Size size_;
    double fps_ = 30.0;
    std::string path_;
    int frameCount_ = 0;
    std::atomic<State> state_{State::Idle};

    std::mutex mutex_; // guards queue_ and finishing_
    std::condition_variable changed_;
    std::deque<std::pair<cv::Mat, int>> queue_; // frames waiting to be written, with their copy counts
    bool finishing_ = false;

    std::jthread worker_; // declared last so it finishes and joins before the rest is destroyed
};
