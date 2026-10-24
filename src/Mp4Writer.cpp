#include "Mp4Writer.hpp"

#include <opencv2/imgproc.hpp>

#include <algorithm>

namespace
{
// About a second of video. When encoding falls this far behind, write() waits for it.
constexpr std::size_t kMaxQueuedFrames = 30;

// `frame` at exactly `size`: cropped if it's only over by the rounding to even sizes, otherwise
// scaled to fit (keeping its aspect ratio) and centered on black.
cv::Mat fitTo(const cv::Mat& frame, cv::Size size)
{
    const cv::Size over(frame.cols - size.width, frame.rows - size.height);
    if (over.width >= 0 && over.width <= 1 && over.height >= 0 && over.height <= 1)
        return frame(cv::Rect({0, 0}, size));

    const double scale = std::min(static_cast<double>(size.width) / frame.cols,
                                  static_cast<double>(size.height) / frame.rows);
    const cv::Size scaled(std::clamp(cvRound(frame.cols * scale), 1, size.width),
                          std::clamp(cvRound(frame.rows * scale), 1, size.height));
    cv::Mat fitted(size, frame.type(), cv::Scalar::all(0));
    const cv::Rect target({(size.width - scaled.width) / 2, (size.height - scaled.height) / 2}, scaled);
    cv::Mat targetPixels = fitted(target);
    cv::resize(frame, targetPixels, scaled, 0, 0, scale < 1.0 ? cv::INTER_AREA : cv::INTER_LINEAR);
    return fitted;
}
}

Mp4Writer::~Mp4Writer()
{
    stop();
}

bool Mp4Writer::start(const std::string& path, cv::Size size, double fps)
{
    stop();
    if (worker_.joinable())
        worker_.join(); // the previous file is still being saved

    path_.clear();
    frameCount_ = 0;
    size_ = {size.width / 2 * 2, size.height / 2 * 2};
    if (size_.width <= 0 || size_.height <= 0 || fps <= 0.0)
        return false;
    // H.264 plays almost anywhere (browsers, phones); MPEG-4 Part 2 is the fallback for FFmpeg
    // builds without an H.264 encoder.
    if (!writer_.open(path, cv::CAP_FFMPEG, cv::VideoWriter::fourcc('a', 'v', 'c', '1'), fps, size_) &&
        !writer_.open(path, cv::CAP_FFMPEG, cv::VideoWriter::fourcc('m', 'p', '4', 'v'), fps, size_))
        return false;

    path_ = path;
    fps_ = fps;
    queue_.clear();
    finishing_ = false;
    state_ = State::Recording;
    worker_ = std::jthread([this] { run(); });
    return true;
}

void Mp4Writer::write(cv::Mat bgr, int copies)
{
    if (state_ != State::Recording || bgr.empty() || copies < 1)
        return;
    std::unique_lock lock(mutex_);
    // Wait for room rather than drop the frame: if encoding can't keep up, the app slows down, but
    // the file stays complete.
    changed_.wait(lock, [&] { return queue_.size() < kMaxQueuedFrames; });
    queue_.emplace_back(std::move(bgr), copies);
    frameCount_ += copies;
    lock.unlock();
    changed_.notify_all();
}

void Mp4Writer::stop()
{
    if (state_ != State::Recording)
        return;
    state_ = State::Saving;
    {
        const std::lock_guard lock(mutex_);
        finishing_ = true;
    }
    changed_.notify_all();
}

void Mp4Writer::run()
{
    for (;;)
    {
        std::pair<cv::Mat, int> item;
        {
            std::unique_lock lock(mutex_);
            changed_.wait(lock, [&] { return !queue_.empty() || finishing_; });
            if (queue_.empty())
                break; // stopped, and every frame is written
            item = std::move(queue_.front());
            queue_.pop_front();
        }
        changed_.notify_all(); // write() may be waiting for room

        const cv::Mat frame = fitTo(item.first, size_);
        for (int i = 0; i < item.second; ++i)
            writer_.write(frame);
    }
    writer_.release();
    state_ = State::Idle;
}
