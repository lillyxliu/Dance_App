#include "TimelineWidget.hpp"

#include "BeatTimeline.hpp"
#include "PoseCache.hpp"
#include "TimeFormat.hpp"
#include "VideoPlayer.hpp"

#include <imgui.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>

namespace
{
// Sizes at the default height; a taller timeline scales them up.
constexpr float kRulerHeight = 20.f;
constexpr float kMarkerRadius = 6.f;
constexpr float kMarkerHitX = 7.f;
constexpr float kMarkerHitY = 11.f;
constexpr float kMaxPixelsPerSecond = 2000.f;
constexpr double kDefaultVisibleSeconds = 10.0;

constexpr ImU32 kBackground = IM_COL32(28, 28, 34, 255);
constexpr ImU32 kRulerBackground = IM_COL32(40, 40, 48, 255);
constexpr ImU32 kRulerTick = IM_COL32(140, 140, 150, 255);
constexpr ImU32 kBeatLine = IM_COL32(255, 255, 255, 28);
constexpr ImU32 kDownbeatLine = IM_COL32(255, 255, 255, 80);
constexpr ImU32 kMarker = IM_COL32(80, 150, 255, 255);
constexpr ImU32 kMarkerStart = IM_COL32(80, 220, 120, 255);
constexpr ImU32 kMarkerMoved = IM_COL32(255, 165, 60, 255);
constexpr ImU32 kMarkerCurrent = IM_COL32(255, 240, 140, 255);
constexpr ImU32 kMarkerOutline = IM_COL32(0, 0, 0, 200);
constexpr ImU32 kText = IM_COL32(220, 220, 230, 255);
constexpr ImU32 kTextDim = IM_COL32(160, 160, 175, 255);
constexpr ImU32 kPlayhead = IM_COL32(255, 70, 70, 255);
constexpr ImU32 kPoseFound = IM_COL32(90, 220, 110, 255);
constexpr ImU32 kPoseMissing = IM_COL32(200, 70, 70, 255);
constexpr float kPoseDotRadius = 2.5f;

// Smallest "nice" ruler step that keeps labels at least minPixels apart.
double rulerStep(float pixelsPerSecond, float minPixels)
{
    static constexpr double kSteps[] = {0.1, 0.25, 0.5, 1, 2, 5, 10, 15, 30, 60, 120, 300};
    for (double step : kSteps)
        if (step * pixelsPerSecond >= minPixels)
            return step;
    return kSteps[std::size(kSteps) - 1];
}

void drawDiamond(ImDrawList* dl, ImVec2 c, float r, ImU32 fill)
{
    const ImVec2 top(c.x, c.y - r), right(c.x + r, c.y), bottom(c.x, c.y + r), left(c.x - r, c.y);
    dl->AddQuadFilled(top, right, bottom, left, fill);
    dl->AddQuad(top, right, bottom, left, kMarkerOutline, 1.f);
}
}

void drawTimeline(VideoPlayer& player, BeatTimeline& beats, const PoseCache& poses, TimelineView& view, float height)
{
    ImGuiIO& io = ImGui::GetIO();
    ImDrawList* dl = ImGui::GetWindowDrawList();

    // A taller timeline draws everything bigger. Text grows in whole steps: the UI font is a pixel
    // font, which only stays crisp at whole multiples of its size.
    const float scale = std::max(1.f, height / kTimelineDefaultHeight);
    const float textScale = std::round(scale);
    ImFont* font = ImGui::GetFont();
    const float fontSize = ImGui::GetFontSize() * textScale;
    const auto drawText = [&](ImVec2 pos, ImU32 color, const char* text) {
        dl->AddText(font, fontSize, pos, color, text);
    };
    const float rulerHeight = kRulerHeight * scale;
    const float markerRadius = kMarkerRadius * scale;

    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float width = std::max(ImGui::GetContentRegionAvail().x, 50.f);
    const ImVec2 end(origin.x + width, origin.y + height);
    ImGui::InvisibleButton("##timeline", {width, height},
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    const bool hovered = ImGui::IsItemHovered();

    const double duration = std::max(player.duration(), 0.001);
    const double fps = player.fps();

    // ---- Zoom & scroll ----
    const float minPps = static_cast<float>(width / duration); // whole video fits
    if (view.pixelsPerSecond <= 0.f)
        view.pixelsPerSecond = static_cast<float>(width / std::min(kDefaultVisibleSeconds, duration));
    view.pixelsPerSecond = std::clamp(view.pixelsPerSecond, minPps, std::max(minPps, kMaxPixelsPerSecond));

    auto visibleSeconds = [&] { return width / view.pixelsPerSecond; };
    auto xToTime = [&](float x) { return view.viewStart + (x - origin.x) / view.pixelsPerSecond; };
    auto timeToX = [&](double t) { return origin.x + static_cast<float>((t - view.viewStart) * view.pixelsPerSecond); };

    if (hovered)
    {
        const float pan = io.MouseWheelH + (io.KeyShift ? io.MouseWheel : 0.f);
        if (pan != 0.f)
            view.viewStart -= pan * visibleSeconds() * 0.1;
        else if (io.MouseWheel != 0.f)
        {
            // Zoom around the mouse so the time under the cursor stays put.
            const double mouseTime = xToTime(io.MousePos.x);
            view.pixelsPerSecond = std::clamp(view.pixelsPerSecond * std::pow(1.25f, io.MouseWheel), minPps,
                                              std::max(minPps, kMaxPixelsPerSecond));
            view.viewStart = mouseTime - (io.MousePos.x - origin.x) / view.pixelsPerSecond;
        }
    }

    // Follow the playhead during playback.
    if (player.isPlaying() && view.drag == TimelineView::Drag::None)
    {
        const double t = player.currentTime();
        if (t < view.viewStart || t > view.viewStart + visibleSeconds() * 0.9)
            view.viewStart = t - visibleSeconds() * 0.1;
    }
    view.viewStart = std::clamp(view.viewStart, 0.0, std::max(0.0, duration - visibleSeconds()));

    // ---- Hit testing ----
    const auto& keyframes = beats.keyframes();
    const float trackTop = origin.y + rulerHeight;
    const float markerY = trackTop + (height - rulerHeight) * 0.6f;
    const double mouseTime = std::clamp(xToTime(io.MousePos.x), 0.0, duration);

    int hoveredKeyframe = -1;
    if (hovered && view.drag == TimelineView::Drag::None && std::abs(io.MousePos.y - markerY) <= kMarkerHitY * scale)
    {
        float best = kMarkerHitX * scale;
        for (int i = 0; i < static_cast<int>(keyframes.size()); ++i)
        {
            const float d = std::abs(timeToX(keyframes[i].time) - io.MousePos.x);
            if (d <= best)
            {
                best = d;
                hoveredKeyframe = i;
            }
        }
    }

    // ---- Mouse interaction ----
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
    {
        view.resumeAfterDrag = player.isPlaying();
        player.pause();
        if (hoveredKeyframe >= 0)
        {
            view.drag = TimelineView::Drag::Keyframe;
            view.dragKeyframe = hoveredKeyframe;
            view.dragGrabOffset = mouseTime - keyframes[hoveredKeyframe].time;
        }
        else
        {
            view.drag = TimelineView::Drag::Scrub;
        }
    }

    if (view.drag == TimelineView::Drag::Scrub)
    {
        player.seek(mouseTime);
    }
    else if (view.drag == TimelineView::Drag::Keyframe && view.dragKeyframe < static_cast<int>(keyframes.size()))
    {
        // Snap to video frames, since poses will be extracted per frame.
        const double t = std::round((mouseTime - view.dragGrabOffset) * fps) / fps;
        beats.moveKeyframe(view.dragKeyframe, t);
        player.seek(beats.keyframes()[view.dragKeyframe].time);
    }

    if (view.drag != TimelineView::Drag::None && !ImGui::IsMouseDown(ImGuiMouseButton_Left))
    {
        if (view.drag == TimelineView::Drag::Scrub && view.resumeAfterDrag)
            player.play();
        view.drag = TimelineView::Drag::None;
        view.dragKeyframe = -1;
    }

    if (hoveredKeyframe >= 0 && ImGui::IsMouseClicked(ImGuiMouseButton_Right))
    {
        view.menuKeyframe = hoveredKeyframe;
        ImGui::OpenPopup("##keyframe_menu");
    }

    // ---- Draw ----
    dl->PushClipRect(origin, end, true);
    dl->AddRectFilled(origin, end, kBackground);
    dl->AddRectFilled(origin, {end.x, trackTop}, kRulerBackground);

    // Time ruler
    const double step = rulerStep(view.pixelsPerSecond, 70.f * textScale);
    for (double t = std::floor(view.viewStart / step) * step; t <= view.viewStart + visibleSeconds(); t += step)
    {
        const float x = timeToX(t);
        dl->AddLine({x, trackTop - 6.f * scale}, {x, trackTop}, kRulerTick);
        drawText({x + 3.f * scale, origin.y + 2.f * scale}, kTextDim, formatTime(t).c_str());
    }

    // Beat lines, keyframe markers and count labels
    const int current = beats.keyframeAt(player.currentTime());
    const float pixelsPerBeat = static_cast<float>(beats.beatInterval() * view.pixelsPerSecond);
    const bool showCounts = pixelsPerBeat >= 14.f * textScale;
    char label[32];

    for (int i = 0; i < static_cast<int>(keyframes.size()); ++i)
    {
        const Keyframe& k = keyframes[i];
        const float x = timeToX(k.time);
        if (x < origin.x - 40.f * textScale || x > end.x + 40.f * textScale)
            continue;

        const int count = BeatTimeline::countInEight(k.beat);
        const bool downbeat = count == 1;
        dl->AddLine({x, trackTop}, {x, end.y}, downbeat ? kDownbeatLine : kBeatLine);

        if (downbeat && pixelsPerBeat * BeatTimeline::kBeatsPerCount >= 50.f * textScale)
        {
            std::snprintf(label, sizeof(label), "8ct %d", BeatTimeline::eightCount(k.beat));
            drawText({x + 3.f * scale, trackTop + 2.f * scale}, kText, label);
        }

        ImU32 color = i == 0 ? kMarkerStart : k.moved ? kMarkerMoved : kMarker;
        if (i == current)
            color = kMarkerCurrent;
        const bool highlighted = i == hoveredKeyframe || i == view.dragKeyframe;
        drawDiamond(dl, {x, markerY}, highlighted ? markerRadius + 2.f * scale : markerRadius, color);
        if (!k.onLane) // hidden from the pose lane: struck through
            dl->AddLine({x - markerRadius, markerY + markerRadius}, {x + markerRadius, markerY - markerRadius},
                        IM_COL32(20, 20, 24, 255), 2.f * scale);

        // Pose status above the marker: green = found, red = no dancer found, none = not run yet.
        if (const Pose* pose = poses.find(frameForTime(k.time, fps, player.frameCount())))
            dl->AddCircleFilled({x, markerY - markerRadius - 5.f * scale}, kPoseDotRadius * scale,
                                pose->detected ? kPoseFound : kPoseMissing);

        if (showCounts)
        {
            std::snprintf(label, sizeof(label), "%d", count);
            const float w = font->CalcTextSizeA(fontSize, FLT_MAX, 0.f, label).x;
            drawText({x - w / 2.f, markerY + markerRadius + 3.f * scale}, downbeat ? kText : kTextDim, label);
        }
    }

    // Playhead
    const float px = timeToX(player.currentTime());
    dl->AddLine({px, origin.y}, {px, end.y}, kPlayhead, 2.f * scale);
    dl->AddTriangleFilled({px - 6.f * scale, origin.y}, {px + 6.f * scale, origin.y}, {px, origin.y + 8.f * scale},
                          kPlayhead);

    dl->PopClipRect();

    // ---- Tooltip & context menu ----
    if (hoveredKeyframe >= 0 && !ImGui::IsPopupOpen("##keyframe_menu"))
    {
        const Keyframe& k = keyframes[hoveredKeyframe];
        ImGui::BeginTooltip();
        ImGui::Text("8-count %d, beat %d%s", BeatTimeline::eightCount(k.beat), BeatTimeline::countInEight(k.beat),
                    hoveredKeyframe == 0 ? "  (start beat)" : "");
        ImGui::Text("%s", formatTime(k.time, true).c_str());
        if (k.moved)
            ImGui::TextColored({1.f, 0.65f, 0.25f, 1.f}, "Moved off the BPM grid");
        if (!k.onLane)
            ImGui::TextDisabled("Hidden from the pose lane");
        if (const Pose* pose = poses.find(frameForTime(k.time, fps, player.frameCount())); !pose)
            ImGui::TextDisabled("Pose: not detected yet");
        else if (pose->detected)
            ImGui::TextColored({0.35f, 0.86f, 0.43f, 1.f}, "Pose: found (confidence %.2f)", pose->score);
        else
            ImGui::TextColored({0.85f, 0.35f, 0.35f, 1.f}, "Pose: no dancer found");
        ImGui::TextDisabled(hoveredKeyframe == 0 ? "Drag to shift the whole grid" : "Drag to adjust, right-click for options");
        ImGui::EndTooltip();
    }

    if (ImGui::BeginPopup("##keyframe_menu"))
    {
        const int i = view.menuKeyframe;
        if (i >= 0 && i < static_cast<int>(beats.keyframes().size()))
        {
            const Keyframe k = beats.keyframes()[i];
            ImGui::TextDisabled("8-count %d, beat %d", BeatTimeline::eightCount(k.beat),
                                BeatTimeline::countInEight(k.beat));
            ImGui::Separator();
            if (ImGui::MenuItem("Jump to keyframe"))
                player.seek(k.time);
            if (ImGui::MenuItem("Reset to BPM grid", nullptr, false, k.moved))
                beats.resetKeyframe(i);
            if (ImGui::MenuItem("Make this the start beat", nullptr, false, i > 0))
                beats.makeStartBeat(i);
            ImGui::Separator();
            if (ImGui::MenuItem("Show on pose lane", nullptr, k.onLane))
                beats.setOnLane(i, !k.onLane);
        }
        ImGui::EndPopup();
    }
}
