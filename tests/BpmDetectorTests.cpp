// Tests for BPM detection: click tracks at known tempos and offsets come back with that tempo and first
// beat; silence and very short audio give nothing. Also runs on the sample video's music, if present.
#include "AudioDecode.hpp"
#include "BpmDetector.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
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

constexpr double kPi = 3.14159265358979323846;

// A stereo 44.1 kHz track of short, decaying 1 kHz blips on every beat, plus a quiet pad underneath so
// it isn't pure silence between beats.
DecodedAudio clickTrack(double bpm, double firstBeat, double seconds)
{
    DecodedAudio audio;
    audio.channels = 2;
    audio.sampleRate = 44100;
    const std::size_t frames = static_cast<std::size_t>(seconds * audio.sampleRate);
    std::vector<float> mono(frames, 0.f);
    for (std::size_t i = 0; i < frames; ++i)
        mono[i] = 0.02f * static_cast<float>(std::sin(2.0 * kPi * 220.0 * i / audio.sampleRate));
    for (double t = firstBeat; t < seconds; t += 60.0 / bpm)
    {
        const std::size_t start = static_cast<std::size_t>(t * audio.sampleRate);
        for (std::size_t k = 0; k < 900 && start + k < frames; ++k)
        {
            const double s = static_cast<double>(k) / audio.sampleRate;
            mono[start + k] += static_cast<float>(0.8 * std::exp(-s * 120.0) * std::sin(2.0 * kPi * 1000.0 * s));
        }
    }
    audio.samples.resize(frames * 2);
    for (std::size_t i = 0; i < frames; ++i)
    {
        const auto v = static_cast<std::int16_t>(std::clamp(mono[i], -1.f, 1.f) * 32767.f);
        audio.samples[2 * i] = audio.samples[2 * i + 1] = v;
    }
    return audio;
}

void expectTempo(double bpm, double firstBeat)
{
    const auto estimate = detectBpm(clickTrack(bpm, firstBeat, 30.0));
    CHECK(estimate.has_value());
    if (!estimate)
        return;
    std::printf("  %.1f BPM from %.3f s -> %.2f BPM from %.3f s (confidence %.2f)\n", bpm, firstBeat, estimate->bpm,
                estimate->firstBeat, estimate->confidence);
    CHECK(std::abs(estimate->bpm - bpm) < 0.5);
    CHECK(std::abs(estimate->firstBeat - firstBeat) < 0.03);
    CHECK(estimate->confidence > 0.5);
}
}

int main()
{
    // ---- Click tracks: tempo and first beat ----
    expectTempo(128.0, 0.35);
    expectTempo(95.0, 0.10);
    expectTempo(150.0, 0.0);
    expectTempo(110.0, 0.42);

    // ---- Silence and too-short audio give nothing ----
    {
        DecodedAudio silence;
        silence.channels = 1;
        silence.sampleRate = 44100;
        silence.samples.assign(44100 * 10, 0);
        CHECK(!detectBpm(silence).has_value());
        CHECK(!detectBpm(clickTrack(120.0, 0.0, 2.0)).has_value());
        CHECK(!detectBpm(DecodedAudio{}).has_value());
    }

    // ---- The sample video's music: some tempo in range (the exact value isn't known here) ----
    const std::string sample = std::string(DANCE_APP_ASSETS_DIR) +
                               "/how-difficult-is-tiktack-illit-mirrored-kpop-illit-tiktak-ailris-ytmp4.savetube.vip.mp4";
    if (std::filesystem::exists(sample))
    {
        DecodedAudio audio;
        CHECK(decodeAudio(sample, audio, {}));
        const auto estimate = detectBpm(audio);
        CHECK(estimate.has_value());
        if (estimate)
        {
            std::printf("  sample video: %.2f BPM, first beat %.3f s (confidence %.2f)\n", estimate->bpm,
                        estimate->firstBeat, estimate->confidence);
            CHECK(estimate->bpm >= 60.0 && estimate->bpm <= 200.0);
        }
    }
    else
    {
        std::printf("Skipped the sample video test: it isn't in assets\n");
    }

    if (failures == 0)
        std::printf("All BPM detector tests passed\n");
    return failures == 0 ? 0 : 1;
}
