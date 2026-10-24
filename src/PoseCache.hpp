#pragma once

#include "BeatTimeline.hpp"
#include "Pose.hpp"
#include "TimeFormat.hpp"

#include <algorithm>
#include <map>
#include <vector>

// Poses found so far, keyed by video frame index. A pose depends only on its frame, so
// changing the BPM or moving keyframes never invalidates one; only new frames need work.
class PoseCache
{
public:
    const Pose* find(int frame) const
    {
        const auto it = poses_.find(frame);
        return it == poses_.end() ? nullptr : &it->second;
    }
    void insert(int frame, Pose pose) { poses_[frame] = std::move(pose); }
    void clear() { poses_.clear(); }
    std::size_t size() const { return poses_.size(); }

private:
    std::map<int, Pose> poses_;
};

// Frames of keyframes that don't have a pose yet, sorted and without duplicates.
inline std::vector<int> missingKeyframeFrames(const BeatTimeline& beats, const PoseCache& cache, double fps,
                                              int frameCount)
{
    std::vector<int> frames;
    for (const Keyframe& k : beats.keyframes())
    {
        const int frame = frameForTime(k.time, fps, frameCount);
        if (!cache.find(frame))
            frames.push_back(frame);
    }
    std::sort(frames.begin(), frames.end());
    frames.erase(std::unique(frames.begin(), frames.end()), frames.end());
    return frames;
}

// Frame of the last keyframe showing at or before `frame` (what a view that holds each keyframe until
// the next one shows), or -1 before the start beat. Compares frames, not times, so it switches on
// exactly the frame the keyframe's pose is cached under.
inline int heldKeyframeFrame(const BeatTimeline& beats, int frame, double fps, int frameCount)
{
    int held = -1;
    for (const Keyframe& k : beats.keyframes())
    {
        const int keyframeFrame = frameForTime(k.time, fps, frameCount);
        if (keyframeFrame > frame)
            break;
        held = keyframeFrame;
    }
    return held;
}
