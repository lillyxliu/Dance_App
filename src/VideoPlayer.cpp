#include "VideoPlayer.hpp"

#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cmath>

namespace
{
// Targets further ahead than this are reached by seeking instead of decoding every frame.
constexpr int kMaxFramesToSkip = 15;
}

bool VideoPlayer::open(const std::string& path)
{
    close();

    if (!capture_.open(path, cv::CAP_FFMPEG))
        return false;

    fps_ = capture_.get(cv::CAP_PROP_FPS);
    if (fps_ <= 0.0 || !std::isfinite(fps_))
        fps_ = 30.0;
    frameCount_ = static_cast<int>(capture_.get(cv::CAP_PROP_FRAME_COUNT));

    // Show the first frame right away so the user sees the video before pressing play.
    if (!readNextFrame())
    {
        close();
        return false;
    }

    path_ = path;
    return true;
}

void VideoPlayer::close()
{
    capture_.release();
    path_.clear();
    frameCount_ = 0;
    currentFrame_ = -1;
    currentTime_ = 0.0;
    playing_ = false;
}

void VideoPlayer::update(float dt)
{
    if (!isOpen() || !playing_)
        return;

    currentTime_ += dt;
    if (currentTime_ >= duration())
    {
        if (looping_)
        {
            seek(0.0);
            return;
        }
        currentTime_ = duration();
        playing_ = false;
    }

    showFrame(frameForTime(currentTime_));
}

void VideoPlayer::play()
{
    if (!isOpen())
        return;
    if (currentTime_ >= duration())
        seek(0.0);
    playing_ = true;
}

void VideoPlayer::pause()
{
    playing_ = false;
}

void VideoPlayer::togglePlay()
{
    playing_ ? pause() : play();
}

void VideoPlayer::seek(double seconds)
{
    if (!isOpen())
        return;
    currentTime_ = std::clamp(seconds, 0.0, duration());
    showFrame(frameForTime(currentTime_));
}

void VideoPlayer::stepFrames(int n)
{
    if (!isOpen())
        return;
    pause();
    const int frame = std::clamp(currentFrame_ + n, 0, frameCount_ - 1);
    currentTime_ = frame / fps_;
    showFrame(frame);
}

bool VideoPlayer::readNextFrame()
{
    if (!capture_.read(frameBgr_) || frameBgr_.empty())
        return false;
    ++currentFrame_;

    cv::cvtColor(frameBgr_, frameRgba_, cv::COLOR_BGR2RGBA);
    const sf::Vector2u size(static_cast<unsigned>(frameRgba_.cols), static_cast<unsigned>(frameRgba_.rows));
    if (texture_.getSize() != size && !texture_.resize(size))
        return false;
    texture_.update(frameRgba_.data);
    return true;
}

void VideoPlayer::showFrame(int index)
{
    if (index == currentFrame_)
        return;
    if (index < currentFrame_ || index - currentFrame_ > kMaxFramesToSkip)
        seekToFrame(index);

    // Skip (grab without converting) the frames in between, then show the target.
    while (currentFrame_ < index - 1 && capture_.grab())
        ++currentFrame_;
    if (!readNextFrame())
        playing_ = false; // stream ended earlier than the reported frame count
}

int VideoPlayer::frameForTime(double seconds) const
{
    // The small epsilon keeps frame / fps from rounding down to the previous frame.
    return std::clamp(static_cast<int>(seconds * fps_ + 1e-6), 0, std::max(frameCount_ - 1, 0));
}

void VideoPlayer::seekToFrame(int index)
{
    capture_.set(cv::CAP_PROP_POS_FRAMES, index);
    currentFrame_ = index - 1;
}
