#include "ScreenRecorder.hpp"

#include "VideoPlayer.hpp"

#include <opencv2/imgproc.hpp>

#include <cmath>
#include <cstdint>
#include <utility>

void ScreenRecorder::stop()
{
    pendingPath_.clear();
    writer_.stop();
}

bool ScreenRecorder::capture(const sf::RenderWindow& window, const std::vector<sf::FloatRect>& panes,
                             const VideoPlayer& player)
{
    const int frame = player.currentFrame();
    if (!pendingPath_.empty())
    {
        const std::string path = std::exchange(pendingPath_, {});
        cv::Mat first = grabPanes(window, panes);
        if (first.empty() || !writer_.start(path, first.size(), player.fps()))
            return false;
        writer_.write(std::move(first));
        lastFrame_ = frame;
        lastSeekCount_ = player.seekCount();
        return true;
    }
    if (writer_.state() != Mp4Writer::State::Recording)
        return true;

    // Playing on adds every frame since the last one recorded, repeating this one for any the app
    // was too slow to show. A seek or step adds just the frame it lands on; pauses add nothing.
    const bool jumped = player.seekCount() != lastSeekCount_;
    lastSeekCount_ = player.seekCount();
    if (frame == lastFrame_)
        return true;
    writer_.write(grabPanes(window, panes), !jumped && frame > lastFrame_ ? frame - lastFrame_ : 1);
    lastFrame_ = frame;
    return true;
}

cv::Mat ScreenRecorder::grabPanes(const sf::RenderWindow& window, const std::vector<sf::FloatRect>& panes)
{
    if (panes.empty() || (grab_.getSize() != window.getSize() && !grab_.resize(window.getSize())))
        return {};
    grab_.update(window); // copies the back buffer: what's been drawn this frame
    const sf::Image image = grab_.copyToImage();
    const cv::Mat rgba(static_cast<int>(image.getSize().y), static_cast<int>(image.getSize().x), CV_8UC4,
                       const_cast<std::uint8_t*>(image.getPixelsPtr()));

    std::vector<cv::Mat> parts;
    for (const sf::FloatRect& pane : panes)
    {
        const cv::Rect rect = cv::Rect(static_cast<int>(std::lround(pane.position.x)),
                                       static_cast<int>(std::lround(pane.position.y)),
                                       static_cast<int>(std::lround(pane.size.x)),
                                       static_cast<int>(std::lround(pane.size.y))) &
                              cv::Rect(0, 0, rgba.cols, rgba.rows);
        if (rect.empty())
            return {};
        cv::Mat bgr;
        cv::cvtColor(rgba(rect), bgr, cv::COLOR_RGBA2BGR);
        if (!parts.empty())
        {
            // The panes are the same size on screen, but rounding can leave them a pixel apart.
            const int rows = parts.front().rows;
            if (bgr.rows != rows)
                cv::resize(bgr, bgr, {bgr.cols, rows});
            parts.emplace_back(rows, paneGap_, CV_8UC3, cv::Scalar::all(0));
        }
        parts.push_back(std::move(bgr));
    }
    cv::Mat out;
    cv::hconcat(parts, out);
    return out;
}
