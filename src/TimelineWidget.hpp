#pragma once

class BeatTimeline;
class PoseCache;
class VideoPlayer;

// Per-timeline UI state that persists between frames (zoom, scroll, current drag).
struct TimelineView
{
    float pixelsPerSecond = 0.f; // 0 = pick a default zoom on first draw
    double viewStart = 0.0;      // time at the left edge, in seconds

    enum class Drag
    {
        None,
        Scrub,
        Keyframe
    };
    Drag drag = Drag::None;
    int dragKeyframe = -1;
    double dragGrabOffset = 0.0; // mouse time - keyframe time when the drag started
    bool resumeAfterDrag = false;
    int menuKeyframe = -1;
};

// The timeline's normal height. Drawn taller, its markers and labels grow with it.
constexpr float kTimelineDefaultHeight = 100.f;

// Draws the scrubbable timeline (time ruler, beat keyframes with their pose status, playhead)
// filling the available width, and handles all mouse interaction with it.
void drawTimeline(VideoPlayer& player, BeatTimeline& beats, const PoseCache& poses, TimelineView& view, float height);
