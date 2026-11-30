#pragma once

#include "BeatTimeline.hpp"
#include "Mp4Writer.hpp"
#include "PoseCache.hpp"
#include "PoseOverlay.hpp"

#include <SFML/Graphics.hpp>
#include <opencv2/videoio.hpp>

#include "AudioMux.hpp"
#include "PoseTimeline.hpp"

#include <chrono>
#include <future>
#include <optional>
#include <string>
#include <utility>

// Renders a whole video, with the pose overlays chosen when it starts, into an MP4. Unlike
// ScreenRecorder it doesn't capture what's on screen as it plays: it decodes the file itself and goes as
// fast as it can, so playback, the window size and the paused/playing state don't matter. The work
// happens inside update(), a slice per app frame, so the UI stays responsive. The video is rendered to a
// temporary file first; the original's audio is then copied in (in the background) and the result
// takes the place of the final file.
class VideoExporter
{
public:
    // What to draw. Matches the toggles of the live view.
    struct View
    {
        bool skeleton = true;
        bool mask = false;     // tinted over the video
        bool split = false;    // the mask alone beside the video
        bool holdMask = false; // split view: keep each keyframe's mask up until the next keyframe
        bool cutout = false;   // split view: the dancer's own pixels cut out, not the colored mask
        bool timeline = false; // the pose lane over the video (Just Dance-style), see PoseTimeline
        int laneStride = 2;    // the lane shows every Nth beat's pose
    };

    // `paneGap`: pixels of black between the panes in the split view.
    explicit VideoExporter(int paneGap) : paneGap_(paneGap) {}

    // Exports `videoPath` to `outPath`, placing the keyframes of `beats` (copied) where `view` needs
    // them. Returns false, with error() set, if the video can't be read or the file can't be created.
    bool start(const std::string& videoPath, const std::string& outPath, View view, BeatTimeline beats);
    // Gives up on a running export and deletes its file (once it has finished closing).
    void cancel();

    // Call once per app frame. Renders for a few milliseconds, looking poses up in `poses`.
    void update(const PoseCache& poses);

    bool isRunning() const { return rendering_; }
    // Running, or still writing the last frames to disk: wait for this to be false before starting again.
    bool isBusy() const
    {
        return rendering_ || writer_.state() != Mp4Writer::State::Idle || !discardPath_.empty() || muxPending_ ||
               mux_.valid();
    }
    bool completed() const { return completed_; } // the last export ran to the end (it wasn't cancelled)
    int done() const { return done_; }   // frames rendered
    int total() const { return total_; } // frames to render
    const std::string& outputPath() const { return finalPath_; } // the last export's file; empty if none yet
    const std::string& error() const { return error_; } // why the last export failed; empty if it didn't
    // Set when an export finished but without the original's audio (and says why). Empty if it has audio,
    // or if the original has none.
    const std::string& warning() const { return warning_; }

private:
    // Draws the frame in frameBgr_ as frame `index`; returns the image as BGR.
    cv::Mat render(int index, const PoseCache& poses);
    void finish();
    // Called once the rendered file is closed: starts copying the audio in.
    void startMux();
    // Called once the audio copy is done: puts the finished file in place.
    void finishMux(MuxResult result, const std::string& muxError);

    int paneGap_;
    View view_;
    BeatTimeline beats_;
    cv::VideoCapture capture_;
    cv::Mat frameBgr_;
    bool frameReady_ = false; // frameBgr_ holds the next frame already (the first one, read to learn the size)
    double fps_ = 30.0;
    int total_ = 0;
    int done_ = 0;
    bool rendering_ = false;
    bool completed_ = false;
    std::string error_;
    std::string warning_;
    std::string sourcePath_;   // the video being exported, which the audio comes from
    std::string finalPath_;    // where the export is going
    std::string renderedPath_; // the video-only render, until the audio is added to it
    bool muxPending_ = false;  // rendered; waiting for its file to close before adding the audio
    std::future<std::pair<MuxResult, std::string>> mux_;
    std::string discardPath_; // a cancelled export's file, deleted once the writer has closed it

    sf::Texture frameTexture_;
    sf::RenderTexture canvas_;
    MaskOverlay tintOverlay_;
    MaskOverlay splitOverlay_;
    // The split pane's cutout, made from the frame its pose is on. When holding, that's the last keyframe,
    // which the export passed earlier, so it's kept until the next keyframe replaces it.
    std::optional<Cutout> cutout_;
    int cutoutFrame_ = -1;
    CutoutOverlay cutoutOverlay_;
    // The pose lane, built on the first update (that's when the poses are at hand).
    std::optional<PoseTimeline> timeline_;
    Mp4Writer writer_;
};
