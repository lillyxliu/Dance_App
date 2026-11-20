#include "BpmDetector.hpp"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstddef>

namespace
{
constexpr double kPi = 3.14159265358979323846;
constexpr int kTargetRate = 22050; // audio is averaged down to about this rate first
constexpr int kFrameSize = 1024;   // FFT size (~46 ms at 22 kHz)
constexpr int kHop = 256;          // envelope step (~12 ms at 22 kHz)
constexpr double kMaxBinHz = 8000.0;
constexpr double kMinSeconds = 5.0;
// Prior over tempo: a log-normal centered on 120 BPM, about an octave wide.
constexpr double kPriorCenterBpm = 120.0;
constexpr double kPriorOctaves = 0.9;

// In-place radix-2 FFT; a.size() must be a power of two.
void fft(std::vector<std::complex<float>>& a)
{
    const std::size_t n = a.size();
    for (std::size_t i = 1, j = 0; i < n; ++i)
    {
        std::size_t bit = n >> 1;
        for (; j & bit; bit >>= 1)
            j ^= bit;
        j ^= bit;
        if (i < j)
            std::swap(a[i], a[j]);
    }
    for (std::size_t len = 2; len <= n; len <<= 1)
    {
        const double angle = -2.0 * kPi / static_cast<double>(len);
        const std::complex<float> step(static_cast<float>(std::cos(angle)), static_cast<float>(std::sin(angle)));
        for (std::size_t i = 0; i < n; i += len)
        {
            std::complex<float> w(1.f, 0.f);
            for (std::size_t k = 0; k < len / 2; ++k)
            {
                const std::complex<float> u = a[i + k];
                const std::complex<float> v = a[i + k + len / 2] * w;
                a[i + k] = u + v;
                a[i + k + len / 2] = u - v;
                w *= step;
            }
        }
    }
}

// Spectral flux: for each hop, how much the (log) spectrum grew since the last one. It spikes on drum
// hits and note starts. Then the slow trend is taken out, so only the spikes are left.
std::vector<float> onsetEnvelope(const std::vector<float>& audio, int rate)
{
    std::vector<float> envelope;
    if (static_cast<int>(audio.size()) < kFrameSize)
        return envelope;

    std::vector<float> window(kFrameSize);
    for (int i = 0; i < kFrameSize; ++i)
        window[i] = static_cast<float>(0.5 - 0.5 * std::cos(2.0 * kPi * i / kFrameSize));
    const int maxBin = std::min(kFrameSize / 2, static_cast<int>(kMaxBinHz * kFrameSize / rate));

    const std::size_t frames = (audio.size() - kFrameSize) / kHop + 1;
    envelope.assign(frames, 0.f);
    std::vector<std::complex<float>> buffer(kFrameSize);
    std::vector<float> previous(maxBin + 1, 0.f), current(maxBin + 1, 0.f);
    for (std::size_t f = 0; f < frames; ++f)
    {
        const float* x = audio.data() + f * kHop;
        for (int i = 0; i < kFrameSize; ++i)
            buffer[i] = {x[i] * window[i], 0.f};
        fft(buffer);
        float flux = 0.f;
        for (int k = 1; k <= maxBin; ++k)
        {
            current[k] = std::log1p(100.f * std::abs(buffer[k]));
            if (f > 0)
                flux += std::max(0.f, current[k] - previous[k]);
        }
        envelope[f] = flux;
        std::swap(previous, current);
    }

    // Subtract a moving average (about half a second wide) and keep what's above it.
    const double envelopeRate = static_cast<double>(rate) / kHop;
    const int half = std::max(1, static_cast<int>(std::lround(0.25 * envelopeRate)));
    std::vector<double> prefix(frames + 1, 0.0);
    for (std::size_t i = 0; i < frames; ++i)
        prefix[i + 1] = prefix[i] + envelope[i];
    std::vector<float> detrended(frames);
    for (std::size_t i = 0; i < frames; ++i)
    {
        const std::size_t lo = i >= static_cast<std::size_t>(half) ? i - half : 0;
        const std::size_t hi = std::min(frames, i + half + 1);
        const double mean = (prefix[hi] - prefix[lo]) / static_cast<double>(hi - lo);
        detrended[i] = static_cast<float>(std::max(0.0, envelope[i] - mean));
    }
    return detrended;
}

// The envelope at a fractional position, with a little spread so a beat a frame early or late still counts.
float sampleAround(const std::vector<float>& e, double position)
{
    const auto at = [&](double p) {
        if (p < 0.0)
            return 0.f;
        const std::size_t i = static_cast<std::size_t>(p);
        if (i + 1 >= e.size())
            return i < e.size() ? e[i] : 0.f;
        const float t = static_cast<float>(p - static_cast<double>(i));
        return e[i] * (1.f - t) + e[i + 1] * t;
    };
    return 0.5f * at(position - 1.0) + at(position) + 0.5f * at(position + 1.0);
}

// Average envelope on the beats of a grid with this period and phase (in envelope frames).
double combScore(const std::vector<float>& e, double period, double phase)
{
    double sum = 0.0;
    int count = 0;
    for (double p = phase; p < static_cast<double>(e.size()); p += period, ++count)
        sum += sampleAround(e, p);
    return count > 0 ? sum / count : 0.0;
}
}

std::optional<BpmEstimate> detectBpm(const std::vector<float>& mono, int sampleRate, double minBpm, double maxBpm)
{
    if (sampleRate <= 0 || minBpm <= 0.0 || maxBpm <= minBpm)
        return std::nullopt;
    if (static_cast<double>(mono.size()) < kMinSeconds * sampleRate)
        return std::nullopt;

    // Average down to about 22 kHz: plenty for finding beats, and cheaper.
    const int factor = std::max(1, static_cast<int>(std::lround(static_cast<double>(sampleRate) / kTargetRate)));
    const int rate = sampleRate / factor;
    std::vector<float> audio(mono.size() / factor);
    double energy = 0.0;
    for (std::size_t i = 0; i < audio.size(); ++i)
    {
        float sum = 0.f;
        for (int k = 0; k < factor; ++k)
            sum += mono[i * factor + k];
        audio[i] = sum / static_cast<float>(factor);
        energy += static_cast<double>(audio[i]) * audio[i];
    }
    if (energy / static_cast<double>(audio.size()) < 1e-8) // silence
        return std::nullopt;

    const std::vector<float> e = onsetEnvelope(audio, rate);
    const double envelopeRate = static_cast<double>(rate) / kHop;
    const auto lagFor = [&](double bpm) { return 60.0 * envelopeRate / bpm; };
    const int minLag = std::max(1, static_cast<int>(std::floor(lagFor(maxBpm))));
    const int maxLag = static_cast<int>(std::ceil(lagFor(minBpm)));
    if (e.size() < static_cast<std::size_t>(4 * maxLag))
        return std::nullopt;

    // Autocorrelation: how much the envelope looks like itself shifted by each lag. A beat period is
    // rarely a whole number of envelope frames, so the envelope is blurred a little first; otherwise a
    // tempo whose period happens to land on a whole frame (often its half-speed reading) wins unfairly.
    std::vector<float> blurred(e.size(), 0.f);
    constexpr float kBlur[] = {0.25f, 0.5f, 1.f, 0.5f, 0.25f};
    for (std::size_t i = 0; i < e.size(); ++i)
        for (int k = -2; k <= 2; ++k)
            if (const auto j = static_cast<std::ptrdiff_t>(i) + k; j >= 0 && j < static_cast<std::ptrdiff_t>(e.size()))
                blurred[i] += kBlur[k + 2] * e[static_cast<std::size_t>(j)];
    std::vector<double> ac(maxLag + 1, 0.0);
    for (int lag = minLag; lag <= maxLag && lag < static_cast<int>(blurred.size()); ++lag)
    {
        double sum = 0.0;
        for (std::size_t i = 0; i + lag < blurred.size(); ++i)
            sum += static_cast<double>(blurred[i]) * blurred[i + lag];
        ac[lag] = sum / static_cast<double>(blurred.size() - lag);
    }

    // Pick a lag by its autocorrelation, weighted by the tempo prior so the half/double-speed readings
    // lose to the one nearer 120 BPM. (Adding support from the lag's double was tried: it let repeating
    // rhythm patterns in real songs, which aren't the beat, outscore the beat.)
    int bestLag = 0;
    double bestScore = 0.0;
    for (int lag = minLag; lag <= maxLag; ++lag)
    {
        const double bpm = 60.0 * envelopeRate / lag;
        const double octaves = std::log2(bpm / kPriorCenterBpm) / kPriorOctaves;
        const double prior = std::exp(-0.5 * octaves * octaves);
        const double score = ac[lag] * prior;
        if (score > bestScore)
        {
            bestScore = score;
            bestLag = lag;
        }
    }
    if (bestLag == 0)
        return std::nullopt;

    // Refine: try tempos within 3% of that lag in small steps, each at every phase, and keep the grid
    // whose beats land on the most onset energy. That also gives where the beats fall.
    const double coarseBpm = 60.0 * envelopeRate / bestLag;
    BpmEstimate best;
    double bestComb = -1.0;
    double bestMeanOverPhases = 0.0;
    for (double bpm = coarseBpm * 0.97; bpm <= coarseBpm * 1.03; bpm += 0.05)
    {
        if (bpm < minBpm || bpm > maxBpm)
            continue;
        const double period = lagFor(bpm);
        double sum = 0.0;
        int count = 0;
        double topScore = -1.0, topPhase = 0.0;
        for (double phase = 0.0; phase < period; phase += 0.5, ++count)
        {
            const double score = combScore(e, period, phase);
            sum += score;
            if (score > topScore)
            {
                topScore = score;
                topPhase = phase;
            }
        }
        if (topScore > bestComb)
        {
            bestComb = topScore;
            bestMeanOverPhases = count > 0 ? sum / count : 0.0;
            best.bpm = bpm;
            // An onset peaks in the envelope once it's about three quarters of the way into the FFT
            // window (measured on click tracks), so that's where the beat is.
            double seconds = (topPhase * kHop + kFrameSize * 0.75) / rate;
            const double beat = 60.0 / bpm;
            while (seconds >= beat)
                seconds -= beat;
            while (seconds < 0.0)
                seconds += beat;
            best.firstBeat = seconds;
        }
    }
    if (bestComb <= 0.0)
        return std::nullopt;

    // How far the best phase stands above the average phase: about 1 for no beat, much more for a clear one.
    const double contrast = bestMeanOverPhases > 0.0 ? bestComb / bestMeanOverPhases : 1.0;
    best.confidence = std::clamp((contrast - 1.0) / 3.0, 0.0, 1.0);
    return best;
}

std::optional<BpmEstimate> detectBpm(const DecodedAudio& audio, double minBpm, double maxBpm)
{
    if (audio.channels == 0 || audio.sampleRate == 0 || audio.samples.empty())
        return std::nullopt;
    const std::size_t frames = audio.samples.size() / audio.channels;
    std::vector<float> mono(frames);
    for (std::size_t i = 0; i < frames; ++i)
    {
        float sum = 0.f;
        for (unsigned c = 0; c < audio.channels; ++c)
            sum += audio.samples[i * audio.channels + c];
        mono[i] = sum / (32768.f * static_cast<float>(audio.channels));
    }
    return detectBpm(mono, static_cast<int>(audio.sampleRate), minBpm, maxBpm);
}
