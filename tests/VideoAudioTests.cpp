// Tests for decoding a video's audio track to PCM, using the sample videos in assets. Needs no audio device.
// Exits with 77 (skipped) when the sample video is missing.
#include "VideoAudio.hpp"

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <stop_token>
#include <string>

namespace
{
int failures = 0;

void check(bool condition, const char* what, int line)
{
    if (!condition)
    {
        std::printf("FAIL (line %d): %s\n", line, what);
        ++failures;
    }
}
#define CHECK(cond) check((cond), #cond, __LINE__)
}

int main()
{
    const std::string assets = DANCE_APP_ASSETS_DIR;
    const std::string withAudio = assets + "/how-difficult-is-tiktack-illit-mirrored-kpop-illit-tiktak-ailris-ytmp4.savetube.vip.mp4";
    if (!std::filesystem::exists(withAudio))
    {
        std::printf("SKIP: sample video missing\n");
        return 77;
    }

    // The sample has about 20.5 seconds of stereo AAC.
    {
        DecodedAudio audio;
        CHECK(decodeAudio(withAudio, audio, {}));
        CHECK(audio.channels == 2 && audio.sampleRate >= 22050);
        const double seconds =
            audio.channels && audio.sampleRate ? static_cast<double>(audio.samples.size()) / audio.channels / audio.sampleRate : 0.0;
        CHECK(std::abs(seconds - 20.48) < 0.2);
        // It's music, not silence.
        int loud = 0;
        for (const std::int16_t s : audio.samples)
            loud += std::abs(s) > 1000;
        CHECK(loud > 1000);
    }

    // A video without an audio track succeeds with nothing to play.
    if (const std::string silent = assets + "/jhkhjk.mp4"; std::filesystem::exists(silent))
    {
        DecodedAudio audio;
        CHECK(decodeAudio(silent, audio, {}));
        CHECK(audio.samples.empty());
    }

    // A missing file fails; a stopped decode gives up.
    {
        DecodedAudio audio;
        CHECK(!decodeAudio(assets + "/no-such-video.mp4", audio, {}));
        std::stop_source stop;
        stop.request_stop();
        CHECK(!decodeAudio(withAudio, audio, stop.get_token()));
    }

    if (failures == 0)
        std::printf("All video audio tests passed\n");
    return failures == 0 ? 0 : 1;
}
