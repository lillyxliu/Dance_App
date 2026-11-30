#include "PoseTimeline.hpp"

#include <opencv2/imgproc.hpp>
#include <opencv2/videoio.hpp>

#include <algorithm>
#include <cmath>

namespace
{
const cv::Scalar kLaneColor(28, 16, 22); // dark, a little warm (BGR)
const cv::Scalar kAccent(156, 60, 236);  // the app's pink (BGR)
const cv::Scalar kWhite(255, 255, 255);
const cv::Scalar kSilhouette(200, 60, 255);
constexpr double kLaneOpacity = 0.62;
constexpr double kHitSeconds = 0.18; // how long the ring glows either side of a beat
constexpr double kPassBeats = 0.5;   // a pose fades out over this many lane beats after its own

// A filled rectangle with rounded corners.
void roundedRect(cv::Mat& image, cv::Rect r, int radius, const cv::Scalar& color)
{
    radius = std::min({radius, r.width / 2, r.height / 2});
    cv::rectangle(image, cv::Rect(r.x + radius, r.y, r.width - 2 * radius, r.height), color, cv::FILLED);
    cv::rectangle(image, cv::Rect(r.x, r.y + radius, r.width, r.height - 2 * radius), color, cv::FILLED);
    for (const cv::Point c : {cv::Point(r.x + radius, r.y + radius), cv::Point(r.br().x - radius - 1, r.y + radius),
                              cv::Point(r.x + radius, r.br().y - radius - 1),
                              cv::Point(r.br().x - radius - 1, r.br().y - radius - 1)})
        cv::circle(image, c, radius, color, cv::FILLED, cv::LINE_AA);
}
}

PoseTimeline::PoseTimeline(std::vector<double> tickTimes, std::vector<Pictogram> pictograms, double laneBeatSeconds)
    : ticks_(std::move(tickTimes)), pictograms_(std::move(pictograms)), beatSeconds_(std::max(0.05, laneBeatSeconds))
{
    std::sort(pictograms_.begin(), pictograms_.end(), [](const Pictogram& a, const Pictogram& b) { return a.time < b.time; });
}

PoseTimeline PoseTimeline::build(const BeatTimeline& beats, const PoseCache& poses, double fps, int frameCount,
                                 cv::Size frameSize, int stride, bool realDancer, const std::string& videoPath)
{
    stride = std::max(1, stride);
    std::vector<double> ticks;
    std::vector<Pictogram> pictograms;

    cv::VideoCapture reader;
    if (realDancer && !videoPath.empty())
        reader.open(videoPath, cv::CAP_FFMPEG);
    cv::Mat image;
    int current = -1; // the last frame `reader` read

    const auto& keyframes = beats.keyframes();
    for (std::size_t i = 0; i < keyframes.size(); i += static_cast<std::size_t>(stride))
    {
        const Keyframe& k = keyframes[i];
        ticks.push_back(k.time);
        if (!k.onLane)
            continue;
        const int f = frameForTime(k.time, fps, frameCount);
        const Pose* pose = poses.find(f);
        if (!pose || pose->mask.empty())
            continue;

        std::optional<Cutout> picture;
        if (reader.isOpened())
        {
            if (f <= current)
            {
                reader.set(cv::CAP_PROP_POS_FRAMES, f);
                current = f - 1;
            }
            while (current < f - 1 && reader.grab())
                ++current;
            if (reader.read(image))
            {
                ++current;
                if (image.size() != frameSize)
                    cv::resize(image, image, frameSize);
                picture = makeCutout(image, *pose);
            }
        }
        else
        {
            picture = makeSilhouette(*pose, frameSize, kSilhouette);
        }
        if (picture)
            pictograms.push_back({k.time, std::move(*picture)});
    }
    return PoseTimeline(std::move(ticks), std::move(pictograms), beats.beatInterval() * stride);
}

cv::Rect PoseTimeline::laneRect(cv::Size size)
{
    const int margin = std::max(8, static_cast<int>(std::lround(0.03 * std::min(size.width, size.height))));
    // Half the width of a wide area; nearly all of a narrow (portrait) one.
    const int width = size.width < 560 ? size.width - 2 * margin : static_cast<int>(std::lround(size.width * 0.5));
    const int height = static_cast<int>(std::lround(std::min(size.height * 0.2, width * 0.42)));
    return {size.width - margin - width, size.height - margin - height, width, height};
}

PoseTimeline::Layout PoseTimeline::layout(cv::Size area, double now) const
{
    Layout out;
    out.lane = laneRect(area);
    if (out.lane.width < 40 || out.lane.height < 20)
        return out;
    const double h = out.lane.height;
    out.target = {static_cast<int>(std::lround(h * 0.55)), static_cast<int>(std::lround(h / 2))};
    out.ring = static_cast<int>(std::lround(h * 0.40));
    const double travel = out.lane.width - h * 0.5 - out.target.x; // from where a pose enters to the ring
    const double speed = travel / (kLookahead * beatSeconds_);     // pixels per second
    const auto xAt = [&](double dt) { return out.target.x + dt * speed; };

    for (const double t : ticks_)
    {
        const double dt = t - now;
        if (dt >= -0.25 * beatSeconds_ && dt <= (kLookahead + 0.25) * beatSeconds_)
            out.ticks.push_back(static_cast<int>(std::lround(xAt(dt))));
    }

    for (const Pictogram& p : pictograms_)
        out.glow = std::max(out.glow, 1.0 - std::abs(p.time - now) / kHitSeconds);

    // Each pose fades in as it enters, grows a little as it hits the ring, and fades out just after.
    for (std::size_t n = pictograms_.size(); n-- > 0;)
    {
        const Pictogram& p = pictograms_[n];
        const double dt = p.time - now;
        if (dt < -kPassBeats * beatSeconds_ || dt > kLookahead * beatSeconds_ || p.image.bgra.empty())
            continue;
        double opacity = 1.0;
        if (dt < 0.0)
            opacity = 1.0 + dt / (kPassBeats * beatSeconds_);
        else if (dt > (kLookahead - 0.5) * beatSeconds_)
            opacity = (kLookahead * beatSeconds_ - dt) / (0.5 * beatSeconds_);
        const double hit = std::max(0.0, 1.0 - std::abs(dt) / kHitSeconds);
        const double height = h * 0.84 * (1.0 + 0.12 * hit);
        const double width = height * p.image.bgra.cols / std::max(1, p.image.bgra.rows);
        out.items.push_back({n,
                             cv::Rect(static_cast<int>(std::lround(xAt(dt) - width / 2)),
                                      static_cast<int>(std::lround(out.target.y - height / 2)),
                                      std::max(1, static_cast<int>(std::lround(width))),
                                      std::max(1, static_cast<int>(std::lround(height)))),
                             static_cast<float>(std::clamp(opacity, 0.0, 1.0))});
    }
    return out;
}

void PoseTimeline::draw(cv::Mat& canvas, double now, cv::Rect area) const
{
    area &= cv::Rect(0, 0, canvas.cols, canvas.rows);
    if (area.empty())
        return;
    const Layout l = layout(area.size(), now);
    if (l.ring == 0)
        return;
    const cv::Rect laneInCanvas(area.x + l.lane.x, area.y + l.lane.y, l.lane.width, l.lane.height);
    cv::Mat lane = canvas(laneInCanvas & cv::Rect(0, 0, canvas.cols, canvas.rows));
    const double h = l.lane.height;

    // The lane: a translucent rounded bar, with the track and the beat ticks.
    cv::Mat overlay = lane.clone();
    roundedRect(overlay, cv::Rect(0, 0, lane.cols, lane.rows), lane.rows / 5, kLaneColor);
    cv::addWeighted(overlay, kLaneOpacity, lane, 1.0 - kLaneOpacity, 0.0, lane);
    cv::line(lane, l.target, {lane.cols - static_cast<int>(h * 0.25), l.target.y}, cv::Scalar(120, 110, 120), 1, cv::LINE_AA);
    const int tick = std::max(3, static_cast<int>(h * 0.07));
    for (const int x : l.ticks)
        cv::line(lane, {x, l.target.y - tick}, {x, l.target.y + tick}, cv::Scalar(170, 160, 170), 2, cv::LINE_AA);

    // The target ring, glowing when a pose reaches it.
    if (l.glow > 0.0)
    {
        cv::Mat lit = lane.clone();
        cv::circle(lit, l.target, l.ring + static_cast<int>(h * 0.06), kAccent, cv::FILLED, cv::LINE_AA);
        cv::addWeighted(lit, 0.55 * l.glow, lane, 1.0 - 0.55 * l.glow, 0.0, lane);
    }
    cv::circle(lane, l.target, l.ring, l.glow > 0.0 ? kAccent : kWhite, 2 + static_cast<int>(std::lround(3 * l.glow)),
               cv::LINE_AA);

    for (const Layout::Item& item : l.items)
    {
        Cutout whole;
        whole.bgra = pictograms_[item.pictogram].image.bgra;
        whole.rect = {0.f, 0.f, 1.f, 1.f};
        drawCutout(lane, whole, item.rect, item.opacity);
    }
}
