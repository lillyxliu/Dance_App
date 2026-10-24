// Tests for the background MP4 writer: every frame (and copy) reaches the file in order, at an even
// size, frames of another size are fitted in, and stopping or destroying the writer saves the file.
#include "Mp4Writer.hpp"

#include <opencv2/videoio.hpp>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

namespace
{
int failures = 0;

void check(bool condition, const char* what, int line)
{
    if (!condition)
    {
        std::printf("FAIL (line %d): %s\n", line, what);
        ++failures;
    }
}
#define CHECK(cond) check((cond), #cond, __LINE__)

cv::Mat solid(cv::Size size, cv::Scalar bgr)
{
    return {size, CV_8UC3, bgr};
}

// H.264 is lossy, so colors come back close, not exact.
bool near(const cv::Vec3b& pixel, cv::Scalar bgr)
{
    for (int c = 0; c < 3; ++c)
        if (std::abs(pixel[c] - static_cast<int>(bgr[c])) > 24)
            return false;
    return true;
}

bool waitUntilSaved(const Mp4Writer& writer)
{
    for (int i = 0; i < 500 && writer.state() != Mp4Writer::State::Idle; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    return writer.state() == Mp4Writer::State::Idle;
}

std::vector<cv::Mat> readFrames(const std::string& path)
{
    std::vector<cv::Mat> frames;
    cv::VideoCapture video(path, cv::CAP_FFMPEG);
    for (cv::Mat frame; video.read(frame);)
        frames.push_back(frame.clone());
    return frames;
}
}

int main()
{
    const std::filesystem::path dir = std::filesystem::temp_directory_path();
    const std::string path = (dir / "Mp4WriterTests.mp4").string();
    const cv::Scalar red(0, 0, 255), green(0, 255, 0), white(255, 255, 255), black(0, 0, 0);
    const cv::Size odd(101, 61);

    // ---- A recording: copies, a frame of another size, and writes outside the recording ----
    {
        Mp4Writer writer;
        CHECK(writer.state() == Mp4Writer::State::Idle);
        writer.write(solid(odd, red)); // not recording yet: ignored
        CHECK(writer.frameCount() == 0);

        CHECK(writer.start(path, odd, 30.0));
        CHECK(writer.state() == Mp4Writer::State::Recording);
        writer.write(solid(odd, red));
        writer.write(solid(odd, green), 3);
        writer.write(solid({50, 60}, white)); // half as wide: centered between black bars
        CHECK(writer.frameCount() == 5);
        writer.stop();
        CHECK(writer.state() != Mp4Writer::State::Recording);
        writer.write(solid(odd, red)); // stopped: ignored
        CHECK(writer.frameCount() == 5);
        CHECK(waitUntilSaved(writer));
        CHECK(writer.path() == path);

        cv::VideoCapture video(path, cv::CAP_FFMPEG);
        CHECK(video.isOpened());
        CHECK(video.get(cv::CAP_PROP_FRAME_WIDTH) == 100 && video.get(cv::CAP_PROP_FRAME_HEIGHT) == 60);
        CHECK(std::abs(video.get(cv::CAP_PROP_FPS) - 30.0) < 0.01);
        video.release();

        const std::vector<cv::Mat> frames = readFrames(path);
        CHECK(frames.size() == 5);
        if (frames.size() == 5)
        {
            CHECK(near(frames[0].at<cv::Vec3b>(30, 50), red));
            for (int i = 1; i <= 3; ++i)
                CHECK(near(frames[i].at<cv::Vec3b>(30, 50), green));
            CHECK(near(frames[4].at<cv::Vec3b>(30, 50), white));
            CHECK(near(frames[4].at<cv::Vec3b>(30, 5), black));
            CHECK(near(frames[4].at<cv::Vec3b>(30, 94), black));
        }

        // A file that can't be created fails cleanly and forgets the last one.
        CHECK(!writer.start((dir / "no-such-folder" / "x.mp4").string(), odd, 30.0));
        CHECK(writer.state() == Mp4Writer::State::Idle && writer.path().empty());
    }

    // ---- Destroying the writer mid-recording still saves everything given to it ----
    {
        Mp4Writer writer;
        CHECK(writer.start(path, {64, 48}, 25.0));
        writer.write(solid({64, 48}, green), 2);
    }
    CHECK(readFrames(path).size() == 2);

    std::filesystem::remove(path);
    if (failures == 0)
        std::printf("All MP4 writer tests passed\n");
    return failures == 0 ? 0 : 1;
}
