#include "VideoAudio.hpp"

#include "VideoPlayer.hpp"

#include <algorithm>
#include <cmath>
#include <exception>
#include <utility>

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
