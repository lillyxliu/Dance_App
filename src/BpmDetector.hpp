#pragma once

// Estimates a song's tempo (BPM) and where its first beat falls, from the audio alone. Plain C++ (no
// SFML, FFmpeg or OpenCV), so the desktop app and the web server share it.

#include "AudioDecode.hpp"

#include <optional>
#include <vector>

struct BpmEstimate
{
    double bpm = 0.0;        // beats per minute
    double firstBeat = 0.0;  // seconds: the first beat at or after the start of the audio
    double confidence = 0.0; // 0..1: how clearly the beat stands out; below ~0.2, check it by ear
};

// Looks for the steady pulse in the music's onsets (the moments it gets suddenly louder or brighter)
// between minBpm and maxBpm. A beat can always be counted at half or double speed; this prefers the
// reading nearer 120 BPM, so a very fast or very slow song may come back halved or doubled.
// Returns nothing for silence or audio too short to tell (under 5 seconds).
std::optional<BpmEstimate> detectBpm(const std::vector<float>& mono, int sampleRate, double minBpm = 60.0,
                                     double maxBpm = 200.0);

// The same, for a decoded audio track (mixed down to mono first).
std::optional<BpmEstimate> detectBpm(const DecodedAudio& audio, double minBpm = 60.0, double maxBpm = 200.0);
