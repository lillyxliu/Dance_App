// Tests for the headless exporter (the web server's renderer): it renders every frame of a video to an
// MP4 with the skeleton and the split-view mask, and a cancelled export leaves no file. Unlike
// VideoExporterTests, this needs no SFML, OpenGL or display.
#include "headless/HeadlessExporter.hpp"

#include "Cutout.hpp"
#include "CutoutExporter.hpp"
#include "Mp4Writer.hpp"

#include <opencv2/imgcodecs.hpp>
#include <opencv2/videoio.hpp>

#include <atomic>
#include <chrono>
#include <cstdio>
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

constexpr int kFrames = 20;
constexpr double kFps = 10.0;
const cv::Size kSize(64, 48);
constexpr int kGap = 8;
constexpr int kGray = 100; // the source video: every frame this gray

bool isGray(const cv::Vec3b& pixel)
{
    for (int c = 0; c < 3; ++c)
        if (std::abs(pixel[c] - kGray) > 24)
            return false;
    return true;
}

bool isBlack(const cv::Vec3b& pixel)
{
    for (int c = 0; c < 3; ++c)
        if (pixel[c] > 24)
            return false;
    return true;
}

std::vector<cv::Mat> readFrames(const std::string& path)
{
    std::vector<cv::Mat> frames;
    cv::VideoCapture video(path, cv::CAP_FFMPEG);
    for (cv::Mat frame; video.read(frame);)
        frames.push_back(frame.clone());
    return frames;
}

bool makeSourceVideo(const std::string& path)
{
    Mp4Writer writer;
    if (!writer.start(path, kSize, kFps))
        return false;
    writer.write(cv::Mat(kSize, CV_8UC3, cv::Scalar::all(kGray)), kFrames);
    writer.stop();
    for (int i = 0; i < 500 && writer.state() != Mp4Writer::State::Idle; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    return writer.state() == Mp4Writer::State::Idle;
}

// A dancer over the middle of the frame, with a mask covering all of it.
Pose makePose()
{
    Pose pose;
    pose.detected = true;
    for (Landmark& lm : pose.landmarks)
        lm = {0.5f, 0.5f, 0.f, 1.f, 1.f};
    pose.landmarks[LeftShoulder].x = pose.landmarks[LeftHip].x = 0.4f;
    pose.landmarks[RightShoulder].x = pose.landmarks[RightHip].x = 0.6f;
    pose.landmarks[LeftShoulder].y = pose.landmarks[RightShoulder].y = 0.3f;
    pose.landmarks[LeftHip].y = pose.landmarks[RightHip].y = 0.6f;
    pose.mask = cv::Mat(256, 256, CV_8U, cv::Scalar(255));
    pose.maskToFrame = cv::Matx23f(1.f / 256.f, 0.f, 0.f, 0.f, 1.f / 256.f, 0.f);
    return pose;
}
}

int main()
{
    const std::filesystem::path dir = std::filesystem::temp_directory_path();
    const std::string source = (dir / "HeadlessExporterTests-source.mp4").string();
    const std::string out = (dir / "HeadlessExporterTests-out.mp4").string();
    CHECK(makeSourceVideo(source));

    BeatTimeline beats; // 120 BPM from 0: a keyframe every 5 frames at 10 fps
    beats.reset(kFrames / kFps);
    PoseCache poses;
    poses.insert(5, makePose());

    // ---- Skeleton only: every frame, the video's size, joints drawn where a pose was found ----
    {
        std::filesystem::remove(out);
        int lastDone = 0, finishingCalls = 0, framesAtFinishing = -1;
        const headless::ExportResult r = headless::exportVideo(
            source, out, {}, beats, poses, nullptr, [&](int done, int) { lastDone = done; },
            [&] {
                ++finishingCalls;
                framesAtFinishing = lastDone;
            });
        CHECK(r.ok && r.error.empty() && r.frames == kFrames);
        CHECK(finishingCalls == 1 && framesAtFinishing == kFrames); // once, after the last frame
        const std::vector<cv::Mat> frames = readFrames(out);
        CHECK(frames.size() == kFrames);
        if (frames.size() == kFrames)
        {
            CHECK(frames[0].size() == kSize);
            CHECK(isGray(frames[0].at<cv::Vec3b>(24, 32)));
            CHECK(!isGray(frames[5].at<cv::Vec3b>(24, 32))); // the joints sit at the middle of the frame
            CHECK(isGray(frames[6].at<cv::Vec3b>(24, 32)));
        }
    }

    // ---- Split view: the video, a gap, and the mask alone, which only shows on the pose's own frame ----
    {
        headless::ExportOptions options;
        options.skeleton = false;
        options.split = true;
        const headless::ExportResult r = headless::exportVideo(source, out, options, beats, poses);
        CHECK(r.ok && r.frames == kFrames);
        const std::vector<cv::Mat> frames = readFrames(out);
        CHECK(frames.size() == kFrames);
        if (frames.size() == kFrames)
        {
            CHECK(frames[0].cols == kSize.width * 2 + kGap && frames[0].rows == kSize.height);
            const int maskX = kSize.width + kGap + 32;
            CHECK(isGray(frames[5].at<cv::Vec3b>(24, 32)));
            CHECK(isBlack(frames[5].at<cv::Vec3b>(24, kSize.width + kGap / 2)));
            CHECK(!isBlack(frames[5].at<cv::Vec3b>(24, maskX)));
            CHECK(isBlack(frames[4].at<cv::Vec3b>(24, maskX)));
            CHECK(isBlack(frames[6].at<cv::Vec3b>(24, maskX)));
        }
    }

    // ---- Split view holding the mask: it stays up until the next keyframe (frame 10) ----
    {
        headless::ExportOptions options;
        options.skeleton = false;
        options.split = true;
        options.holdMask = true;
        const headless::ExportResult r = headless::exportVideo(source, out, options, beats, poses);
        CHECK(r.ok && r.frames == kFrames);
        const std::vector<cv::Mat> frames = readFrames(out);
        CHECK(frames.size() == kFrames);
        if (frames.size() == kFrames)
        {
            const int maskX = kSize.width + kGap + 32;
            CHECK(isBlack(frames[4].at<cv::Vec3b>(24, maskX)));
            for (int i = 5; i < 10; ++i)
                CHECK(!isBlack(frames[i].at<cv::Vec3b>(24, maskX)));
            CHECK(isBlack(frames[10].at<cv::Vec3b>(24, maskX))); // keyframe 10 has no pose
        }
    }

    // ---- Cutout split view: the dancer's own pixels (gray here), not the pink mask ----
    {
        headless::ExportOptions options;
        options.skeleton = false;
        options.split = true;
        options.cutout = true;
        const headless::ExportResult r = headless::exportVideo(source, out, options, beats, poses);
        CHECK(r.ok && r.frames == kFrames);
        const std::vector<cv::Mat> frames = readFrames(out);
        CHECK(frames.size() == kFrames);
        if (frames.size() == kFrames)
        {
            const int maskX = kSize.width + kGap + 32;
            CHECK(isGray(frames[5].at<cv::Vec3b>(24, maskX)));
            CHECK(isBlack(frames[4].at<cv::Vec3b>(24, maskX)));
            CHECK(isBlack(frames[6].at<cv::Vec3b>(24, maskX)));
        }

        options.holdMask = true; // held from the keyframe (frame 5) until the next one (frame 10)
        CHECK(headless::exportVideo(source, out, options, beats, poses).ok);
        const std::vector<cv::Mat> held = readFrames(out);
        CHECK(held.size() == kFrames);
        if (held.size() == kFrames)
        {
            const int maskX = kSize.width + kGap + 32;
            CHECK(isBlack(held[4].at<cv::Vec3b>(24, maskX)));
            for (int i = 5; i < 10; ++i)
                CHECK(isGray(held[i].at<cv::Vec3b>(24, maskX)));
            CHECK(isBlack(held[10].at<cv::Vec3b>(24, maskX)));
        }
    }

    // ---- makeCutout: cropped to the dancer, with the mask as alpha; drawCutout blends it back ----
    {
        cv::Mat frame(kSize, CV_8UC3, cv::Scalar(10, 200, 30));
        Pose pose = makePose();
        pose.mask = cv::Mat(256, 256, CV_8U, cv::Scalar(0));
        pose.mask(cv::Rect(0, 0, 128, 256)).setTo(255); // the dancer is the left half of the frame
        const auto cutout = makeCutout(frame, pose);
        CHECK(cutout.has_value());
        if (cutout)
        {
            CHECK(cutout->bgra.channels() == 4);
            CHECK(cutout->rect.x == 0.f && cutout->rect.width > 0.45f && cutout->rect.width < 0.7f);
            CHECK(cutout->bgra.at<cv::Vec4b>(24, 2) == cv::Vec4b(10, 200, 30, 255));
            CHECK(cutout->bgra.at<cv::Vec4b>(24, cutout->bgra.cols - 1)[3] == 0); // the margin is see-through

            cv::Mat canvas(kSize, CV_8UC3, cv::Scalar::all(0));
            drawCutout(canvas, *cutout, cv::Rect(0, 0, kSize.width, kSize.height));
            CHECK(canvas.at<cv::Vec3b>(24, 5) == cv::Vec3b(10, 200, 30));
            CHECK(canvas.at<cv::Vec3b>(24, 60) == cv::Vec3b(0, 0, 0));
        }
        Pose noMask = makePose();
        noMask.mask.release();
        CHECK(!makeCutout(frame, noMask).has_value());
    }

    // ---- writeCutoutPngs: one transparent PNG per keyframe pose, read from the video ----
    {
        const std::filesystem::path folder = dir / "HeadlessExporterTests-cutouts";
        std::filesystem::remove_all(folder);
        std::string error;
        const auto files = writeCutoutPngs(source, {{5, makePose(), "cutout-001"}}, folder, error);
        CHECK(error.empty() && files.size() == 1);
        if (files.size() == 1)
        {
            const cv::Mat png = cv::imread(files[0].string(), cv::IMREAD_UNCHANGED);
            CHECK(png.channels() == 4 && png.cols > 0);
            CHECK(files[0].filename() == "cutout-001.png");
        }
        std::filesystem::remove_all(folder);
    }

    // ---- Cancelling deletes the file and says so ----
    {
        std::filesystem::remove(out);
        std::atomic<bool> cancel{true};
        bool finished = false;
        const headless::ExportResult r =
            headless::exportVideo(source, out, {}, beats, poses, &cancel, {}, [&] { finished = true; });
        CHECK(!r.ok && r.error == "Cancelled");
        CHECK(!finished); // a cancelled export never gets to finishing
        CHECK(!std::filesystem::exists(out) && !std::filesystem::exists(out + ".video-only.mp4"));
    }

    // ---- A missing source says why and writes nothing ----
    {
        const headless::ExportResult r =
            headless::exportVideo((dir / "no-such-video.mp4").string(), out, {}, beats, poses);
        CHECK(!r.ok && !r.error.empty());
        CHECK(!std::filesystem::exists(out));
    }

    // ---- The sample video's audio is kept, when the sample is present ----
    const std::string withAudio = std::string(DANCE_APP_ASSETS_DIR) +
                                  "/how-difficult-is-tiktack-illit-mirrored-kpop-illit-tiktak-ailris-ytmp4.savetube.vip.mp4";
    if (std::filesystem::exists(withAudio))
    {
        const headless::ExportResult r = headless::exportVideo(withAudio, out, {}, beats, poses);
        CHECK(r.ok && r.warning.empty());
        CHECK(std::filesystem::exists(out) && readFrames(out).size() > 0);
    }
    else
    {
        std::printf("Skipped the audio test: the sample video isn't in assets\n");
    }

    std::filesystem::remove(source);
    std::filesystem::remove(out);
    if (failures == 0)
        std::printf("All headless exporter tests passed\n");
    return failures == 0 ? 0 : 1;
}
