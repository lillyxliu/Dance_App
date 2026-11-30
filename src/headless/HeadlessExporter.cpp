#include "HeadlessExporter.hpp"

#include "AudioMux.hpp"
#include "Cutout.hpp"
#include "DancerCamera.hpp"
#include "HeadlessRender.hpp"
#include "Mp4Writer.hpp"
#include "PoseTimeline.hpp"

#include <opencv2/imgproc.hpp>
#include <opencv2/videoio.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <functional>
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

// Where a frame is drawn inside a pane: normally the pane itself; when reframing, the camera's shot
// (zoomed and centered on the tracked dancer, so it can be larger than the pane and start above or left
// of it). The pane is a frame-sized sub-image of the canvas.
using PlaceFrame = std::function<cv::Rect(int frame)>;

// Draws `frame` into `pane` at `video` (pane coordinates), black where it doesn't reach.
void drawFrame(cv::Mat& pane, const cv::Mat& frame, cv::Rect video)
{
    if (video == cv::Rect(0, 0, pane.cols, pane.rows))
    {
        frame.copyTo(pane);
        return;
    }
    const double scale = static_cast<double>(video.width) / frame.cols;
    const cv::Matx23d m(scale, 0, video.x, 0, scale, video.y);
    cv::warpAffine(frame, pane, cv::Mat(m), pane.size(), cv::INTER_LINEAR, cv::BORDER_CONSTANT, cv::Scalar::all(0));
}

// Draws the overlays onto a copy of `frame`, laid out as the export's canvas. `splitCutout` is what the
// processed pane shows when options.cutout is on (null: nothing to show on this frame).
cv::Mat renderFrame(const cv::Mat& frame, int index, const ExportOptions& options, const BeatTimeline& beats,
                    const PoseCache& poses, cv::Size canvasSize, double fps, int total, const Cutout* splitCutout,
                    const PlaceFrame& place)
{
    const cv::Size frameSize = frame.size();
    cv::Mat canvas(canvasSize, CV_8UC3, cv::Scalar::all(0));

    // The original video, with the tint and skeleton over it (left pane), unless only the processed
    // dancer is wanted.
    if (options.original)
    {
        cv::Mat pane = canvas(cv::Rect(0, 0, frameSize.width, frameSize.height));
        const cv::Rect video = place(index);
        drawFrame(pane, frame, video);
        if (const Pose* pose = poses.find(index))
        {
            if (options.mask)
                drawMask(pane, *pose, video, kMaskTintOpacity);
            if (options.skeleton)
                drawSkeleton(pane, *pose, video.tl(), video.size());
        }
    }
    // The processed dancer: beside the video in the split view, or alone. A held pose is placed where the
    // camera was on its own frame, so it stays centered.
    if (options.split || !options.original)
    {
        const int x = options.original ? frameSize.width + options.paneGap : 0;
        cv::Mat pane = canvas(cv::Rect(x, 0, frameSize.width, frameSize.height));
        const int maskFrame = options.holdMask ? heldKeyframeFrame(beats, index, fps, total) : index;
        if (options.cutout)
        {
            if (splitCutout)
                drawCutout(pane, *splitCutout, place(maskFrame));
        }
        else if (const Pose* pose = poses.find(maskFrame))
        {
            drawMask(pane, *pose, place(maskFrame), 1.f);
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
    const bool processedPane = options.split || !options.original;
    const cv::Size canvasSize = options.split && options.original
                                    ? cv::Size(frameSize.width * 2 + options.paneGap, frameSize.height)
                                    : frameSize;

    // The video is rendered beside the final file, which only takes its place once the audio is in.
    const std::string renderedPath = outPath + ".video-only.mp4";
    Mp4Writer writer;
    if (!writer.start(renderedPath, canvasSize, fps))
    {
        result.error = "Could not create the export file. Is it open in another program?";
        return result;
    }

    // Reframing: a camera that keeps the tracked dancer centered and zoomed in (as the desktop app's
    // Reframe does). Frames it can't place (no tracked dancer near them) are shown whole.
    DancerCamera camera;
    const float bodyRadius = options.reframe ? camera.bodyRadius(poses, frameSize) : 0.f;
    const cv::Rect whole(0, 0, frameSize.width, frameSize.height);
    const PlaceFrame place = [&](int frame) -> cv::Rect {
        if (!options.reframe || bodyRadius <= 0.f || frame < 0)
            return whole;
        const auto center = camera.center(poses, frame, fps);
        if (!center)
            return whole;
        auto shot = DancerCamera::shot(frameSize, cv::Rect2f(whole), *center, bodyRadius);
        if (!shot)
            return whole;
        // Unlike the desktop view, an export never zooms out (a dancer who already fills the frame is
        // shown as filmed) and never pans past the frame's edges into black: the camera stays on the video.
        if (shot->width < frameSize.width)
        {
            const cv::Point2f middle(frameSize.width / 2.f, frameSize.height / 2.f);
            *shot = cv::Rect2f(middle.x - center->x * frameSize.width, middle.y - center->y * frameSize.height,
                               static_cast<float>(frameSize.width), static_cast<float>(frameSize.height));
        }
        shot->x = std::clamp(shot->x, frameSize.width - shot->width, 0.f);
        shot->y = std::clamp(shot->y, frameSize.height - shot->height, 0.f);
        return cv::Rect(cvRound(shot->x), cvRound(shot->y), cvRound(shot->width), cvRound(shot->height));
    };

    // The pose lane (Just Dance-style), over the original video, or over the dancer when that's all the
    // export shows. Its pictures are the real dancer when the dancer shows as a cutout, else silhouettes.
    std::optional<PoseTimeline> timeline;
    if (options.timeline)
        timeline = PoseTimeline::build(beats, poses, fps, total, frameSize, options.laneEvery, options.cutout, videoPath);
    const cv::Rect laneArea = options.original || !processedPane
                                  ? cv::Rect(0, 0, frameSize.width, frameSize.height)
                                  : cv::Rect(canvasSize.width - frameSize.width, 0, frameSize.width, frameSize.height);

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
        if (processedPane && options.cutout)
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

        cv::Mat canvas = renderFrame(frame, index, options, beats, poses, canvasSize, fps, total, splitCutout, place);
        if (timeline)
            timeline->draw(canvas, index / fps, laneArea);
        writer.write(canvas, 1);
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
