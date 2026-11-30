#pragma once

#include <map>
#include <set>
#include <vector>

// One keyframe per beat. Later steps extract a pose at each keyframe's time.
struct Keyframe
{
    int beat = 0;       // 0-based beat index counted from the start beat
    double time = 0.0;  // seconds into the video
    bool moved = false; // user dragged it off the BPM grid
    bool onLane = true; // its pose shows on the pose timeline lane (switched off from its menu)
};

// A BPM grid laid over the video: keyframes default to start + beat * (60 / bpm).
// The start beat shifts the whole grid; any other keyframe can be nudged off the grid
// individually, and that nudge is remembered (per beat index) when the grid changes.
class BeatTimeline
{
public:
    static constexpr int kBeatsPerCount = 8; // dance "8-counts"
    static constexpr double kMinBpm = 20.0;
    static constexpr double kMaxBpm = 400.0;

    // Called when a new video is loaded: clears all edits.
    void reset(double duration);

    void setBpm(double bpm);
    void setStartTime(double seconds);

    // Moving keyframe 0 (the start beat) shifts the whole grid; others move on their own,
    // clamped between their neighbours.
    void moveKeyframe(int index, double seconds);
    void resetKeyframe(int index);
    void resetAllKeyframes();
    // Make keyframe `index` the new start beat (count 1); earlier beats are dropped.
    void makeStartBeat(int index);
    // Show or hide keyframe `index`'s pose on the pose timeline lane. Remembered per beat, like moves.
    void setOnLane(int index, bool on);
    int offLaneCount() const { return static_cast<int>(offLane_.size()); }
    // Changes whenever the keyframes do (BPM, start, moves, lane switches), so anything worked out from
    // them can tell when it's out of date.
    unsigned revision() const { return revision_; }

    double bpm() const { return bpm_; }
    double startTime() const { return startTime_; }
    double beatInterval() const { return 60.0 / bpm_; }
    const std::vector<Keyframe>& keyframes() const { return keyframes_; }
    int movedCount() const { return static_cast<int>(offsets_.size()); }

    // Index of the last keyframe at or before `seconds`, or -1 if before the start beat.
    int keyframeAt(double seconds) const;

    static int countInEight(int beat) { return beat % kBeatsPerCount + 1; }
    static int eightCount(int beat) { return beat / kBeatsPerCount + 1; }

private:
    void rebuild();
    double gridTime(int beat) const { return startTime_ + beat * beatInterval(); }

    double duration_ = 0.0;
    double bpm_ = 120.0;
    double startTime_ = 0.0;
    std::map<int, double> offsets_; // beat index -> manual offset from its grid time
    std::set<int> offLane_;         // beat indices hidden from the pose lane
    unsigned revision_ = 0;
    std::vector<Keyframe> keyframes_;
};
