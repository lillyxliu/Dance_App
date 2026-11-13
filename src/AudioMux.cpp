#include "AudioMux.hpp"

extern "C"
{
#include <libavcodec/packet.h>
#include <libavformat/avformat.h>
#include <libavutil/error.h>
}

#include <memory>

namespace
{
struct InputCloser
{
    void operator()(AVFormatContext* c) const { avformat_close_input(&c); }
};
using Input = std::unique_ptr<AVFormatContext, InputCloser>;

struct PacketFreer
{
    void operator()(AVPacket* p) const { av_packet_free(&p); }
};
using Packet = std::unique_ptr<AVPacket, PacketFreer>;

// The file being written; closes it however muxAudio() is left.
struct Output
{
    AVFormatContext* ctx = nullptr;
    ~Output()
    {
        if (!ctx)
            return;
        avio_closep(&ctx->pb); // does nothing if the file was never opened
        avformat_free_context(ctx);
    }
};

std::string describe(int code)
{
    char text[AV_ERROR_MAX_STRING_SIZE] = "";
    av_strerror(code, text, sizeof(text));
    return text;
}

Input openInput(const std::string& path)
{
    AVFormatContext* raw = nullptr;
    if (avformat_open_input(&raw, path.c_str(), nullptr, nullptr) < 0) // paths are UTF-8, as FFmpeg expects
        return nullptr;
    Input input(raw);
    if (avformat_find_stream_info(raw, nullptr) < 0)
        return nullptr;
    return input;
}

// The next packet of stream `index`, skipping the other streams'. False at the end of the file.
bool readPacket(AVFormatContext& input, int index, AVPacket& packet)
{
    while (av_read_frame(&input, &packet) >= 0)
    {
        if (packet.stream_index == index)
            return true;
        av_packet_unref(&packet);
    }
    return false;
}

int64_t sortTime(const AVPacket& packet)
{
    return packet.dts != AV_NOPTS_VALUE ? packet.dts : packet.pts;
}

// Adds a stream to `output` that copies `from`'s. Returns it, or null if that failed.
AVStream* addCopyOf(AVFormatContext& output, const AVStream& from)
{
    AVStream* stream = avformat_new_stream(&output, nullptr);
    if (!stream || avcodec_parameters_copy(stream->codecpar, from.codecpar) < 0)
        return nullptr;
    stream->codecpar->codec_tag = 0; // let the MP4 muxer choose its own
    return stream;
}
}

MuxResult muxAudio(const std::string& videoPath, const std::string& audioSource, const std::string& outPath,
                   std::string& error)
{
    const Input video = openInput(videoPath);
    const Input audio = openInput(audioSource);
    if (!video || !audio)
    {
        error = "could not read the files to add audio";
        return MuxResult::Failed;
    }
    const int videoIndex = av_find_best_stream(video.get(), AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    const int audioIndex = av_find_best_stream(audio.get(), AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
    if (audioIndex < 0)
        return MuxResult::NoAudio;
    if (videoIndex < 0)
    {
        error = "the rendered video has no video track";
        return MuxResult::Failed;
    }
    const AVStream& videoIn = *video->streams[videoIndex];
    const AVStream& audioIn = *audio->streams[audioIndex];

    Output out;
    if (int code = avformat_alloc_output_context2(&out.ctx, nullptr, "mp4", outPath.c_str()); code < 0)
    {
        error = describe(code);
        return MuxResult::Failed;
    }
    if (avformat_query_codec(out.ctx->oformat, audioIn.codecpar->codec_id, FF_COMPLIANCE_NORMAL) == 0)
    {
        error = "the video's audio format can't be stored in an MP4";
        return MuxResult::Failed;
    }
    AVStream* videoOut = addCopyOf(*out.ctx, videoIn);
    AVStream* audioOut = addCopyOf(*out.ctx, audioIn);
    if (!videoOut || !audioOut)
    {
        error = "out of memory";
        return MuxResult::Failed;
    }
    if (int code = avio_open(&out.ctx->pb, outPath.c_str(), AVIO_FLAG_WRITE); code < 0)
    {
        error = describe(code);
        return MuxResult::Failed;
    }
    AVDictionary* options = nullptr;
    av_dict_set(&options, "movflags", "+faststart", 0); // the file starts playing before it's fully downloaded
    const int headerCode = avformat_write_header(out.ctx, &options);
    av_dict_free(&options);
    if (headerCode < 0)
    {
        error = describe(headerCode);
        return MuxResult::Failed;
    }

    // The audio keeps its place relative to the source's own video, which the render starts at time 0.
    const int sourceVideoIndex = av_find_best_stream(audio.get(), AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    int64_t audioShift = 0; // in the audio stream's time base
    if (sourceVideoIndex >= 0 && audio->streams[sourceVideoIndex]->start_time != AV_NOPTS_VALUE)
    {
        const AVStream& sourceVideo = *audio->streams[sourceVideoIndex];
        audioShift = av_rescale_q(sourceVideo.start_time, sourceVideo.time_base, audioIn.time_base);
    }
    // Audio past the end of the video is dropped, as it would play over a frozen last frame.
    const int64_t videoEnd = video->duration > 0 ? av_rescale_q(video->duration, AV_TIME_BASE_Q, audioIn.time_base)
                                                 : INT64_MAX;

    const Packet videoPacket(av_packet_alloc());
    const Packet audioPacket(av_packet_alloc());
    if (!videoPacket || !audioPacket)
    {
        error = "out of memory";
        return MuxResult::Failed;
    }
    bool haveVideo = readPacket(*video, videoIndex, *videoPacket);
    const auto readAudio = [&] {
        if (!readPacket(*audio, audioIndex, *audioPacket))
            return false;
        if (audioPacket->pts != AV_NOPTS_VALUE)
            audioPacket->pts -= audioShift;
        if (audioPacket->dts != AV_NOPTS_VALUE)
            audioPacket->dts -= audioShift;
        if (audioPacket->pts != AV_NOPTS_VALUE && audioPacket->pts >= videoEnd)
        {
            av_packet_unref(audioPacket.get());
            return false;
        }
        return true;
    };
    bool haveAudio = readAudio();

    // Write whichever comes first, so the two tracks interleave in the file.
    while (haveVideo || haveAudio)
    {
        const bool useVideo = haveVideo && (!haveAudio || av_compare_ts(sortTime(*videoPacket), videoIn.time_base,
                                                                         sortTime(*audioPacket), audioIn.time_base) <= 0);
        AVPacket& packet = useVideo ? *videoPacket : *audioPacket;
        const AVStream& in = useVideo ? videoIn : audioIn;
        const AVStream& outStream = useVideo ? *videoOut : *audioOut;
        av_packet_rescale_ts(&packet, in.time_base, outStream.time_base);
        packet.stream_index = outStream.index;
        packet.pos = -1;
        if (int code = av_interleaved_write_frame(out.ctx, &packet); code < 0)
        {
            error = describe(code);
            return MuxResult::Failed;
        }
        if (useVideo)
            haveVideo = readPacket(*video, videoIndex, *videoPacket);
        else
            haveAudio = readAudio();
    }

    if (int code = av_write_trailer(out.ctx); code < 0)
    {
        error = describe(code);
        return MuxResult::Failed;
    }
    return MuxResult::Muxed;
}
