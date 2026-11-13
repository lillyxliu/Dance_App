#include "VideoAudio.hpp"

#include "VideoPlayer.hpp"

extern "C"
{
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/error.h>
#include <libavutil/samplefmt.h>
#include <libswresample/swresample.h>
}

#include <algorithm>
#include <cmath>
#include <exception>
#include <memory>
#include <utility>

namespace
{
struct FormatCloser
{
    void operator()(AVFormatContext* c) const { avformat_close_input(&c); }
};
struct CodecFreer
{
    void operator()(AVCodecContext* c) const { avcodec_free_context(&c); }
};
struct ResamplerFreer
{
    void operator()(SwrContext* s) const { swr_free(&s); }
};
struct PacketFreer
{
    void operator()(AVPacket* p) const { av_packet_free(&p); }
};
struct FrameFreer
{
    void operator()(AVFrame* f) const { av_frame_free(&f); }
};

// Converts `frame` (or, with null, whatever the resampler still holds) and appends it to `out`.
bool appendConverted(SwrContext& resampler, const AVFrame* frame, DecodedAudio& out,
                     std::vector<std::int16_t>& scratch)
{
    const int inSamples = frame ? frame->nb_samples : 0;
    const int capacity = swr_get_out_samples(&resampler, inSamples);
    if (capacity <= 0)
        return true;
    scratch.resize(static_cast<std::size_t>(capacity) * out.channels);
    std::uint8_t* target = reinterpret_cast<std::uint8_t*>(scratch.data());
    const int converted = swr_convert(&resampler, &target, capacity,
                                      frame ? const_cast<const std::uint8_t**>(frame->extended_data) : nullptr,
                                      inSamples);
    if (converted < 0)
        return false;
    out.samples.insert(out.samples.end(), scratch.begin(),
                       scratch.begin() + static_cast<std::ptrdiff_t>(converted) * out.channels);
    return true;
}
}

bool decodeAudio(const std::string& path, DecodedAudio& out, std::stop_token stop)
{
    out = {};
    AVFormatContext* rawFormat = nullptr;
    if (avformat_open_input(&rawFormat, path.c_str(), nullptr, nullptr) < 0) // UTF-8 path, as FFmpeg expects
        return false;
    const std::unique_ptr<AVFormatContext, FormatCloser> format(rawFormat);
    if (avformat_find_stream_info(format.get(), nullptr) < 0)
        return false;

    const int index = av_find_best_stream(format.get(), AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
    if (index < 0)
        return true; // no audio track: nothing to play
    const AVCodecParameters& parameters = *format->streams[index]->codecpar;
    const AVCodec* codec = avcodec_find_decoder(parameters.codec_id);
    if (!codec)
        return false;
    const std::unique_ptr<AVCodecContext, CodecFreer> decoder(avcodec_alloc_context3(codec));
    if (!decoder || avcodec_parameters_to_context(decoder.get(), &parameters) < 0 ||
        avcodec_open2(decoder.get(), codec, nullptr) < 0)
        return false;

    // Mono stays mono; anything else is mixed down to stereo. The sample rate is kept.
    const int sourceChannels = decoder->ch_layout.nb_channels;
    const int sampleRate = decoder->sample_rate;
    if (sourceChannels <= 0 || sampleRate <= 0)
        return false;
    out.channels = sourceChannels == 1 ? 1u : 2u;
    out.sampleRate = static_cast<unsigned>(sampleRate);

    AVChannelLayout layout{};
    av_channel_layout_default(&layout, static_cast<int>(out.channels));
    SwrContext* rawResampler = nullptr;
    const int allocated = swr_alloc_set_opts2(&rawResampler, &layout, AV_SAMPLE_FMT_S16, sampleRate,
                                              &decoder->ch_layout, decoder->sample_fmt, sampleRate, 0, nullptr);
    const std::unique_ptr<SwrContext, ResamplerFreer> resampler(rawResampler);
    av_channel_layout_uninit(&layout);
    if (allocated < 0 || swr_init(resampler.get()) < 0)
        return false;

    const std::unique_ptr<AVPacket, PacketFreer> packet(av_packet_alloc());
    const std::unique_ptr<AVFrame, FrameFreer> frame(av_frame_alloc());
    if (!packet || !frame)
        return false;

    std::vector<std::int16_t> scratch;
    // Feeds one packet (or, with null, the end of the stream) to the decoder and converts what comes out.
    const auto decode = [&](const AVPacket* in) {
        if (avcodec_send_packet(decoder.get(), in) < 0)
            return true; // a damaged packet: skip it rather than lose the whole track
        while (avcodec_receive_frame(decoder.get(), frame.get()) >= 0)
        {
            if (!appendConverted(*resampler, frame.get(), out, scratch))
                return false;
            av_frame_unref(frame.get());
        }
        return true;
    };
    while (av_read_frame(format.get(), packet.get()) >= 0)
    {
        if (stop.stop_requested())
            return false;
        const bool wanted = packet->stream_index == index;
        const bool ok = !wanted || decode(packet.get());
        av_packet_unref(packet.get());
        if (!ok)
            return false;
    }
    return decode(nullptr) && appendConverted(*resampler, nullptr, out, scratch);
}

VideoAudio::~VideoAudio() = default;

void VideoAudio::load(const std::string& path)
{
    clear();
    worker_ = std::jthread([this, path](std::stop_token stop) {
        DecodedAudio audio;
        if (!decodeAudio(path, audio, stop) || stop.stop_requested() || audio.samples.empty())
            return;
        const std::lock_guard lock(mutex_);
        pending_ = std::move(audio);
    });
}

void VideoAudio::clear()
{
    if (worker_.joinable())
    {
        worker_.request_stop();
        worker_.join();
    }
    sound_.reset();
    const std::lock_guard lock(mutex_);
    pending_.reset();
}

void VideoAudio::setMuted(bool muted)
{
    muted_ = muted;
    if (sound_)
        sound_->setVolume(muted ? 0.f : 100.f);
}

void VideoAudio::update(const VideoPlayer& player)
{
    std::optional<DecodedAudio> decoded;
    {
        const std::lock_guard lock(mutex_);
        decoded = std::exchange(pending_, std::nullopt);
    }
    if (decoded)
    {
        sound_.reset(); // it refers to the buffer about to be replaced
        const std::vector<sf::SoundChannel> channels =
            decoded->channels == 1 ? std::vector<sf::SoundChannel>{sf::SoundChannel::Mono}
                                   : std::vector<sf::SoundChannel>{sf::SoundChannel::FrontLeft,
                                                                   sf::SoundChannel::FrontRight};
        if (buffer_.loadFromSamples(decoded->samples.data(), decoded->samples.size(), decoded->channels,
                                    decoded->sampleRate, channels))
        {
            try
            {
                sound_.emplace(buffer_);
                sound_->setVolume(muted_ ? 0.f : 100.f);
                lastSeekCount_ = player.seekCount();
            }
            catch (const std::exception&)
            {
                sound_.reset(); // no audio device: the video plays silently
            }
        }
    }
    if (!sound_)
        return;

    // A jump (a seek, a frame step or the loop restarting) or a drift moves the sound to where the video is.
    const double videoTime = player.currentTime();
    const bool jumped = player.seekCount() != lastSeekCount_;
    lastSeekCount_ = player.seekCount();
    const bool soundPlaying = sound_->getStatus() == sf::SoundSource::Status::Playing;

    if (!player.isPlaying() || videoTime >= buffer_.getDuration().asSeconds())
    {
        if (soundPlaying)
            sound_->pause();
        return;
    }
    if (!soundPlaying || jumped ||
        std::abs(sound_->getPlayingOffset().asSeconds() - videoTime) > kMaxDrift)
        sound_->setPlayingOffset(sf::seconds(static_cast<float>(videoTime)));
    if (!soundPlaying)
        sound_->play();
}
