#pragma once

#include <algorithm>
#include <cstdio>
#include <string>

// Formats seconds as m:ss.t (or m:ss.ttt with millis = true).
inline std::string formatTime(double seconds, bool millis = false)
{
    if (seconds < 0.0)
        seconds = 0.0;
    const int total = static_cast<int>(seconds);
    const double frac = seconds - total;
    char buf[32];
    if (millis)
        std::snprintf(buf, sizeof(buf), "%d:%02d.%03d", total / 60, total % 60, static_cast<int>(frac * 1000));
    else
        std::snprintf(buf, sizeof(buf), "%d:%02d.%d", total / 60, total % 60, static_cast<int>(frac * 10));
    return buf;
}

// A run of video frames, first to last inclusive. Empty when last < first.
struct FrameSpan
{
    int first = 0;
    int last = -1;

    int size() const { return std::max(last - first + 1, 0); }
    bool empty() const { return last < first; }
};

// Index of the video frame showing at `seconds`. Everything that maps a time to a frame
// (playback, keyframes, pose lookup) goes through here so they always agree.
inline int frameForTime(double seconds, double fps, int frameCount)
{
    // The small epsilon keeps frame / fps from rounding down to the previous frame.
    return std::clamp(static_cast<int>(seconds * fps + 1e-6), 0, std::max(frameCount - 1, 0));
}
