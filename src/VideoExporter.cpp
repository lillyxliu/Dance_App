#include "VideoExporter.hpp"

#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <system_error>
#include <utility>

namespace
{
// How long update() renders before handing control back to the UI.
constexpr std::chrono::milliseconds kSliceBudget(20);

std::filesystem::path toPath(const std::string& utf8)
{
    return std::filesystem::path(std::u8string(utf8.begin(), utf8.end()));
}

void removeFile(const std::string& path)
{
    std::error_code ignored;
    std::filesystem::remove(toPath(path), ignored);
}
}

bool VideoExporter::start(const std::string& videoPath, const std::string& outPath, View view, BeatTimeline beats)
{
    cancel();
    error_.clear();
    warning_.clear();
    completed_ = false;
    done_ = 0;
    total_ = 0;
    tintOverlay_.invalidate();
    splitOverlay_.invalidate();
    cutoutOverlay_.invalidate();
    cutout_.reset();
    cutoutFrame_ = -1;
    timeline_.reset();

    // Read the first frame now: it gives the output size.
    if (!capture_.open(videoPath, cv::CAP_FFMPEG) || !capture_.read(frameBgr_) || frameBgr_.empty())
    {
        capture_.release();
        error_ = "Could not read the video to export it.";
        return false;
    }
    fps_ = capture_.get(cv::CAP_PROP_FPS);
    if (fps_ <= 0.0 || !std::isfinite(fps_))
        fps_ = 30.0;
    total_ = std::max(1, static_cast<int>(capture_.get(cv::CAP_PROP_FRAME_COUNT)));

    const sf::Vector2u frameSize(static_cast<unsigned>(frameBgr_.cols), static_cast<unsigned>(frameBgr_.rows));
    const sf::Vector2u canvasSize(view.split ? frameSize.x * 2 + static_cast<unsigned>(paneGap_) : frameSize.x,
                                  frameSize.y);
    if (!frameTexture_.resize(frameSize) || !canvas_.resize(canvasSize))
    {
        capture_.release();
        error_ = "This video is too large to export with the split view.";
        return false;
    }

    // The video is rendered beside the final file, which only appears once the audio is in. The name
    // still ends in .mp4 because that's how the encoder picks the format.
    const std::string renderedPath = outPath + ".video-only.mp4";
    if (!writer_.start(renderedPath, {static_cast<int>(canvasSize.x), static_cast<int>(canvasSize.y)}, fps_))
    {
        capture_.release();
        error_ = "Could not create the export file. Is it open in another program?";
        return false;
    }

    sourcePath_ = videoPath;
    finalPath_ = outPath;
    renderedPath_ = renderedPath;
    view_ = view;
    beats_ = std::move(beats);
    frameReady_ = true;
    rendering_ = true;
    return true;
}

void VideoExporter::cancel()
{
    if (!rendering_)
        return;
    rendering_ = false;
    capture_.release();
    writer_.stop();
    discardPath_ = writer_.path();
}

void VideoExporter::update(const PoseCache& poses)
{
    if (!discardPath_.empty() && writer_.state() == Mp4Writer::State::Idle)
        removeFile(std::exchange(discardPath_, {}));
    if (muxPending_ && writer_.state() == Mp4Writer::State::Idle)
        startMux();
    if (mux_.valid() && mux_.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
    {
        const auto [result, muxError] = mux_.get();
        finishMux(result, muxError);
    }
    if (!rendering_)
        return;

    // The pose lane's pictures: the real dancer when the split pane shows cutouts, else silhouettes.
    if (view_.timeline && !timeline_)
    {
        const sf::Vector2u size = frameTexture_.getSize();
        timeline_ = PoseTimeline::build(beats_, poses, fps_, total_, {static_cast<int>(size.x), static_cast<int>(size.y)},
                                        view_.laneStride, view_.cutout, sourcePath_);
    }

    const auto deadline = std::chrono::steady_clock::now() + kSliceBudget;
    bool more = true;
    do
    {
        // The stream may end earlier than the reported frame count.
        if (!frameReady_ && (!capture_.read(frameBgr_) || frameBgr_.empty()))
        {
            more = false;
            break;
        }
        frameReady_ = false;
        writer_.write(render(done_, poses));
        more = ++done_ < total_;
    } while (more && std::chrono::steady_clock::now() < deadline);

    if (!more)
        finish();
}

void VideoExporter::finish()
{
    rendering_ = false;
    capture_.release();
    writer_.stop();
    muxPending_ = true; // update() goes on once the writer has closed the file
}

void VideoExporter::startMux()
{
    muxPending_ = false;
    mux_ = std::async(std::launch::async, [source = sourcePath_, rendered = renderedPath_, out = finalPath_] {
        std::string muxError;
        const MuxResult result = muxAudio(rendered, source, out, muxError);
        return std::make_pair(result, std::move(muxError));
    });
}

void VideoExporter::finishMux(MuxResult result, const std::string& muxError)
{
    if (result == MuxResult::Muxed)
    {
        removeFile(renderedPath_);
    }
    else
    {
        // No audio to add, or it couldn't be: the video-only render is the export.
        if (result == MuxResult::Failed)
        {
            removeFile(finalPath_); // whatever was half written
            warning_ = "Saved without audio: " + muxError;
        }
        std::error_code renameError;
        std::filesystem::rename(toPath(renderedPath_), toPath(finalPath_), renameError);
        if (renameError)
        {
            error_ = "Could not save the export: " + renameError.message();
            return;
        }
    }
    completed_ = true;
}

cv::Mat VideoExporter::render(int index, const PoseCache& poses)
{
    // The canvas is laid out for the first frame's size; a frame of any other size is scaled to it.
    const sf::Vector2u textureSize = frameTexture_.getSize();
    const cv::Size frameSize(static_cast<int>(textureSize.x), static_cast<int>(textureSize.y));
    if (frameBgr_.size() != frameSize)
        cv::resize(frameBgr_, frameBgr_, frameSize);
    cv::Mat rgba;
    cv::cvtColor(frameBgr_, rgba, cv::COLOR_BGR2RGBA);
    frameTexture_.update(rgba.data);

    const sf::Vector2f size(textureSize);
    const sf::FloatRect left({0.f, 0.f}, size);

    canvas_.clear(sf::Color::Black);
    canvas_.draw(sf::Sprite(frameTexture_));
    if (const Pose* pose = poses.find(index))
    {
        if (view_.mask)
            tintOverlay_.draw(canvas_, *pose, index, left, MaskOverlay::kTintOpacity);
        if (view_.skeleton)
            drawSkeleton(canvas_, *pose, left);
    }
    if (view_.split)
    {
        const int maskFrame = view_.holdMask ? heldKeyframeFrame(beats_, index, fps_, total_) : index;
        const sf::FloatRect right({size.x + static_cast<float>(paneGap_), 0.f}, size);
        if (view_.cutout)
        {
            // frameBgr_ is this frame (already scaled to the canvas's frame size above).
            if (maskFrame == index)
            {
                const Pose* pose = poses.find(index);
                cutout_ = pose ? makeCutout(frameBgr_, *pose) : std::nullopt;
                cutoutFrame_ = index;
            }
            drawMaskOnBlack(canvas_, splitOverlay_, nullptr, maskFrame, right); // just the black pane
            if (cutout_ && cutoutFrame_ == maskFrame)
                cutoutOverlay_.draw(canvas_, *cutout_, cutoutFrame_, right);
        }
        else
        {
            drawMaskOnBlack(canvas_, splitOverlay_, poses.find(maskFrame), maskFrame, right);
        }
    }
    canvas_.display();

    const sf::Image image = canvas_.getTexture().copyToImage();
    const cv::Mat canvasRgba(static_cast<int>(image.getSize().y), static_cast<int>(image.getSize().x), CV_8UC4,
                             const_cast<std::uint8_t*>(image.getPixelsPtr()));
    cv::Mat bgr;
    cv::cvtColor(canvasRgba, bgr, cv::COLOR_RGBA2BGR);
    // The pose lane, over the video (the left pane).
    if (timeline_)
        timeline_->draw(bgr, index / fps_, cv::Rect(0, 0, static_cast<int>(size.x), static_cast<int>(size.y)));
    return bgr;
}
