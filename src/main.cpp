#include "BeatTimeline.hpp"
#include "FileDialog.hpp"
#include "TimeFormat.hpp"
#include "TimelineWidget.hpp"
#include "VideoPlayer.hpp"

#include <SFML/Graphics.hpp>
#include <imgui-SFML.h>
#include <imgui.h>

#include <algorithm>
#include <filesystem>
#include <string>
#include <vector>

namespace
{
constexpr float kControlsHeight = 215.f;
constexpr float kTimelineHeight = 100.f;
// Taps further apart than this start a new tap-tempo measurement.
constexpr float kTapResetSeconds = 2.f;
constexpr std::size_t kMaxTaps = 8;

// Scale the video to fit inside `area` while keeping its aspect ratio, centered.
void drawVideo(sf::RenderWindow& window, const VideoPlayer& player, sf::FloatRect area)
{
    const sf::Vector2f frame(player.frameSize());
    const float scale = std::min(area.size.x / frame.x, area.size.y / frame.y);

    sf::Sprite sprite(player.texture());
    sprite.setScale({scale, scale});
    sprite.setPosition(area.position + (area.size - frame * scale) / 2.f);
    window.draw(sprite);
}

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
    double bpmEdit = beats.bpm();
    std::string statusMessage;
    const std::string samplePath = std::string(DANCE_APP_ASSETS_DIR) + "/how-difficult-is-tiktack-illit-mirrored-kpop-illit-tiktak-ailris-ytmp4.savetube.vip.mp4";

    auto loadVideo = [&](const std::string& path) {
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

    if (argc > 1)
        loadVideo(argv[1]);

    sf::Clock deltaClock;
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
                default:
                    break;
                }
            }
        }

        const sf::Time dt = deltaClock.restart();
        ImGui::SFML::Update(window, dt);
        player.update(dt.asSeconds());

        const sf::Vector2f windowSize(window.getSize());

        // ---- Controls panel, pinned to the bottom of the window ----
        ImGui::SetNextWindowPos({0.f, windowSize.y - kControlsHeight});
        ImGui::SetNextWindowSize({windowSize.x, kControlsHeight});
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

            // Row 3: timeline
            drawTimeline(player, beats, timelineView, kTimelineHeight);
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

        // ---- Draw ----
        window.clear(sf::Color(20, 20, 24));
        if (player.isOpen())
            drawVideo(window, player, sf::FloatRect({0.f, 0.f}, {windowSize.x, windowSize.y - kControlsHeight}));
        ImGui::SFML::Render(window);
        window.display();
    }

    ImGui::SFML::Shutdown();
    return 0;
}
