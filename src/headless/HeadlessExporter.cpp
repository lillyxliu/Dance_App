#include "HeadlessExporter.hpp"

#include "AudioMux.hpp"
#include "Cutout.hpp"
#include "HeadlessRender.hpp"
#include "Mp4Writer.hpp"

#include <opencv2/imgproc.hpp>
#include <opencv2/videoio.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <optional>
#include <system_error>
#include <thread>

namespace headless
{
namespace
{
std::filesystem::path toPath(const std::string& utf8)
{
    return std::filesystem::path(std::u8string(utf8.begin(), utf8.end()));
}

void removeFile(const std::string& path)
{
    std::error_code ignored;
    std::filesystem::remove(toPath(path), ignored);
}

// Draws the overlays onto a copy of `frame`, laid out as the export's canvas. `splitCutout` is what the
// split pane shows when options.cutout is on (null: nothing to show on this frame).
cv::Mat renderFrame(const cv::Mat& frame, int index, const ExportOptions& options, const BeatTimeline& beats,
                    const PoseCache& poses, cv::Size canvasSize, double fps, int total, const Cutout* splitCutout)
{
    const cv::Size frameSize = frame.size();
    cv::Mat canvas(canvasSize, CV_8UC3, cv::Scalar::all(0));
    frame.copyTo(canvas(cv::Rect(0, 0, frameSize.width, frameSize.height)));

    const cv::Rect left(0, 0, frameSize.width, frameSize.height);
    if (const Pose* pose = poses.find(index))
    {
        if (options.mask)
            drawMask(canvas, *pose, left, kMaskTintOpacity);
        if (options.skeleton)
            drawSkeleton(canvas, *pose, {0, 0}, frameSize);
    }
    if (options.split)
    {
        const cv::Rect right(frameSize.width + options.paneGap, 0, frameSize.width, frameSize.height);
        if (options.cutout)
        {
            if (splitCutout)
                drawCutout(canvas, *splitCutout, right);
        }
        else
        {
            const int maskFrame = options.holdMask ? heldKeyframeFrame(beats, index, fps, total) : index;
            if (const Pose* pose = poses.find(maskFrame))
                drawMask(canvas, *pose, right, 1.f);
        }
    }
    return canvas;
}
}

ExportResult exportVideo(const std::string& videoPath, const std::string& outPath, const ExportOptions& options,
                         const BeatTimeline& beats, const PoseCache& poses, const std::atomic<bool>* cancel,
                         const std::function<void(int, int)>& progress, const std::function<void()>& finishing)
{
    ExportResult result;

    cv::VideoCapture capture;
    cv::Mat frame;
    if (!capture.open(videoPath, cv::CAP_FFMPEG) || !capture.read(frame) || frame.empty())
    {
        result.error = "Could not read the video to export it.";
        return result;
    }
    double fps = capture.get(cv::CAP_PROP_FPS);
    if (fps <= 0.0 || !std::isfinite(fps))
        fps = 30.0;
    const int total = std::max(1, static_cast<int>(capture.get(cv::CAP_PROP_FRAME_COUNT)));

    const cv::Size frameSize = frame.size();
    const cv::Size canvasSize = options.split ? cv::Size(frameSize.width * 2 + options.paneGap, frameSize.height)
                                              : frameSize;

    // The video is rendered beside the final file, which only takes its place once the audio is in.
    const std::string renderedPath = outPath + ".video-only.mp4";
    Mp4Writer writer;
    if (!writer.start(renderedPath, canvasSize, fps))
    {
        result.error = "Could not create the export file. Is it open in another program?";
        return result;
    }

    // The split pane's cutout: made from the frame its pose is on. When holding, that's the last keyframe,
    // which the export passed earlier, so its cutout is kept until the next keyframe replaces it.
    std::optional<Cutout> cutout;
    int cutoutFrame = -1;

    bool cancelled = false;
    for (int index = 0; index < total; ++index)
    {
        if (cancel && cancel->load())
        {
            cancelled = true;
            break;
        }
        if (index > 0 && (!capture.read(frame) || frame.empty()))
            break; // the stream can end before the reported frame count
        if (frame.size() != frameSize)
            cv::resize(frame, frame, frameSize);

        const Cutout* splitCutout = nullptr;
        if (options.split && options.cutout)
        {
            const int maskFrame = options.holdMask ? heldKeyframeFrame(beats, index, fps, total) : index;
            if (maskFrame == index)
            {
                const Pose* pose = poses.find(index);
                cutout = pose ? makeCutout(frame, *pose) : std::nullopt;
                cutoutFrame = index;
            }
            if (cutout && cutoutFrame == maskFrame)
                splitCutout = &*cutout;
        }

        writer.write(renderFrame(frame, index, options, beats, poses, canvasSize, fps, total, splitCutout), 1);
        result.frames = index + 1;
        if (progress)
            progress(result.frames, total);
    }

    if (!cancelled && finishing)
        finishing();
    capture.release();
    writer.stop();
    while (writer.state() != Mp4Writer::State::Idle)
        std::this_thread::sleep_for(std::chrono::milliseconds(5));

    if (cancelled)
    {
        removeFile(renderedPath);
        result.error = "Cancelled";
        return result;
    }
    if (result.frames == 0)
    {
        removeFile(renderedPath);
        result.error = "The video has no frames to export.";
        return result;
    }

    std::string muxError;
    const MuxResult mux = muxAudio(renderedPath, videoPath, outPath, muxError);
    if (mux == MuxResult::Muxed)
    {
        removeFile(renderedPath);
    }
    else
    {
        // No audio to add, or it couldn't be: the video-only render is the export.
        if (mux == MuxResult::Failed)
        {
            removeFile(outPath);
            result.warning = "Saved without audio: " + muxError;
        }
        std::error_code renameError;
        std::filesystem::rename(toPath(renderedPath), toPath(outPath), renameError);
        if (renameError)
        {
            result.error = "Could not save the export: " + renameError.message();
            return result;
        }
    }

    result.ok = true;
    return result;
}
}
