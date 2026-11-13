#pragma once

#include <string>

enum class MuxResult
{
    Muxed,   // `outPath` has the video and the audio
    NoAudio, // `audioSource` has no audio track; nothing was written
    Failed   // `error` says why; `outPath` may be left partly written
};

// Writes `outPath` (an MP4) holding the video track of `videoPath` and the first audio track of
// `audioSource`, both copied as they are (nothing is re-encoded, so it's fast and loses no quality).
// The audio is cut where the video ends, and starts at the same point of the video it did in
// `audioSource`, so `videoPath` should be that video (or a render of all of it, from its first frame).
MuxResult muxAudio(const std::string& videoPath, const std::string& audioSource, const std::string& outPath,
                   std::string& error);
