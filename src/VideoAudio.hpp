#pragma once

#include "AudioDecode.hpp"

#include <SFML/Audio.hpp>

#include <mutex>
#include <optional>
#include <string>
#include <thread>

class VideoPlayer;

// Plays the audio of the video a VideoPlayer is showing, following its play, pause, seek and loop. The
// track is decoded on a background thread, so a video starts silent for a moment after it's opened.
class VideoAudio
{
public:
    ~VideoAudio();

    // Starts decoding `path`'s audio, dropping the previous video's.
    void load(const std::string& path);
    // Silences and forgets the audio.
    void clear();
    // Call once per app frame, after the player has been updated.
    void update(const VideoPlayer& player);

    void setMuted(bool muted);
    bool isMuted() const { return muted_; }
    // The video has an audio track (known once it's decoded).
    bool hasAudio() const { return sound_.has_value(); }

private:
    // How far the sound may drift from the video before it's moved back in step, in seconds.
    static constexpr double kMaxDrift = 0.12;

    std::mutex mutex_; // guards pending_
    std::optional<DecodedAudio> pending_; // decoded, waiting for update() to turn it into a sound
    bool muted_ = false;
    int lastSeekCount_ = 0;
    sf::SoundBuffer buffer_;
    std::optional<sf::Sound> sound_; // refers to buffer_, so it's always destroyed first

    std::jthread worker_; // declared last so it stops and joins before the rest is destroyed
};
