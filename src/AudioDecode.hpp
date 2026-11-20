#pragma once

// Decoding a video's audio track with FFmpeg. No SFML here, so the web server can use it too (for BPM
// detection); VideoAudio plays what this decodes.

#include <cstdint>
#include <stop_token>
#include <string>
#include <vector>

// A video's audio track decoded to 16-bit PCM (interleaved; mono or stereo).
struct DecodedAudio
{
    std::vector<std::int16_t> samples;
    unsigned channels = 0;
    unsigned sampleRate = 0;
};

// Decodes the first audio track of `path`. Returns false if the file can't be read; a file with no audio
// track succeeds with no samples. Stops early (returning false) when `stop` is requested.
bool decodeAudio(const std::string& path, DecodedAudio& out, std::stop_token stop);
