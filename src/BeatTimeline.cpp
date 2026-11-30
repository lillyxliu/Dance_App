#include "BeatTimeline.hpp"

#include <algorithm>
#include <cmath>

namespace
{
// Keyframes are never allowed closer together than this.
constexpr double kMinGap = 0.01;
// Offsets smaller than this count as "back on the grid".
constexpr double kOffsetEpsilon = 1e-4;
}

void BeatTimeline::reset(double duration)
{
    duration_ = std::max(duration, 0.0);
    startTime_ = 0.0;
    offsets_.clear();
    offLane_.clear();
    rebuild();
}

void BeatTimeline::setBpm(double bpm)
{
    if (!std::isfinite(bpm))
        return;
    bpm_ = std::clamp(bpm, kMinBpm, kMaxBpm);
    rebuild();
}

void BeatTimeline::setStartTime(double seconds)
{
    startTime_ = std::clamp(seconds, 0.0, std::max(duration_ - kMinGap, 0.0));
    rebuild();
}

void BeatTimeline::moveKeyframe(int index, double seconds)
{
    if (index < 0 || index >= static_cast<int>(keyframes_.size()))
        return;
    if (index == 0)
    {
        setStartTime(seconds);
        return;
    }

    const double lo = keyframes_[index - 1].time + kMinGap;
    const double hi = index + 1 < static_cast<int>(keyframes_.size()) ? keyframes_[index + 1].time - kMinGap
                                                                       : duration_;
    const double offset = std::clamp(seconds, lo, std::max(lo, hi)) - gridTime(index);
    if (std::abs(offset) < kOffsetEpsilon)
        offsets_.erase(index);
    else
        offsets_[index] = offset;
    rebuild();
}

void BeatTimeline::resetKeyframe(int index)
{
    offsets_.erase(index);
    rebuild();
}

void BeatTimeline::resetAllKeyframes()
{
    offsets_.clear();
    rebuild();
}

void BeatTimeline::makeStartBeat(int index)
{
    if (index <= 0 || index >= static_cast<int>(keyframes_.size()))
        return;

    startTime_ = keyframes_[index].time;
    std::map<int, double> shifted;
    for (const auto& [beat, offset] : offsets_)
        if (beat > index)
            shifted[beat - index] = offset;
    offsets_ = std::move(shifted);
    std::set<int> shiftedOff;
    for (const int beat : offLane_)
        if (beat >= index)
            shiftedOff.insert(beat - index);
    offLane_ = std::move(shiftedOff);
    rebuild();
}

void BeatTimeline::setOnLane(int index, bool on)
{
    if (index < 0 || index >= static_cast<int>(keyframes_.size()))
        return;
    const int beat = keyframes_[index].beat;
    if (on)
        offLane_.erase(beat);
    else
        offLane_.insert(beat);
    rebuild();
}

int BeatTimeline::keyframeAt(double seconds) const
{
    const auto it = std::upper_bound(keyframes_.begin(), keyframes_.end(), seconds + 1e-6,
                                     [](double t, const Keyframe& k) { return t < k.time; });
    return static_cast<int>(it - keyframes_.begin()) - 1;
}

void BeatTimeline::rebuild()
{
    ++revision_;
    keyframes_.clear();
    if (duration_ <= 0.0)
        return;

    for (int beat = 0;; ++beat)
    {
        const double grid = gridTime(beat);
        if (grid >= duration_)
            break;

        const auto it = offsets_.find(beat);
        double time = it != offsets_.end() ? grid + it->second : grid;
        // A BPM change can push nudged keyframes past their neighbours; keep them ordered.
        if (!keyframes_.empty())
            time = std::max(time, keyframes_.back().time + kMinGap);
        time = std::min(time, duration_);
        keyframes_.push_back({beat, time, it != offsets_.end(), !offLane_.contains(beat)});
    }
}
