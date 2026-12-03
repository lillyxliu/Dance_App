#pragma once

// Renders a whole video to an MP4 with the pose overlays, without a window: the headless counterpart of
// VideoExporter, for the web server. It runs synchronously on the calling thread.

#include "BeatTimeline.hpp"
#include "PoseCache.hpp"

#include <atomic>
#include <functional>
#include <string>

namespace headless
{
// What to draw. Matches VideoExporter::View.
struct ExportOptions
{
    bool skeleton = true;
    bool mask = false;      // tinted over the video
    bool split = false;     // the mask alone beside the video
    bool holdMask = false;  // split view: keep each keyframe's mask up until the next keyframe
    bool cutout = false;    // split view: show the dancer's own pixels cut out, not the colored mask
    bool original = true;   // show the original video; false: only the processed dancer (mask or cutout)
    bool reframe = false;   // keep the tracked dancer centered and zoomed in (needs tracked poses)
    bool timeline = false;  // Just Dance-style lane: upcoming poses slide to a ring in the bottom-right corner
    int laneEvery = 2;      // the lane shows every Nth beat's pose (1, 2 or 4): fewer, slower, spread out
    int paneGap = 8;        // pixels of black between the panes in the split view
};

struct ExportResult
{
    bool ok = false;
    std::string error;    // why it failed or was cancelled; empty if it didn't
    std::string warning;  // set when the file was saved without the original's audio, and why
    int frames = 0;       // frames rendered
};

// Exports `videoPath` to `outPath`, drawing the poses in `poses` where `options` says. The original's
// audio is copied in at the end. `cancel` (optional) stops the export early and deletes the partial
// file. `progress` (optional) is called after each frame with (frames done, frames total).
// `finishing` (optional) is called once every frame is rendered, as the last frames are written out and
// the audio is copied in (which takes a moment with nothing to count).
ExportResult exportVideo(const std::string& videoPath, const std::string& outPath, const ExportOptions& options,
                         const BeatTimeline& beats, const PoseCache& poses,
                         const std::atomic<bool>* cancel = nullptr,
                         const std::function<void(int, int)>& progress = {},
                         const std::function<void()>& finishing = {});
}
