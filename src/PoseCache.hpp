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
    void insert(int frame, Pose pose)
    {
        poses_[frame] = std::move(pose);
        ++revision_;
    }
    void clear()
    {
        poses_.clear();
        ++revision_;
    }
    // Removes the poses of frames span.first..span.last.
    void erase(FrameSpan span)
    {
        if (span.empty())
            return;
        poses_.erase(poses_.lower_bound(span.first), poses_.upper_bound(span.last));
        ++revision_;
    }
    // Calls fn(frame, pose) for every pose, in frame order.
    template <typename Fn>
    void forEach(Fn&& fn) const
    {
        for (const auto& [frame, pose] : poses_)
            fn(frame, pose);
    }
    std::size_t size() const { return poses_.size(); }
    // Changes whenever a pose is added, replaced or removed, so anything worked out from the poses can
    // tell when it's out of date.
    unsigned revision() const { return revision_; }

private:
    std::map<int, Pose> poses_;
    unsigned revision_ = 0;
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

// The frames from the first keyframe to the last: what following a dancer has to cover. Empty if
// there are no keyframes.
inline FrameSpan keyframeSpan(const BeatTimeline& beats, double fps, int frameCount)
{
    if (beats.keyframes().empty())
        return {};
    return {frameForTime(beats.keyframes().front().time, fps, frameCount),
            frameForTime(beats.keyframes().back().time, fps, frameCount)};
}

// Frames of the keyframes, sorted and without duplicates.
inline std::vector<int> keyframeFrames(const BeatTimeline& beats, double fps, int frameCount)
{
    std::vector<int> frames;
    for (const Keyframe& k : beats.keyframes())
        frames.push_back(frameForTime(k.time, fps, frameCount));
    std::sort(frames.begin(), frames.end());
    frames.erase(std::unique(frames.begin(), frames.end()), frames.end());
    return frames;
}

// How many frames of `span` haven't been through dancer tracking yet (tracking leaves a pose on
// every frame it covers, even where it lost the dancer).
inline int untrackedFrameCount(FrameSpan span, const PoseCache& cache)
{
    int count = 0;
    for (int frame = span.first; frame <= span.last; ++frame)
    {
        const Pose* pose = cache.find(frame);
        if (!pose || !pose->tracked)
            ++count;
    }
    return count;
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
