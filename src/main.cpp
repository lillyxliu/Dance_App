#include "AppPaths.hpp"
#include "BeatTimeline.hpp"
#include "FileDialog.hpp"
#include "PoseCache.hpp"
#include "PoseExtractor.hpp"
#include "PoseOverlay.hpp"
#include "ScreenRecorder.hpp"
#include "TimeFormat.hpp"
#include "TimelineWidget.hpp"
#include "VideoPlayer.hpp"

#include <SFML/Graphics.hpp>
#include <imgui-SFML.h>
#include <imgui.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

namespace
{
// The controls panel without the timeline, which adds its own (adjustable) height.
constexpr float kControlsBaseHeight = 142.f;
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

// The split view's right pane: the mask alone, solid on black where the dancer is. `pose` is the
// pose found on `frame`; without one (masks only exist on keyframes) `hint` is shown instead.
void drawMaskAlone(sf::RenderWindow& window, MaskOverlay& maskOverlay, const Pose* pose, int frame,
                   sf::FloatRect rect, const char* hint)
{
    sf::RectangleShape background(rect.size);
    background.setPosition(rect.position);
    background.setFillColor(sf::Color::Black);
    window.draw(background);

    if (pose && maskOverlay.draw(window, *pose, frame, rect, 1.f))
        return;
    const ImVec2 size = ImGui::CalcTextSize(hint);
    const ImVec2 center(rect.position.x + rect.size.x / 2.f, rect.position.y + rect.size.y / 2.f);
    ImGui::GetBackgroundDrawList()->AddText({center.x - size.x / 2.f, center.y - size.y / 2.f},
                                            IM_COL32(140, 140, 150, 255), hint);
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
}

int main(int argc, char* argv[])
{
    sf::RenderWindow window(sf::VideoMode({1280, 800}), "Dance App");
    window.setFramerateLimit(60);
    if (!ImGui::SFML::Init(window))
        return 1;
    ImGui::GetIO().IniFilename = nullptr; // fixed layout, nothing worth saving

    VideoPlayer player;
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
    ScreenRecorder screenRecorder(static_cast<int>(kSplitGap));
    float timelineHeight = kTimelineDefaultHeight;
    double bpmEdit = beats.bpm();
    std::string statusMessage;
    const std::string samplePath = std::string(DANCE_APP_ASSETS_DIR) + "/how-difficult-is-tiktack-illit-mirrored-kpop-illit-tiktak-ailris-ytmp4.savetube.vip.mp4";
    sf::Clock deltaClock;

    auto loadVideo = [&](const std::string& path) {
        screenRecorder.stop();
        poseExtractor.reset();
        poses.clear();
        maskOverlay.invalidate();
        splitMaskOverlay.invalidate();
        if (player.open(path))
        {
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

    // Find poses for every keyframe that doesn't have one yet (in the background).
    auto detectPoses = [&] {
        if (!player.isOpen() || poseExtractor.isRunning())
            return;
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
        if (auto path = saveVideoFileDialog(window.getNativeHandle(), fileStem(player.path()) + " - pose.mp4"))
            screenRecorder.start(*path);
        deltaClock.restart(); // the dialog blocks the app; don't let playback jump ahead by however long it was open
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
        poseExtractor.drainResults(poses);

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
            const int keyframeCount = static_cast<int>(beats.keyframes().size());
            const int missing =
                static_cast<int>(missingKeyframeFrames(beats, poses, player.fps(), player.frameCount()).size());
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
                std::snprintf(label, sizeof(label), "Detect poses for %d keyframes (P)###detect", missing);
                ImGui::BeginDisabled(missing == 0);
                if (ImGui::Button(missing > 0 ? label : "All keyframes have poses###detect"))
                    detectPoses();
                ImGui::EndDisabled();
            }
            ImGui::SameLine(0.f, 20.f);
            ImGui::TextDisabled("%d / %d keyframes have poses", keyframeCount - missing, keyframeCount);
            ImGui::SameLine(0.f, 20.f);
            ImGui::Checkbox("Skeleton (O)", &showSkeleton);
            ImGui::SameLine();
            ImGui::Checkbox("Mask", &showMask);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Tint the dancer using the pose model's segmentation (closer limbs are brighter)");
            ImGui::SameLine();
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

            // Row 4: timeline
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
            const sf::FloatRect video = videoRect(player, leftPane);
            drawVideo(window, player, video);
            const Pose* pose = poses.find(player.currentFrame());
            if (pose)
            {
                if (showMask)
                    maskOverlay.draw(window, *pose, player.currentFrame(), video, MaskOverlay::kTintOpacity);
                if (showSkeleton)
                    drawSkeleton(window, *pose, video);
            }
            std::vector<sf::FloatRect> panes{video};
            if (showSplit)
            {
                // Holding keeps the last keyframe's mask up until the next keyframe. The video side never holds.
                const int maskFrame =
                    holdSplitMask ? heldKeyframeFrame(beats, player.currentFrame(), player.fps(), player.frameCount())
                                  : player.currentFrame();
                const sf::FloatRect rightPane({paneWidth + kSplitGap, 0.f}, {paneWidth, videoArea.size.y});
                const sf::FloatRect mask = videoRect(player, rightPane);
                drawMaskAlone(window, splitMaskOverlay, poses.find(maskFrame), maskFrame, mask,
                              holdSplitMask ? "No mask for this keyframe yet" : "No mask on this frame");
                panes.push_back(mask);
            }
            // Before ImGui renders, so the recording only has the panes (no UI, hints or flash).
            if (!screenRecorder.capture(window, panes, player))
                statusMessage = "Could not create the recording file. Is it open in another program?";
            keyframeFlash.update(player, beats, dt.asSeconds());
            if (showKeyframeFlash)
                keyframeFlash.draw(ImGui::GetBackgroundDrawList(), video, leftPane);
        }
        ImGui::SFML::Render(window);
        window.display();
    }

    ImGui::SFML::Shutdown();
    return 0;
}
