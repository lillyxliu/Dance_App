// Tests for the video exporter: it renders every frame of a video to a new MP4, with the skeleton and
// the split-view mask drawn where poses were found, and a cancelled export leaves no file behind.
// Needs OpenGL (it renders on a hidden context), so it can't run where there is no GPU or driver.
#include "AudioMux.hpp"
#include "VideoExporter.hpp"

extern "C"
{
#include <libavformat/avformat.h>
}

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

constexpr int kFrames = 20;
constexpr double kFps = 10.0;
const cv::Size kSize(64, 48);
constexpr int kGap = 8;
constexpr int kGray = 100; // the source video: every frame this gray

// H.264 is lossy, so colors come back close, not exact.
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

struct Tracks
{
    bool video = false;
    bool audio = false;
    double audioSeconds = 0.0;
    double videoSeconds = 0.0;
};

Tracks probe(const std::string& path)
{
    Tracks tracks;
    AVFormatContext* raw = nullptr;
    if (avformat_open_input(&raw, path.c_str(), nullptr, nullptr) < 0)
        return tracks;
    avformat_find_stream_info(raw, nullptr);
    for (unsigned i = 0; i < raw->nb_streams; ++i)
    {
        const AVStream& s = *raw->streams[i];
        const double seconds = s.duration > 0 ? s.duration * av_q2d(s.time_base) : 0.0;
        if (s.codecpar->codec_type == AVMEDIA_TYPE_VIDEO)
            tracks.video = true, tracks.videoSeconds = seconds;
        if (s.codecpar->codec_type == AVMEDIA_TYPE_AUDIO)
            tracks.audio = true, tracks.audioSeconds = seconds;
    }
    avformat_close_input(&raw);
    return tracks;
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

// Runs an export to the end and until its file is closed.
void finishExport(VideoExporter& exporter, const PoseCache& poses)
{
    for (int i = 0; i < 100000 && exporter.isBusy(); ++i)
    {
        exporter.update(poses);
        if (!exporter.isRunning())
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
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
    const std::string source = (dir / "VideoExporterTests-source.mp4").string();
    const std::string out = (dir / "VideoExporterTests-out.mp4").string();
    CHECK(makeSourceVideo(source));

    BeatTimeline beats; // 120 BPM from 0: a keyframe every 5 frames at 10 fps
    beats.reset(kFrames / kFps);
    PoseCache poses;
    poses.insert(5, makePose());

    VideoExporter exporter(kGap);

    // ---- Plain: every frame, the video's size, nothing drawn where there is no pose ----
    {
        CHECK(exporter.start(source, out, {}, beats));
        CHECK(exporter.isRunning() && exporter.total() == kFrames);
        finishExport(exporter, poses);
        CHECK(!exporter.isRunning() && !exporter.isBusy() && exporter.completed() && exporter.done() == kFrames);

        const std::vector<cv::Mat> frames = readFrames(out);
        CHECK(frames.size() == kFrames);
        if (frames.size() == kFrames)
        {
            CHECK(frames[0].size() == kSize);
            CHECK(isGray(frames[0].at<cv::Vec3b>(24, 32)));
            CHECK(isGray(frames[19].at<cv::Vec3b>(24, 32)));
            // Frame 5 has a pose: the skeleton's joints are drawn at the middle of the frame, over the gray.
            CHECK(!isGray(frames[5].at<cv::Vec3b>(24, 32)));
            CHECK(isGray(frames[6].at<cv::Vec3b>(24, 32)));
        }
    }

    // ---- Skeleton off ----
    {
        VideoExporter::View view;
        view.skeleton = false;
        CHECK(exporter.start(source, out, view, beats));
        finishExport(exporter, poses);
        const std::vector<cv::Mat> frames = readFrames(out);
        CHECK(frames.size() == kFrames);
        if (frames.size() == kFrames)
            CHECK(isGray(frames[5].at<cv::Vec3b>(24, 32)));
    }

    // ---- Split view: the video, a gap, and the mask alone, which only shows on the pose's own frame ----
    {
        VideoExporter::View view;
        view.skeleton = false;
        view.split = true;
        CHECK(exporter.start(source, out, view, beats));
        finishExport(exporter, poses);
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
        VideoExporter::View view;
        view.skeleton = false;
        view.split = true;
        view.holdMask = true;
        CHECK(exporter.start(source, out, view, beats));
        finishExport(exporter, poses);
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

    // ---- Cutout split view: the dancer's own pixels (gray here), held from keyframe 5 until keyframe 10 ----
    {
        VideoExporter::View view;
        view.skeleton = false;
        view.split = true;
        view.holdMask = true;
        view.cutout = true;
        CHECK(exporter.start(source, out, view, beats));
        finishExport(exporter, poses);
        const std::vector<cv::Mat> frames = readFrames(out);
        CHECK(frames.size() == kFrames);
        if (frames.size() == kFrames)
        {
            const int maskX = kSize.width + kGap + 32;
            CHECK(isBlack(frames[4].at<cv::Vec3b>(24, maskX)));
            for (int i = 5; i < 10; ++i)
                CHECK(isGray(frames[i].at<cv::Vec3b>(24, maskX)));
            CHECK(isBlack(frames[10].at<cv::Vec3b>(24, maskX)));
        }
    }

    // ---- Cancelling deletes the file ----
    {
        std::filesystem::remove(out);
        CHECK(exporter.start(source, out, {}, beats));
        exporter.cancel();
        CHECK(!exporter.isRunning() && !exporter.completed());
        finishExport(exporter, poses);
        CHECK(!exporter.isBusy());
        CHECK(!std::filesystem::exists(out));
    }

    // ---- Failures say why and leave the exporter ready for the next export ----
    {
        CHECK(!exporter.start((dir / "no-such-video.mp4").string(), out, {}, beats));
        CHECK(!exporter.error().empty() && !exporter.isBusy());
        CHECK(!exporter.start(source, (dir / "no-such-folder" / "x.mp4").string(), {}, beats));
        CHECK(!exporter.error().empty() && !exporter.isBusy());
        CHECK(exporter.start(source, out, {}, beats));
        CHECK(exporter.error().empty());
        finishExport(exporter, poses);
        CHECK(exporter.completed() && readFrames(out).size() == kFrames);
    }

    // ---- A source without audio exports as a plain video, and leaves no temporary file ----
    {
        CHECK(!probe(out).audio && probe(out).video);
        CHECK(!std::filesystem::exists(out + ".video-only.mp4"));
    }

    // ---- Audio: the sample's track is copied onto the 2 second video and cut where the video ends ----
    const std::string withAudio = std::string(DANCE_APP_ASSETS_DIR) + "/how-difficult-is-tiktack-illit-mirrored-kpop-illit-tiktak-ailris-ytmp4.savetube.vip.mp4";
    if (std::filesystem::exists(withAudio))
    {
        std::string error;
        CHECK(muxAudio(source, withAudio, out, error) == MuxResult::Muxed);
        const Tracks tracks = probe(out);
        CHECK(tracks.video && tracks.audio);
        CHECK(std::abs(tracks.audioSeconds - kFrames / kFps) < 0.2);
        CHECK(readFrames(out).size() == kFrames);

        // The same through the exporter, on the whole sample.
        CHECK(muxAudio(source, source, out, error) == MuxResult::NoAudio);
        CHECK(exporter.start(withAudio, out, {}, beats));
        finishExport(exporter, poses);
        const Tracks exported = probe(out);
        CHECK(exporter.completed() && exporter.warning().empty() && exporter.error().empty());
        CHECK(exported.video && exported.audio && exporter.outputPath() == out);
        CHECK(std::abs(exported.audioSeconds - exported.videoSeconds) < 0.2);
        CHECK(!std::filesystem::exists(out + ".video-only.mp4"));
    }
    else
    {
        std::printf("Skipped the audio tests: the sample video isn't in assets\n");
    }

    std::filesystem::remove(source);
    std::filesystem::remove(out);
    if (failures == 0)
        std::printf("All video exporter tests passed\n");
    return failures == 0 ? 0 : 1;
}
