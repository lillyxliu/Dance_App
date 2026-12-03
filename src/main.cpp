#include "AppPaths.hpp"
#include "BeatTimeline.hpp"
#include "BpmDetector.hpp"
#include "Cutout.hpp"
#include "CutoutExporter.hpp"
#include "DancerCamera.hpp"
#include "FileDialog.hpp"
#include "PoseCache.hpp"
#include "PoseExtractor.hpp"
#include "PoseOverlay.hpp"
#include "PoseTimeline.hpp"
#include "ScreenRecorder.hpp"
#include "TimeFormat.hpp"
#include "TimelineWidget.hpp"
#include "VideoAudio.hpp"
#include "VideoExporter.hpp"
#include "VideoPlayer.hpp"

#include <SFML/Graphics.hpp>
#include <opencv2/imgproc.hpp>
#include <imgui-SFML.h>
#include <imgui.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <filesystem>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

namespace
{
// The controls panel without the timeline, which adds its own (adjustable) height.
constexpr float kControlsBaseHeight = 188.f;
// The video keeps at least this much height however tall the timeline is made.
constexpr float kMinVideoHeight = 120.f;
// The grab strip above the controls that resizes the timeline.
constexpr float kDividerHeight = 6.f;
// Space between the video and the mask in the split view (and in recordings of it).
constexpr float kSplitGap = 8.f;
// Taps further apart than this start a new tap-tempo measurement.
constexpr float kTapResetSeconds = 2.f;
constexpr std::size_t kMaxTaps = 8;
constexpr float kFlashRadius = 22.f;
constexpr float kFlashMargin = 12.f;
constexpr float kFlashFadeSeconds = 0.25f;
// Playback advances at most a few video frames per app frame; bigger jumps are seeks.
constexpr int kMaxPlaybackStep = 4;

// The file name of a UTF-8 path, without its folder or extension.
std::string fileStem(const std::string& path)
{
    const std::u8string stem = std::filesystem::path(std::u8string(path.begin(), path.end())).stem().u8string();
    return {stem.begin(), stem.end()};
}

// Where the video goes inside `area`: scaled to fit while keeping its aspect ratio, centered.
sf::FloatRect videoRect(const VideoPlayer& player, sf::FloatRect area)
{
    const sf::Vector2f frame(player.frameSize());
    const float scale = std::min(area.size.x / frame.x, area.size.y / frame.y);
    return {area.position + (area.size - frame * scale) / 2.f, frame * scale};
}

void drawVideo(sf::RenderWindow& window, const VideoPlayer& player, sf::FloatRect rect)
{
    sf::Sprite sprite(player.texture());
    sprite.setScale(rect.size.componentWiseDiv(sf::Vector2f(player.frameSize())));
    sprite.setPosition(rect.position);
    window.draw(sprite);
}

void fillBlack(sf::RenderTarget& target, sf::FloatRect rect)
{
    sf::RectangleShape background(rect.size);
    background.setPosition(rect.position);
    background.setFillColor(sf::Color::Black);
    target.draw(background);
}

// Centered in `pane`, over everything drawn so far.
void drawPaneHint(sf::FloatRect pane, const char* hint)
{
    const ImVec2 size = ImGui::CalcTextSize(hint);
    const ImVec2 center(pane.position.x + pane.size.x / 2.f, pane.position.y + pane.size.y / 2.f);
    ImGui::GetBackgroundDrawList()->AddText({center.x - size.x / 2.f, center.y - size.y / 2.f},
                                            IM_COL32(140, 140, 150, 255), hint);
}

// While it lives, drawing to `target` is cut off at the edges of `pane` (in window coordinates), so a
// video drawn larger than its pane (zoomed in on the dancer) doesn't spill into the next one.
class PaneClip
{
public:
    PaneClip(sf::RenderTarget& target, sf::FloatRect pane) : target_(target), saved_(target.getView())
    {
        const sf::Vector2f size(target.getSize());
        sf::View view(pane);
        view.setViewport({{pane.position.x / size.x, pane.position.y / size.y},
                          {pane.size.x / size.x, pane.size.y / size.y}});
        target.setView(view);
    }
    ~PaneClip() { target_.setView(saved_); }
    PaneClip(const PaneClip&) = delete;
    PaneClip& operator=(const PaneClip&) = delete;

private:
    sf::RenderTarget& target_;
    sf::View saved_;
};

// Where the video frame is drawn in `pane` while showing `frame`: centered on the tracked dancer and
// zoomed to them when `reframe` is on (and there's a tracked pose to follow), otherwise fit to the pane.
sf::FloatRect shownRect(const VideoPlayer& player, const PoseCache& poses, DancerCamera& camera, sf::FloatRect pane,
                        bool reframe, int frame)
{
    if (reframe)
    {
        const cv::Size frameSize(static_cast<int>(player.frameSize().x), static_cast<int>(player.frameSize().y));
        if (const auto center = camera.center(poses, frame, player.fps()))
            if (const auto shot = DancerCamera::shot(frameSize, {pane.position.x, pane.position.y, pane.size.x, pane.size.y},
                                                     *center, camera.bodyRadius(poses, frameSize)))
                return {{shot->x, shot->y}, {shot->width, shot->height}};
    }
    return videoRect(player, pane);
}

// Debug aid: a circle beside the video that lights up whenever a keyframe's frame is on
// screen, then fades, so the beat grid can be checked against the video by eye.
class KeyframeFlash
{
public:
    // Call once per app frame, after anything that may have moved the playhead.
    void update(const VideoPlayer& player, const BeatTimeline& beats, float dt)
    {
        brightness_ = std::max(0.f, brightness_ - dt / kFlashFadeSeconds);

        // Playback can pass several video frames in one app frame, so check the skipped ones
        // too and no beat is missed. After a seek or a step back, only the frame now showing.
        const int frame = player.currentFrame();
        const bool playedForward = frame > lastFrame_ && frame - lastFrame_ <= kMaxPlaybackStep;
        const int first = playedForward ? lastFrame_ + 1 : frame;
        lastFrame_ = frame;

        for (const Keyframe& k : beats.keyframes())
        {
            const int keyframeFrame = frameForTime(k.time, player.fps(), player.frameCount());
            if (keyframeFrame > frame)
                break;
            if (keyframeFrame >= first)
            {
                brightness_ = 1.f;
                count_ = BeatTimeline::countInEight(k.beat);
            }
        }
    }

    // Draws to the right of the video, or inside its top-right corner when there's no room.
    void draw(ImDrawList* dl, sf::FloatRect video, sf::FloatRect area) const
    {
        const float videoRight = video.position.x + video.size.x;
        const bool roomBeside = area.position.x + area.size.x - videoRight >= 2.f * (kFlashMargin + kFlashRadius);
        const float offset = kFlashMargin + kFlashRadius;
        const ImVec2 center(roomBeside ? videoRight + offset : videoRight - offset, video.position.y + offset);

        const auto alpha = static_cast<int>(brightness_ * 255.f);
        dl->AddCircleFilled(center, kFlashRadius, IM_COL32(255, 240, 140, alpha));
        dl->AddCircle(center, kFlashRadius, IM_COL32(255, 255, 255, 90), 0, 2.f); // visible when unlit
        if (brightness_ > 0.f)
        {
            char label[4];
            std::snprintf(label, sizeof(label), "%d", count_);
            const ImVec2 size = ImGui::CalcTextSize(label);
            dl->AddText({center.x - size.x / 2.f, center.y - size.y / 2.f}, IM_COL32(20, 20, 24, alpha), label);
        }
    }

private:
    int lastFrame_ = -1;
    float brightness_ = 0.f; // 1 while a keyframe is on screen, then fades to 0
    int count_ = 1;          // beat within the 8-count of the last keyframe shown
};

// Records tap times and estimates BPM from the average interval between them.
class TapTempo
{
public:
    // Returns the BPM estimate once there are at least two taps, otherwise 0.
    double tap()
    {
        const float now = clock_.getElapsedTime().asSeconds();
        if (!taps_.empty() && now - taps_.back() > kTapResetSeconds)
            taps_.clear();
        taps_.push_back(now);
        if (taps_.size() > kMaxTaps)
            taps_.erase(taps_.begin());
        if (taps_.size() < 2)
            return 0.0;
        return 60.0 * (taps_.size() - 1) / (taps_.back() - taps_.front());
    }
    std::size_t count() const { return taps_.size(); }

private:
    sf::Clock clock_;
    std::vector<float> taps_;
};

// Works out a video's BPM and first beat from its music, in the background (decoding the whole audio
// track takes a moment).
class BpmDetection
{
public:
    ~BpmDetection() { cancel(); }

    void start(const std::string& path)
    {
        cancel();
        running_ = true;
        worker_ = std::jthread([this, path](std::stop_token stop) {
            DecodedAudio audio;
            std::optional<BpmEstimate> estimate;
            std::string message;
            if (!decodeAudio(path, audio, stop))
                message = "Could not read the video's audio";
            else if (audio.samples.empty())
                message = "This video has no audio to find the beat in";
            else if (!(estimate = detectBpm(audio)))
                message = "No steady beat found in the audio";
            if (stop.stop_requested())
                return;
            {
                std::lock_guard lock(mutex_);
                result_ = estimate;
                message_ = std::move(message);
                finished_ = true;
            }
            running_ = false;
        });
    }

    void cancel()
    {
        if (worker_.joinable())
        {
            worker_.request_stop();
            worker_.join();
        }
        running_ = false;
        std::lock_guard lock(mutex_);
        finished_ = false;
    }

    bool isRunning() const { return running_; }

    // Once per finished detection: true, with the estimate (or, if there's none, why in `message`).
    bool takeResult(std::optional<BpmEstimate>& estimate, std::string& message)
    {
        std::lock_guard lock(mutex_);
        if (!finished_)
            return false;
        finished_ = false;
        estimate = result_;
        message = message_;
        return true;
    }

private:
    std::atomic<bool> running_{false};
    std::mutex mutex_; // guards the result
    bool finished_ = false;
    std::optional<BpmEstimate> result_;
    std::string message_;
    std::jthread worker_; // declared last so it stops and joins before the rest is destroyed
};

// The pose lane in the live view: PoseTimeline's layout, painted with SFML (the exports paint the same
// layout with OpenCV). Silhouettes only, so it needs no video frames and stays instant.
class LiveLane
{
public:
    // Rebuilds the lane's pictures when the poses, the keyframes or the lane's rate have changed.
    void refresh(const BeatTimeline& beats, const PoseCache& poses, double fps, int frameCount, cv::Size frameSize,
                 int stride)
    {
        const auto key = std::make_tuple(poses.revision(), beats.revision(), stride, frameSize.width, frameSize.height);
        if (key == key_)
            return;
        key_ = key;
        lane_ = PoseTimeline::build(beats, poses, fps, frameCount, frameSize, stride, false);
        textures_.clear();
        textures_.resize(lane_.size());
        for (std::size_t i = 0; i < lane_.size(); ++i)
        {
            const cv::Mat& bgra = lane_.pictogram(i).image.bgra;
            cv::Mat rgba;
            cv::cvtColor(bgra, rgba, cv::COLOR_BGRA2RGBA);
            if (textures_[i].resize({static_cast<unsigned>(rgba.cols), static_cast<unsigned>(rgba.rows)}))
            {
                textures_[i].update(rgba.data);
                textures_[i].setSmooth(true);
            }
        }
    }

    // Paints the lane in the bottom-right corner of `area` (window coordinates) at `now` seconds.
    void draw(sf::RenderTarget& target, sf::FloatRect area, double now) const
    {
        const PoseTimeline::Layout l = lane_.layout({static_cast<int>(area.size.x), static_cast<int>(area.size.y)}, now);
        if (l.ring == 0)
            return;
        const sf::Vector2f origin = area.position + sf::Vector2f(static_cast<float>(l.lane.x), static_cast<float>(l.lane.y));
        const auto at = [&](float x, float y) { return origin + sf::Vector2f(x, y); };
        const float h = static_cast<float>(l.lane.height);
        const sf::Color accent(236, 60, 156);

        sf::RectangleShape bar({static_cast<float>(l.lane.width), h});
        bar.setPosition(origin);
        bar.setFillColor(sf::Color(22, 16, 28, 158));
        target.draw(bar);

        const sf::Vector2f ring(static_cast<float>(l.target.x), static_cast<float>(l.target.y));
        sf::RectangleShape track({static_cast<float>(l.lane.width) - h * 0.25f - ring.x, 1.f});
        track.setPosition(at(ring.x, ring.y));
        track.setFillColor(sf::Color(120, 110, 120));
        target.draw(track);
        const float tick = std::max(3.f, h * 0.07f);
        for (const int x : l.ticks)
        {
            sf::RectangleShape t({2.f, 2.f * tick});
            t.setPosition(at(static_cast<float>(x) - 1.f, ring.y - tick));
            t.setFillColor(sf::Color(170, 160, 170));
            target.draw(t);
        }

        if (l.glow > 0.0)
        {
            const float r = static_cast<float>(l.ring) + h * 0.06f;
            sf::CircleShape lit(r);
            lit.setOrigin({r, r});
            lit.setPosition(at(ring.x, ring.y));
            lit.setFillColor(sf::Color(accent.r, accent.g, accent.b, static_cast<std::uint8_t>(140 * l.glow)));
            target.draw(lit);
        }
        sf::CircleShape circle(static_cast<float>(l.ring));
        circle.setOrigin({static_cast<float>(l.ring), static_cast<float>(l.ring)});
        circle.setPosition(at(ring.x, ring.y));
        circle.setFillColor(sf::Color::Transparent);
        circle.setOutlineThickness(-(2.f + 3.f * static_cast<float>(l.glow)));
        circle.setOutlineColor(l.glow > 0.0 ? accent : sf::Color::White);
        target.draw(circle);

        // The poses, kept inside the lane.
        PaneClip clip(target, {origin, {static_cast<float>(l.lane.width), h}});
        for (const PoseTimeline::Layout::Item& item : l.items)
        {
            const sf::Texture& texture = textures_[item.pictogram];
            if (texture.getSize().x == 0)
                continue;
            sf::Sprite sprite(texture);
            sprite.setPosition(at(static_cast<float>(item.rect.x), static_cast<float>(item.rect.y)));
            sprite.setScale({static_cast<float>(item.rect.width) / texture.getSize().x,
                             static_cast<float>(item.rect.height) / texture.getSize().y});
            sprite.setColor(sf::Color(255, 255, 255, static_cast<std::uint8_t>(255 * item.opacity)));
            target.draw(sprite);
        }
    }

private:
    PoseTimeline lane_;
    std::vector<sf::Texture> textures_;
    std::tuple<unsigned, unsigned, int, int, int> key_{~0u, ~0u, 0, 0, 0};
};

// A UTF-8 path as a filesystem path, and back.
std::filesystem::path toPath(const std::string& utf8)
{
    return std::filesystem::path(std::u8string(utf8.begin(), utf8.end()));
}
std::string toUtf8(const std::filesystem::path& path)
{
    const std::u8string s = path.u8string();
    return {s.begin(), s.end()};
}
}

int main(int argc, char* argv[])
{
    sf::RenderWindow window(sf::VideoMode({1280, 800}), "Dance App");
    window.setFramerateLimit(60);
    if (!ImGui::SFML::Init(window))
        return 1;
    ImGui::GetIO().IniFilename = nullptr; // fixed layout, nothing worth saving

    VideoPlayer player;
    VideoAudio videoAudio;
    BeatTimeline beats;
    TimelineView timelineView;
    TapTempo tapTempo;
    KeyframeFlash keyframeFlash;
    bool showKeyframeFlash = false;
    PoseCache poses;
    PoseExtractor poseExtractor(modelsDir());
    MaskOverlay maskOverlay;      // tint over the video
    MaskOverlay splitMaskOverlay; // the split view's mask pane, which may show a different frame's pose
    bool showSkeleton = true;
    bool showMask = false;
    bool showSplit = false;
    bool holdSplitMask = false;
    // What each view shows, and whether it's reframed to follow the tracked dancer. The main view's
    // skeleton and mask are showSkeleton and showMask.
    bool mainVideo = true;
    bool reframeMain = false;
    bool showLane = false;   // the Just Dance-style pose lane over the video (and in exports)
    int laneStride = 2;      // the lane shows every Nth beat's pose
    LiveLane liveLane;
    bool paneVideo = false;
    bool paneMask = true;
    bool paneCutout = false; // the mask is drawn as the dancer's own pixels, cut out of the frame
    bool paneSkeleton = false;
    bool reframePane = false;
    // Cutouts of the frames shown so far that have a mask, so a held keyframe's cutout can still be shown
    // after the video has moved past its frame. Dropped whenever the poses change.
    std::map<int, Cutout> cutoutCache;
    unsigned cutoutCacheRevision = 0;
    constexpr std::size_t kMaxCachedCutouts = 128;
    CutoutOverlay splitCutoutOverlay;
    CutoutExporter cutoutExporter;
    DancerCamera dancerCamera;
    bool trackDancer = false;
    // The dancers clicked on, in frame order: each one is followed from its frame until the next pick.
    std::vector<TrackSeed> trackSeeds;
    ScreenRecorder screenRecorder(static_cast<int>(kSplitGap));
    VideoExporter videoExporter(static_cast<int>(kSplitGap));
    float timelineHeight = kTimelineDefaultHeight;
    double bpmEdit = beats.bpm();
    BpmDetection bpmDetection;
    std::string bpmNote; // what the last BPM detection found
    std::string statusMessage;
    const std::string samplePath = std::string(DANCE_APP_ASSETS_DIR) + "/how-difficult-is-tiktack-illit-mirrored-kpop-illit-tiktak-ailris-ytmp4.savetube.vip.mp4";
    sf::Clock deltaClock;

    auto loadVideo = [&](const std::string& path) {
        screenRecorder.stop();
        videoExporter.cancel(); // it reads the old video and the poses about to be cleared
        cutoutExporter.cancel();
        bpmDetection.cancel();
        bpmNote.clear();
        poseExtractor.reset();
        poses.clear();
        trackSeeds.clear();
        cutoutCache.clear();
        maskOverlay.invalidate();
        splitMaskOverlay.invalidate();
        splitCutoutOverlay.invalidate();
        videoAudio.clear();
        if (player.open(path))
        {
            videoAudio.load(path);
            statusMessage.clear();
            beats.reset(player.duration());
            timelineView = {};
            window.setTitle("Dance App - " + std::filesystem::path(path).filename().string());
        }
        else
        {
            statusMessage = "Could not open video: " + path;
        }
    };

    // The start time of the frame currently on screen (during playback currentTime()
    // is slightly ahead of the displayed frame).
    auto displayedFrameTime = [&] { return player.currentFrame() / player.fps(); };

    auto jumpToKeyframe = [&](int direction) {
        const auto& keyframes = beats.keyframes();
        if (keyframes.empty())
            return;
        const double t = player.currentTime();
        const int current = beats.keyframeAt(t);
        int target = current + 1;
        if (direction < 0)
        {
            // Going back from partway past a keyframe lands on that keyframe first.
            const bool pastCurrent = current >= 0 && t - keyframes[current].time > 0.5 / player.fps();
            target = pastCurrent ? current : current - 1;
        }
        if (target >= 0 && target < static_cast<int>(keyframes.size()))
            player.seek(keyframes[target].time);
    };

    // The frames following a dancer has to cover: first keyframe to last, and any frame a dancer was
    // picked on that's outside them.
    auto trackingSpan = [&] {
        FrameSpan span = keyframeSpan(beats, player.fps(), player.frameCount());
        for (const TrackSeed& seed : trackSeeds)
        {
            span.first = span.empty() ? seed.frame : std::min(span.first, seed.frame);
            span.last = span.empty() ? seed.frame : std::max(span.last, seed.frame);
        }
        return span;
    };

    // Forgets every pose (and what was drawn from them), e.g. when tracking has to start over.
    auto clearPoses = [&] {
        poseExtractor.reset();
        poses.clear();
        maskOverlay.invalidate();
        splitMaskOverlay.invalidate();
        splitCutoutOverlay.invalidate();
        cutoutCache.clear();
    };

    // Find poses for every keyframe that doesn't have one yet (in the background); or, when following a
    // dancer, for every frame from the first keyframe to the last.
    auto detectPoses = [&] {
        // The exporter reads the poses as it renders, so they mustn't change under it.
        if (!player.isOpen() || poseExtractor.isRunning() || videoExporter.isRunning())
            return;
        if (trackDancer)
        {
            const FrameSpan span = trackingSpan();
            if (untrackedFrameCount(span, poses) > 0)
                poseExtractor.startTracking(player.path(), span, trackSeeds,
                                            keyframeFrames(beats, player.fps(), player.frameCount()));
            return;
        }
        auto frames = missingKeyframeFrames(beats, poses, player.fps(), player.frameCount());
        if (!frames.empty())
            poseExtractor.start(player.path(), std::move(frames));
    };

    // Asks where to save, then records from the next frame drawn; or stops the recording.
    auto toggleRecording = [&] {
        if (screenRecorder.isRecording())
        {
            screenRecorder.stop();
            return;
        }
        if (!player.isOpen())
            return;
        if (auto path = saveVideoFileDialog(window.getNativeHandle(), fileStem(player.path()) + " - pose.mp4",
                                            "Save Recording As"))
            screenRecorder.start(*path);
        deltaClock.restart(); // the dialog blocks the app; don't let playback jump ahead by however long it was open
    };

    // Asks where to save, then renders the whole video with the overlays currently switched on.
    auto exportVideo = [&] {
        if (!player.isOpen() || videoExporter.isBusy() || poseExtractor.isRunning())
            return;
        if (auto path = saveVideoFileDialog(window.getNativeHandle(), fileStem(player.path()) + " - export.mp4",
                                            "Export Video As"))
        {
            const VideoExporter::View view{showSkeleton, showMask, showSplit, holdSplitMask, paneCutout, showLane,
                                           laneStride};
            videoExporter.start(player.path(), *path, view, beats); // a failure shows in the export row
        }
        deltaClock.restart();
    };

    // Saves the dancer cut out of every keyframe that has a pose with a mask, as transparent PNGs in a
    // folder beside the video ("<video name> cutouts").
    auto saveCutouts = [&] {
        if (!player.isOpen() || poseExtractor.isRunning() || cutoutExporter.isRunning())
            return;
        std::vector<CutoutFrame> frames;
        const auto& keyframes = beats.keyframes();
        for (std::size_t i = 0; i < keyframes.size(); ++i)
        {
            const int frame = frameForTime(keyframes[i].time, player.fps(), player.frameCount());
            const Pose* pose = poses.find(frame);
            if (!pose || pose->mask.empty() || (!frames.empty() && frames.back().frame == frame))
                continue;
            char name[64];
            std::snprintf(name, sizeof(name), "cutout %03d - count %d-%d", static_cast<int>(i) + 1,
                          BeatTimeline::eightCount(keyframes[i].beat), BeatTimeline::countInEight(keyframes[i].beat));
            frames.push_back({frame, *pose, name});
        }
        if (frames.empty())
        {
            statusMessage = "No keyframe has a pose yet: detect poses first, then save the cutouts.";
            return;
        }
        statusMessage.clear();
        const std::filesystem::path video = toPath(player.path());
        cutoutExporter.start(player.path(), std::move(frames),
                             video.parent_path() / (video.stem().u8string() + u8" cutouts"));
    };

    // Picks the dancer at `point` (normalized to the frame) to follow from the frame on screen. The first
    // pick starts tracking over. A later one (say, after two dancers crossed and tracking jumped to the
    // wrong one) only redoes the stretch from here to the next pick.
    auto pickDancer = [&](cv::Point2f point) {
        const int frame = player.currentFrame();
        const bool startOver = trackSeeds.empty() || poseExtractor.isRunning() || frame < trackSeeds.front().frame;
        std::erase_if(trackSeeds, [&](const TrackSeed& s) { return s.frame == frame; });
        trackSeeds.push_back({frame, point});
        std::sort(trackSeeds.begin(), trackSeeds.end(),
                  [](const TrackSeed& a, const TrackSeed& b) { return a.frame < b.frame; });
        if (startOver)
        {
            clearPoses();
            detectPoses();
            return;
        }
        const auto next = std::upper_bound(trackSeeds.begin(), trackSeeds.end(), frame,
                                           [](int f, const TrackSeed& s) { return f < s.frame; });
        const FrameSpan stretch{frame, next != trackSeeds.end() ? next->frame - 1 : trackingSpan().last};
        poses.erase(stretch);
        maskOverlay.invalidate();
        splitMaskOverlay.invalidate();
        splitCutoutOverlay.invalidate();
        poseExtractor.startTracking(player.path(), stretch, trackSeeds,
                                    keyframeFrames(beats, player.fps(), player.frameCount()));
    };

    if (argc > 1)
        loadVideo(argv[1]);

    while (window.isOpen())
    {
        while (const std::optional event = window.pollEvent())
        {
            ImGui::SFML::ProcessEvent(window, *event);

            if (event->is<sf::Event::Closed>())
                window.close();

            if (const auto* resized = event->getIf<sf::Event::Resized>())
                window.setView(sf::View(sf::FloatRect({0.f, 0.f}, sf::Vector2f(resized->size))));

            if (const auto* key = event->getIf<sf::Event::KeyPressed>(); key && !ImGui::GetIO().WantCaptureKeyboard)
            {
                switch (key->code)
                {
                case sf::Keyboard::Key::Space:
                    player.togglePlay();
                    break;
                case sf::Keyboard::Key::Left:
                    key->shift ? player.stepFrames(-1) : jumpToKeyframe(-1);
                    break;
                case sf::Keyboard::Key::Right:
                    key->shift ? player.stepFrames(1) : jumpToKeyframe(1);
                    break;
                case sf::Keyboard::Key::S:
                    if (player.isOpen())
                        beats.setStartTime(displayedFrameTime());
                    break;
                case sf::Keyboard::Key::T:
                    if (const double bpm = tapTempo.tap(); bpm > 0.0)
                        bpmEdit = bpm;
                    break;
                case sf::Keyboard::Key::F:
                    showKeyframeFlash = !showKeyframeFlash;
                    break;
                case sf::Keyboard::Key::P:
                    detectPoses();
                    break;
                case sf::Keyboard::Key::L:
                    showLane = !showLane;
                    break;
                case sf::Keyboard::Key::B:
                    if (player.isOpen() && !bpmDetection.isRunning())
                        bpmDetection.start(player.path());
                    break;
                case sf::Keyboard::Key::O:
                    showSkeleton = !showSkeleton;
                    break;
                case sf::Keyboard::Key::M:
                    showSplit = !showSplit;
                    break;
                case sf::Keyboard::Key::H:
                    holdSplitMask = !holdSplitMask;
                    break;
                case sf::Keyboard::Key::R:
                    toggleRecording();
                    break;
                default:
                    break;
                }
            }
        }

        const sf::Time dt = deltaClock.restart();
        ImGui::SFML::Update(window, dt);
        player.update(dt.asSeconds());
        videoAudio.update(player);
        poseExtractor.drainResults(poses);
        videoExporter.update(poses);
        {
            std::optional<BpmEstimate> estimate;
            std::string message;
            if (bpmDetection.takeResult(estimate, message))
            {
                if (estimate)
                {
                    bpmEdit = estimate->bpm; // applied to the grid by the BPM field below
                    beats.setStartTime(estimate->firstBeat);
                    char note[160];
                    std::snprintf(note, sizeof(note), "Detected %.2f BPM, first beat at %.3f s%s", estimate->bpm,
                                  estimate->firstBeat,
                                  estimate->confidence < 0.2 ? " (the beat isn't clear: check it by ear)" : "");
                    bpmNote = note;
                    statusMessage.clear();
                }
                else
                {
                    bpmNote = message;
                    statusMessage = message;
                }
            }
        }

        const sf::Vector2f windowSize(window.getSize());
        // The controls fill the bottom of the window, as tall as the timeline needs; the video gets the rest.
        timelineHeight = std::clamp(timelineHeight, kTimelineDefaultHeight,
                                    std::max(kTimelineDefaultHeight, windowSize.y - kControlsBaseHeight - kMinVideoHeight));
        const float controlsTop = windowSize.y - kControlsBaseHeight - timelineHeight;

        // ---- Controls panel, pinned to the bottom of the window ----
        ImGui::SetNextWindowPos({0.f, controlsTop});
        ImGui::SetNextWindowSize({windowSize.x, windowSize.y - controlsTop});
        ImGui::Begin("Controls", nullptr,
                     ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                         ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
                         ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoScrollbar);

        // Row 1: file + transport
        if (ImGui::Button("Open Video..."))
        {
            if (auto path = openVideoFileDialog(window.getNativeHandle()))
                loadVideo(*path);
        }
        ImGui::SameLine();
        if (std::filesystem::exists(samplePath) && ImGui::Button("Load Sample"))
            loadVideo(samplePath);

        if (player.isOpen())
        {
            ImGui::SameLine();
            if (ImGui::Button(player.isPlaying() ? "Pause" : "Play", {70.f, 0.f}))
                player.togglePlay();
            ImGui::SameLine();
            bool loop = player.isLooping();
            if (ImGui::Checkbox("Loop", &loop))
                player.setLooping(loop);
            ImGui::SameLine();
            bool muted = videoAudio.isMuted();
            if (ImGui::Checkbox("Mute", &muted))
                videoAudio.setMuted(muted);

            ImGui::SameLine();
            const bool recording = screenRecorder.isRecording();
            if (recording)
            {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.72f, 0.14f, 0.14f, 1.f));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.86f, 0.2f, 0.2f, 1.f));
            }
            if (ImGui::Button(recording ? "Stop recording (R)" : "Record (R)"))
                toggleRecording();
            if (recording)
                ImGui::PopStyleColor(2);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Record the video (and the mask beside it in split view) to an MP4 as it plays.\n"
                                  "Pausing pauses the recording.");
            const Mp4Writer& recordingFile = screenRecorder.writer();
            if (recording)
            {
                ImGui::SameLine();
                ImGui::TextColored({1.f, 0.35f, 0.35f, 1.f}, "REC %s",
                                   formatTime(recordingFile.frameCount() / recordingFile.fps()).c_str());
            }
            else if (recordingFile.state() == Mp4Writer::State::Saving)
            {
                ImGui::SameLine();
                ImGui::TextDisabled("Saving...");
            }
            else if (!recordingFile.path().empty())
            {
                ImGui::SameLine();
                ImGui::TextDisabled("Recording saved");
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("%s", recordingFile.path().c_str());
            }

            ImGui::SameLine();
            ImGui::Checkbox("Flash keyframes (F)", &showKeyframeFlash);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Debug: light a circle beside the video on every keyframe");
            ImGui::SameLine(0.f, 20.f);
            ImGui::Text("%s / %s   frame %d / %d", formatTime(player.currentTime(), true).c_str(),
                        formatTime(player.duration()).c_str(), player.currentFrame() + 1, player.frameCount());

            const int current = beats.keyframeAt(player.currentTime());
            ImGui::SameLine(0.f, 20.f);
            if (current >= 0)
            {
                const int beat = beats.keyframes()[current].beat;
                ImGui::TextColored({1.f, 0.94f, 0.55f, 1.f}, "8-count %d  |  beat %d", BeatTimeline::eightCount(beat),
                                   BeatTimeline::countInEight(beat));
            }
            else
            {
                ImGui::TextDisabled("before start beat");
            }

            // Row 2: beat grid
            ImGui::SetNextItemWidth(130.f);
            ImGui::InputDouble("BPM", &bpmEdit, 1.0, 10.0, "%.2f");
            // Apply typed values when the field is not being edited, so half-typed numbers
            // like "1" (from "120") don't rebuild the grid.
            if (!ImGui::IsItemActive())
            {
                if (bpmEdit != beats.bpm())
                    beats.setBpm(bpmEdit);
                bpmEdit = beats.bpm();
            }
            ImGui::SameLine();
            if (ImGui::Button("x2"))
                bpmEdit = beats.bpm() * 2.0;
            ImGui::SameLine();
            if (ImGui::Button("/2"))
                bpmEdit = beats.bpm() / 2.0;
            ImGui::SameLine();
            if (ImGui::Button("Tap"))
            {
                if (const double bpm = tapTempo.tap(); bpm > 0.0)
                    bpmEdit = bpm;
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Tap along to the music (or press T) to estimate the BPM");
            ImGui::SameLine();
            ImGui::BeginDisabled(bpmDetection.isRunning());
            if (ImGui::Button(bpmDetection.isRunning() ? "Detecting...###detectbpm" : "Detect BPM (B)###detectbpm"))
                bpmDetection.start(player.path());
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("Work out the BPM and the first beat from the music, and set the beat grid to them.\n"
                                  "It may pick half or double the tempo you dance to: use x2 or /2 if so.%s%s",
                                  bpmNote.empty() ? "" : "\n\nLast result: ", bpmNote.c_str());

            ImGui::SameLine(0.f, 24.f);
            const double frameSeconds = 1.0 / player.fps();
            double start = beats.startTime();
            const double startMin = 0.0, startMax = player.duration();
            ImGui::SetNextItemWidth(110.f);
            if (ImGui::DragScalar("##start", ImGuiDataType_Double, &start, 0.005f, &startMin, &startMax, "%.3f s"))
            {
                beats.setStartTime(start);
                player.seek(beats.startTime());
            }
            ImGui::SameLine(0.f, 4.f);
            if (ImGui::ArrowButton("##start_back", ImGuiDir_Left))
            {
                beats.setStartTime(beats.startTime() - frameSeconds);
                player.seek(beats.startTime());
            }
            ImGui::SameLine(0.f, 2.f);
            if (ImGui::ArrowButton("##start_fwd", ImGuiDir_Right))
            {
                beats.setStartTime(beats.startTime() + frameSeconds);
                player.seek(beats.startTime());
            }
            ImGui::SameLine();
            ImGui::TextUnformatted("Start beat");
            ImGui::SameLine();
            if (ImGui::Button("Set to playhead (S)"))
                beats.setStartTime(displayedFrameTime());

            ImGui::SameLine(0.f, 24.f);
            ImGui::BeginDisabled(beats.movedCount() == 0);
            if (ImGui::Button("Reset moved keyframes"))
                beats.resetAllKeyframes();
            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::TextDisabled("%d keyframes, %d moved", static_cast<int>(beats.keyframes().size()),
                                beats.movedCount());

            // Row 3: poses
            const FrameSpan span = trackingSpan();
            // What's left to find: frames of the span when following a dancer, otherwise keyframes.
            const int needed = trackDancer ? span.size() : static_cast<int>(beats.keyframes().size());
            const int missing =
                trackDancer ? untrackedFrameCount(span, poses)
                            : static_cast<int>(missingKeyframeFrames(beats, poses, player.fps(), player.frameCount()).size());
            ImGui::Checkbox("Track dancer", &trackDancer);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Follow one dancer through every frame (so they're followed as they move, and in a\n"
                                  "group). Click a dancer in the video to pick who; otherwise the first person found.\n"
                                  "Detecting poses takes longer.\n\n"
                                  "If tracking jumps to someone else (say, when two dancers cross), go to a keyframe\n"
                                  "after that (Left/Right arrows) and click the right dancer: tracking restarts there\n"
                                  "with them, up to your next pick. Earlier frames are kept.");
            if (trackDancer && !trackSeeds.empty())
            {
                ImGui::SameLine();
                ImGui::TextDisabled("%d pick%s", static_cast<int>(trackSeeds.size()), trackSeeds.size() == 1 ? "" : "s");
                const bool pickHere = std::any_of(trackSeeds.begin(), trackSeeds.end(), [&](const TrackSeed& s) {
                    return s.frame == player.currentFrame();
                });
                ImGui::BeginDisabled(videoExporter.isRunning());
                if (pickHere)
                {
                    ImGui::SameLine();
                    if (ImGui::SmallButton("Remove pick here"))
                    {
                        std::erase_if(trackSeeds, [&](const TrackSeed& s) { return s.frame == player.currentFrame(); });
                        clearPoses(); // the stretch it started now belongs to the pick before it: redo it all
                        detectPoses();
                    }
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("Clear picks"))
                {
                    trackSeeds.clear();
                    clearPoses();
                }
                ImGui::EndDisabled();
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip("Forget every dancer picked, and the tracking done so far");
            }
            ImGui::SameLine();
            if (poseExtractor.isRunning())
            {
                const int done = poseExtractor.done(), total = poseExtractor.total();
                char progress[48];
                std::snprintf(progress, sizeof(progress), "Detecting poses %d / %d", done, total);
                ImGui::ProgressBar(total > 0 ? static_cast<float>(done) / total : 0.f, {260.f, 0.f}, progress);
                ImGui::SameLine();
                if (ImGui::Button("Cancel"))
                    poseExtractor.cancel();
            }
            else
            {
                char label[64];
                if (trackDancer)
                    std::snprintf(label, sizeof(label), "Track dancer in %d frames (P)###detect", missing);
                else
                    std::snprintf(label, sizeof(label), "Detect poses for %d keyframes (P)###detect", missing);
                ImGui::BeginDisabled(missing == 0 || videoExporter.isRunning());
                if (ImGui::Button(missing > 0 ? label : trackDancer ? "Dancer tracked###detect"
                                                                    : "All keyframes have poses###detect"))
                    detectPoses();
                ImGui::EndDisabled();
            }
            ImGui::SameLine(0.f, 20.f);
            ImGui::TextDisabled(trackDancer ? "%d / %d frames tracked" : "%d / %d keyframes have poses", needed - missing,
                                needed);
            ImGui::SameLine(0.f, 20.f);
            ImGui::Checkbox("Split view (M)", &showSplit);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Show the video on the left and only the pose model's segmentation mask on the right");
            ImGui::SameLine();
            ImGui::BeginDisabled(!showSplit);
            ImGui::Checkbox("Hold mask (H)", &holdSplitMask);
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("Split view: keep each keyframe's mask up until the next keyframe");
            if (const std::string error = poseExtractor.error(); !error.empty())
            {
                ImGui::SameLine(0.f, 20.f);
                ImGui::TextColored({1.f, 0.4f, 0.4f, 1.f}, "%s", error.c_str());
            }

            // Row 4: what each view shows. Reframe keeps the tracked dancer in the middle of the view, so
            // only their movement is seen (Video off and Skeleton on shows just the poses).
            const char* reframeTip = "Follow the tracked dancer: keep them in the middle of the view and zoomed to them, so\n"
                                     "their own movement is what you see, not their travel across the stage or formation.\n"
                                     "Needs Track dancer's poses. Recordings include it; exports don't yet.";
            ImGui::TextUnformatted("Main view:");
            ImGui::SameLine();
            ImGui::Checkbox("Video##main", &mainVideo);
            ImGui::SameLine();
            ImGui::Checkbox("Skeleton (O)##main", &showSkeleton);
            ImGui::SameLine();
            ImGui::Checkbox("Mask##main", &showMask);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Tint the dancer using the pose model's segmentation (closer limbs are brighter)");
            ImGui::SameLine();
            ImGui::Checkbox("Reframe##main", &reframeMain);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", reframeTip);
            ImGui::SameLine();
            ImGui::Checkbox("Pose lane (L)", &showLane);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Like Just Dance: the coming poses slide along a lane in the bottom-right corner and\n"
                                  "reach the ring on their beat. Exports include it. Right-click a keyframe on the\n"
                                  "timeline to leave its pose off the lane.");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(118.f);
            const char* strides[] = {"Every beat", "Every 2nd beat", "Every 4th beat"};
            int strideIndex = laneStride == 1 ? 0 : laneStride == 2 ? 1 : 2;
            ImGui::BeginDisabled(!showLane);
            if (ImGui::Combo("##lanestride", &strideIndex, strides, 3))
                laneStride = strideIndex == 0 ? 1 : strideIndex == 1 ? 2 : 4;
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("How many poses the lane shows: fewer means they're spread out and move more slowly");
            ImGui::SameLine(0.f, 28.f);
            ImGui::BeginDisabled(!showSplit);
            ImGui::TextUnformatted("Split pane:");
            ImGui::SameLine();
            ImGui::Checkbox("Video##pane", &paneVideo);
            ImGui::SameLine();
            ImGui::Checkbox("Mask##pane", &paneMask);
            ImGui::SameLine();
            ImGui::BeginDisabled(!paneMask);
            ImGui::Checkbox("Cutout##pane", &paneCutout);
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("Show the dancer's own pixels, cut out of the frame with the mask, instead of the\n"
                                  "colored mask. Exports use it too.");
            ImGui::SameLine();
            ImGui::Checkbox("Skeleton##pane", &paneSkeleton);
            ImGui::SameLine();
            ImGui::Checkbox("Reframe##pane", &reframePane);
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("%s", reframeTip);

            // Row 5: export (the whole video, rendered offline; separate from recording)
            if (videoExporter.isRunning())
            {
                const int done = videoExporter.done(), total = videoExporter.total();
                char progress[48];
                std::snprintf(progress, sizeof(progress), "Exporting %d / %d", done, total);
                ImGui::ProgressBar(total > 0 ? static_cast<float>(done) / total : 0.f, {260.f, 0.f}, progress);
                ImGui::SameLine();
                if (ImGui::Button("Cancel##export"))
                    videoExporter.cancel();
            }
            else
            {
                ImGui::BeginDisabled(videoExporter.isBusy() || poseExtractor.isRunning());
                if (ImGui::Button("Export video..."))
                    exportVideo();
                ImGui::EndDisabled();
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip("Render the whole video to an MP4 as fast as possible, with the skeleton, mask and\n"
                                      "split view as currently set, and the original's audio. No need to play it, and it\n"
                                      "doesn't touch the playback or recording.");
                ImGui::SameLine();
                if (videoExporter.isBusy())
                    ImGui::TextDisabled("Finishing export...");
                else if (videoExporter.completed())
                {
                    ImGui::TextDisabled("Export saved");
                    if (ImGui::IsItemHovered())
                        ImGui::SetTooltip("%s", videoExporter.outputPath().c_str());
                    if (!videoExporter.warning().empty())
                    {
                        ImGui::SameLine(0.f, 12.f);
                        ImGui::TextColored({1.f, 0.75f, 0.35f, 1.f}, "%s", videoExporter.warning().c_str());
                    }
                }
                else if (!videoExporter.error().empty())
                    ImGui::TextColored({1.f, 0.4f, 0.4f, 1.f}, "%s", videoExporter.error().c_str());
                else if (poseExtractor.isRunning())
                    ImGui::TextDisabled("Wait for pose detection to finish");
            }

            // Dancer cutouts of the keyframes, as transparent PNG files.
            ImGui::SameLine(0.f, 28.f);
            if (cutoutExporter.isRunning())
            {
                const int done = cutoutExporter.done(), total = cutoutExporter.total();
                char progress[48];
                std::snprintf(progress, sizeof(progress), "Saving cutouts %d / %d", done, total);
                ImGui::ProgressBar(total > 0 ? static_cast<float>(done) / total : 0.f, {220.f, 0.f}, progress);
                ImGui::SameLine();
                if (ImGui::Button("Cancel##cutouts"))
                    cutoutExporter.cancel();
            }
            else
            {
                ImGui::BeginDisabled(poseExtractor.isRunning());
                if (ImGui::Button("Save keyframe cutouts"))
                    saveCutouts();
                ImGui::EndDisabled();
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip("Cut the dancer out of every keyframe that has a pose (their own pixels, with the\n"
                                      "background see-through) and save each as a PNG in a \"cutouts\" folder beside\n"
                                      "the video.");
                const std::string cutoutError = cutoutExporter.error();
                if (!cutoutError.empty())
                {
                    ImGui::SameLine();
                    ImGui::TextColored({1.f, 0.4f, 0.4f, 1.f}, "%s", cutoutError.c_str());
                }
                else if (cutoutExporter.written() > 0)
                {
                    ImGui::SameLine();
                    ImGui::TextDisabled("%d cutouts saved", cutoutExporter.written());
                    if (ImGui::IsItemHovered())
                        ImGui::SetTooltip("%s", toUtf8(cutoutExporter.folder()).c_str());
                }
            }

            // Row 6: timeline
            drawTimeline(player, beats, poses, timelineView, timelineHeight);
            ImGui::TextDisabled("Click/drag: scrub   Drag marker: move keyframe (start beat moves the grid)   "
                                "Right-click marker: options   Wheel: zoom   Shift+Wheel: pan   "
                                "Left/Right: prev/next keyframe   Shift+Left/Right: step 1 frame");
        }
        else
        {
            ImGui::SameLine();
            ImGui::TextDisabled("No video loaded");
        }

        if (!statusMessage.empty())
            ImGui::TextColored({1.f, 0.4f, 0.4f, 1.f}, "%s", statusMessage.c_str());

        ImGui::End();

        // ---- Divider between the video and the controls: drag it to resize the timeline ----
        if (player.isOpen())
        {
            ImGui::SetNextWindowPos({0.f, controlsTop - kDividerHeight});
            ImGui::SetNextWindowSize({windowSize.x, kDividerHeight});
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0.f, 0.f});
            ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, {1.f, 1.f});
            ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.f);
            ImGui::Begin("##divider", nullptr,
                         ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoMove |
                             ImGuiWindowFlags_NoSavedSettings);
            ImGui::PopStyleVar(3);

            ImGui::InvisibleButton("##resize", {windowSize.x, kDividerHeight});
            const bool dragging = ImGui::IsItemActive();
            const bool hovered = ImGui::IsItemHovered();
            if (dragging || hovered)
                ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
            if (dragging) // keep the divider under the mouse
                timelineHeight = windowSize.y - kControlsBaseHeight - ImGui::GetIO().MousePos.y - kDividerHeight / 2.f;
            if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                timelineHeight = kTimelineDefaultHeight;
            if (!dragging)
                ImGui::SetItemTooltip("Drag to resize the timeline (double-click to reset)");

            const ImVec2 grip(windowSize.x / 2.f, controlsTop - kDividerHeight / 2.f);
            ImGui::GetWindowDrawList()->AddRectFilled(
                {grip.x - 24.f, grip.y - 2.f}, {grip.x + 24.f, grip.y + 2.f},
                dragging || hovered ? IM_COL32(210, 210, 225, 255) : IM_COL32(110, 110, 125, 255), 2.f);
            ImGui::End();
        }

        // ---- Draw ----
        window.clear(sf::Color(20, 20, 24));
        if (player.isOpen())
        {
            // The split view halves the video area: the video on the left, the mask alone on the right.
            const sf::FloatRect videoArea({0.f, 0.f}, {windowSize.x, controlsTop});
            const float paneWidth = showSplit ? (videoArea.size.x - kSplitGap) / 2.f : videoArea.size.x;
            const sf::FloatRect leftPane({0.f, 0.f}, {paneWidth, videoArea.size.y});
            const int currentFrame = player.currentFrame();
            // Where the frame is drawn in the main view (zoomed in on the dancer when reframed).
            const sf::FloatRect video = shownRect(player, poses, dancerCamera, leftPane, reframeMain, currentFrame);

            // Clicking a dancer picks who to follow from this frame on.
            if (trackDancer && !ImGui::GetIO().WantCaptureMouse && !videoExporter.isRunning() &&
                ImGui::IsMouseClicked(ImGuiMouseButton_Left))
            {
                const ImVec2 mouse = ImGui::GetIO().MousePos;
                if (leftPane.contains({mouse.x, mouse.y}) && video.contains({mouse.x, mouse.y}))
                    pickDancer({(mouse.x - video.position.x) / video.size.x, (mouse.y - video.position.y) / video.size.y});
            }
            const Pose* pose = poses.find(currentFrame);

            // Cut the dancer out of this frame while it's on screen, for the split pane's cutout view.
            if (poses.revision() != cutoutCacheRevision)
            {
                cutoutCache.clear();
                splitCutoutOverlay.invalidate();
                cutoutCacheRevision = poses.revision();
            }
            if (showSplit && paneCutout && pose && !pose->mask.empty() && !cutoutCache.contains(currentFrame))
            {
                if (auto cutout = makeCutout(player.frameBgr(), *pose))
                {
                    cutoutCache[currentFrame] = std::move(*cutout);
                    if (cutoutCache.size() > kMaxCachedCutouts)
                    {
                        auto oldest = cutoutCache.begin(); // the earliest frame, unless that's this one
                        if (oldest->first == currentFrame)
                            ++oldest;
                        cutoutCache.erase(oldest);
                    }
                }
            }
            {
                PaneClip clip(window, leftPane);
                if (reframeMain || !mainVideo)
                    fillBlack(window, leftPane);
                if (mainVideo)
                    drawVideo(window, player, video);
                if (pose)
                {
                    if (showMask)
                        maskOverlay.draw(window, *pose, currentFrame, video, MaskOverlay::kTintOpacity);
                    if (showSkeleton)
                        drawSkeleton(window, *pose, video);
                }
            }
            // A reframed view is recorded whole, as its pane; otherwise as the video's area within it.
            const bool recordWholePanes = reframeMain || reframePane;
            std::vector<sf::FloatRect> panes{recordWholePanes ? leftPane : video};
            if (showSplit)
            {
                // Holding keeps the last keyframe's mask up until the next keyframe. The video side never holds.
                const int maskFrame =
                    holdSplitMask ? heldKeyframeFrame(beats, currentFrame, player.fps(), player.frameCount())
                                  : currentFrame;
                const sf::FloatRect rightPane({paneWidth + kSplitGap, 0.f}, {paneWidth, videoArea.size.y});
                const sf::FloatRect paneShot = shownRect(player, poses, dancerCamera, rightPane, reframePane, currentFrame);
                // A held mask is placed by where the camera was on its own frame, so it stays centered.
                const sf::FloatRect maskShot =
                    maskFrame == currentFrame ? paneShot
                                              : shownRect(player, poses, dancerCamera, rightPane, reframePane, maskFrame);
                const Pose* maskPose = poses.find(maskFrame);
                bool maskDrawn = false;
                {
                    PaneClip clip(window, rightPane);
                    fillBlack(window, rightPane);
                    if (paneVideo)
                        drawVideo(window, player, paneShot);
                    if (paneMask && maskPose && paneCutout)
                    {
                        // Cut out when its frame was on screen; a held keyframe skipped over by a seek isn't yet.
                        if (const auto it = cutoutCache.find(maskFrame); it != cutoutCache.end())
                        {
                            splitCutoutOverlay.draw(window, it->second, maskFrame, maskShot);
                            maskDrawn = true;
                        }
                    }
                    else if (paneMask && maskPose)
                        maskDrawn = splitMaskOverlay.draw(window, *maskPose, maskFrame, maskShot,
                                                          paneVideo ? MaskOverlay::kTintOpacity : 1.f);
                    if (paneSkeleton && pose)
                        drawSkeleton(window, *pose, paneShot);
                }
                if (paneMask && !maskDrawn)
                    drawPaneHint(rightPane, paneCutout && maskPose && !maskPose->mask.empty()
                                                ? "Play through this keyframe to cut the dancer out"
                                            : holdSplitMask ? "No mask for this keyframe yet"
                                                            : "No mask on this frame");
                panes.push_back(recordWholePanes ? rightPane : videoRect(player, rightPane));
            }
            // The pose lane, over the video in the main view (recordings include it).
            if (showLane)
            {
                liveLane.refresh(beats, poses, player.fps(), player.frameCount(),
                                 {static_cast<int>(player.frameSize().x), static_cast<int>(player.frameSize().y)}, laneStride);
                if (const auto area = video.findIntersection(leftPane))
                    liveLane.draw(window, *area, displayedFrameTime());
            }
            // Before ImGui renders, so the recording only has the panes (no UI, hints or flash).
            if (!screenRecorder.capture(window, panes, player))
                statusMessage = "Could not create the recording file. Is it open in another program?";
            keyframeFlash.update(player, beats, dt.asSeconds());
            if (showKeyframeFlash)
                keyframeFlash.draw(ImGui::GetBackgroundDrawList(), reframeMain ? leftPane : video, leftPane);

            // Mark where a dancer was picked on this frame (drawn after the recording's capture, so it isn't
            // recorded).
            if (trackDancer)
            {
                for (const TrackSeed& seed : trackSeeds)
                {
                    if (seed.frame != currentFrame)
                        continue;
                    const ImVec2 at(video.position.x + seed.point.x * video.size.x,
                                    video.position.y + seed.point.y * video.size.y);
                    ImDrawList* dl = ImGui::GetBackgroundDrawList();
                    dl->AddCircle(at, 14.f, IM_COL32(0, 0, 0, 160), 0, 5.f);
                    dl->AddCircle(at, 14.f, IM_COL32(255, 220, 80, 255), 0, 2.5f);
                    dl->AddText({at.x + 18.f, at.y - 8.f}, IM_COL32(255, 220, 80, 255), "picked");
                }
            }
        }
        ImGui::SFML::Render(window);
        window.display();
    }

    ImGui::SFML::Shutdown();
    return 0;
}
