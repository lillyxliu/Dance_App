#pragma once

#include "Mp4Writer.hpp"

#include <SFML/Graphics.hpp>

#include <string>
#include <vector>

class VideoPlayer;

// Records the panes the app draws (the video, and the mask beside it in split view) into an MP4, side
// by side. It adds one frame per video frame shown: nothing while paused, and frames that playback
// skipped (when the app falls behind) repeat the frame shown, so a recording keeps the video's timing.
class ScreenRecorder
{
public:
    // `paneGap`: pixels of black between the panes in the recording.
    explicit ScreenRecorder(int paneGap) : paneGap_(paneGap) {}

    // Records into `path` from the next capture(), when the size of the panes is known.
    void start(std::string path) { pendingPath_ = std::move(path); }
    void stop();
    bool isRecording() const { return !pendingPath_.empty() || writer_.state() == Mp4Writer::State::Recording; }
    const Mp4Writer& writer() const { return writer_; }

    // Call once per app frame after drawing the panes (window coordinates) and before ImGui renders,
    // so the UI stays out of the recording. Returns false if a recording was due to start and its
    // file couldn't be created.
    bool capture(const sf::RenderWindow& window, const std::vector<sf::FloatRect>& panes, const VideoPlayer& player);

private:
    // What's drawn so far in `panes`, side by side, as one BGR image.
    cv::Mat grabPanes(const sf::RenderWindow& window, const std::vector<sf::FloatRect>& panes);

    int paneGap_;
    Mp4Writer writer_;
    sf::Texture grab_; // the window's contents, copied back from the GPU
    std::string pendingPath_;
    int lastFrame_ = -1;    // video frame of the last recorded image
    int lastSeekCount_ = 0; // the player's seek count when last captured
};
