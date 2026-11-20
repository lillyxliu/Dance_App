#pragma once

#include <SFML/Graphics/Texture.hpp>
#include <opencv2/videoio.hpp>

#include <string>

// Decodes a video file with OpenCV and keeps the current frame in an SFML texture.
// Playback is driven by update(dt): the player advances to whichever frame
// matches the current playback time, so it stays in sync regardless of the app's framerate.
class VideoPlayer
{
public:
    bool open(const std::string& path);
    void close();

    // Advance playback by dt seconds (no-op while paused).
    void update(float dt);

    void play();
    void pause();
    void togglePlay();
    void seek(double seconds);
    // Pause and move by n frames (negative = backwards).
    void stepFrames(int n);

    bool isOpen() const { return capture_.isOpened(); }
    bool isPlaying() const { return playing_; }
    bool isLooping() const { return looping_; }
    void setLooping(bool loop) { looping_ = loop; }

    double currentTime() const { return currentTime_; }
    double duration() const { return frameCount_ / fps_; }
    double fps() const { return fps_; }
    int currentFrame() const { return currentFrame_; }
    int frameCount() const { return frameCount_; }
    // Counts jumps: seeks, frame steps and loop restarts. While it stays the same, the frame shown
    // has only moved by playing.
    int seekCount() const { return seekCount_; }
    const std::string& path() const { return path_; }

    const sf::Texture& texture() const { return texture_; }
    // The frame in the texture, as decoded (BGR). Empty before the first frame.
    const cv::Mat& frameBgr() const { return frameBgr_; }
    sf::Vector2u frameSize() const { return texture_.getSize(); }

private:
    // Decode the next frame into the texture. Returns false at end of stream.
    bool readNextFrame();
    // Jump the decoder so the next readNextFrame() returns frame `index`.
    void seekToFrame(int index);
    // Put frame `index` in the texture, decoding forward when close and seeking otherwise.
    void showFrame(int index);

    cv::VideoCapture capture_;
    cv::Mat frameBgr_;
    cv::Mat frameRgba_;
    sf::Texture texture_;

    std::string path_;
    double fps_ = 30.0;
    int frameCount_ = 0;
    int currentFrame_ = -1; // index of the frame currently in the texture
    int seekCount_ = 0;
    double currentTime_ = 0.0;
    bool playing_ = false;
    bool looping_ = false;
};
