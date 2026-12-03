#include "PoseExtractor.hpp"

#include "PoseCache.hpp"

#include <opencv2/videoio.hpp>

#include <algorithm>
#include <exception>
#include <optional>

namespace
{
// Targets further ahead than this are reached by seeking instead of decoding every frame
// (decoding is exact, but slow across long gaps).
constexpr int kMaxFramesToDecode = 90;
}

PoseExtractor::PoseExtractor(std::filesystem::path modelsDir) : modelsDir_(std::move(modelsDir))
{
}

PoseExtractor::~PoseExtractor() = default;

void PoseExtractor::start(const std::string& videoPath, std::vector<int> frames)
{
    cancel();
    {
        std::lock_guard lock(mutex_);
        error_.clear();
    }
    done_ = 0;
    total_ = static_cast<int>(frames.size());
    running_ = true;
    worker_ = std::jthread([this, videoPath, frames = std::move(frames)](std::stop_token stop) mutable {
        run(stop, std::move(videoPath), std::move(frames));
    });
}

void PoseExtractor::startTracking(const std::string& videoPath, FrameSpan span, std::vector<TrackSeed> seeds,
                                  std::vector<int> keyframes)
{
    cancel();
    {
        std::lock_guard lock(mutex_);
        error_.clear();
    }
    done_ = 0;
    total_ = span.size();
    running_ = true;
    std::sort(seeds.begin(), seeds.end(), [](const TrackSeed& a, const TrackSeed& b) { return a.frame < b.frame; });
    worker_ = std::jthread([this, videoPath, span, seeds = std::move(seeds),
                            keyframes = std::move(keyframes)](std::stop_token stop) mutable {
        runTracking(stop, std::move(videoPath), span, std::move(seeds), std::move(keyframes));
    });
}

void PoseExtractor::cancel()
{
    if (worker_.joinable())
    {
        worker_.request_stop();
        worker_.join();
    }
    running_ = false;
}

void PoseExtractor::reset()
{
    cancel();
    std::lock_guard lock(mutex_);
    results_.clear();
    error_.clear();
}

void PoseExtractor::drainResults(PoseCache& cache)
{
    std::lock_guard lock(mutex_);
    for (auto& [frame, pose] : results_)
        cache.insert(frame, std::move(pose));
    results_.clear();
}

std::string PoseExtractor::error() const
{
    std::lock_guard lock(mutex_);
    return error_;
}

void PoseExtractor::fail(std::string message)
{
    std::lock_guard lock(mutex_);
    error_ = std::move(message);
}

bool PoseExtractor::prepare(const std::string& videoPath, cv::VideoCapture& capture)
{
    std::string loadError;
    if (!estimator_.isLoaded() && !estimator_.load(modelsDir_, loadError))
    {
        fail(loadError);
        return false;
    }
    if (!capture.open(videoPath, cv::CAP_FFMPEG))
    {
        fail("Pose detection could not open the video");
        return false;
    }
    return true;
}

void PoseExtractor::runTracking(std::stop_token stop, std::string videoPath, FrameSpan span,
                                std::vector<TrackSeed> seeds, std::vector<int> keyframes)
{
    try
    {
        cv::VideoCapture capture;
        if (span.empty() || !prepare(videoPath, capture))
        {
            running_ = false;
            return;
        }

        const auto emit = [&](int frame, Pose pose) {
            pose.tracked = true;
            if (!std::binary_search(keyframes.begin(), keyframes.end(), frame))
                pose.mask.release();
            {
                std::lock_guard lock(mutex_);
                results_.emplace_back(frame, std::move(pose));
            }
            ++done_;
        };

        // The seeds inside the span, in frame order, and the one in charge where the span starts when that
        // frame isn't a seed itself (the last seed before it).
        std::vector<TrackSeed> inSpan;
        std::optional<TrackSeed> before;
        for (const TrackSeed& s : seeds)
        {
            if (s.frame >= span.first && s.frame <= span.last)
                inSpan.push_back(s);
            else if (s.frame < span.first)
                before = s; // seeds are sorted, so this ends as the latest one
        }

        // Forward: from the first seed, or from the start of the span when a seed before it is in charge
        // (or there are none), to the end. Each seed starts over with the person picked there.
        const bool backwardPart = !inSpan.empty() && inSpan.front().frame > span.first && !before;
        const int anchor = backwardPart ? inSpan.front().frame : span.first;
        TrackState forward;
        if (!backwardPart && before)
            forward.pick = before->point;
        std::size_t nextSeed = 0;
        Pose anchorPose;
        cv::Mat frame;
        capture.set(cv::CAP_PROP_POS_FRAMES, anchor);
        for (int f = anchor; f <= span.last && !stop.stop_requested(); ++f)
        {
            if (nextSeed < inSpan.size() && inSpan[nextSeed].frame == f)
            {
                forward = TrackState{};
                forward.pick = inSpan[nextSeed].point;
                ++nextSeed;
            }
            if (!capture.read(frame))
                break; // the stream ended earlier than the reported frame count
            Pose pose = estimator_.track(frame, forward);
            if (f == anchor)
                anchorPose = pose;
            emit(f, std::move(pose));
        }
        if (!backwardPart)
        {
            running_ = false;
            return;
        }

        // Then back from the first seed to the start of the span. Frames can only be decoded forward, so
        // this goes through the video a short chunk at a time, last frame of the chunk first.
        constexpr int kChunkFrames = 16;
        TrackState backward;
        if (anchorPose.detected)
            backward.last = anchorPose;
        else
            backward.pick = inSpan.front().point;
        std::vector<cv::Mat> chunk;
        for (int end = anchor - 1; end >= span.first && !stop.stop_requested();)
        {
            const int begin = std::max(span.first, end - kChunkFrames + 1);
            capture.set(cv::CAP_PROP_POS_FRAMES, begin);
            chunk.clear();
            for (int f = begin; f <= end && capture.read(frame); ++f)
                chunk.push_back(frame.clone());
            for (int i = static_cast<int>(chunk.size()) - 1; i >= 0 && !stop.stop_requested(); --i)
                emit(begin + i, estimator_.track(chunk[i], backward));
            end = begin - 1;
        }
    }
    catch (const std::exception& e)
    {
        fail(std::string("Pose detection failed: ") + e.what());
    }
    running_ = false;
}

void PoseExtractor::run(std::stop_token stop, std::string videoPath, std::vector<int> frames)
{
    try
    {
        cv::VideoCapture capture;
        if (!prepare(videoPath, capture))
        {
            running_ = false;
            return;
        }
        const double fps = capture.get(cv::CAP_PROP_FPS);
        const int maxTrackingGap = fps > 0.0 ? static_cast<int>(fps) : 30; // ~1 second

        cv::Mat frame;
        int current = -1; // index of the last decoded frame
        std::optional<Pose> previous;
        int previousFrame = 0;

        for (int target : frames)
        {
            if (stop.stop_requested())
                break;

            if (target <= current || target - current > kMaxFramesToDecode)
            {
                capture.set(cv::CAP_PROP_POS_FRAMES, target);
                current = target - 1;
            }
            while (current < target - 1 && capture.grab())
                ++current;
            if (!capture.read(frame))
                break; // the stream ended earlier than the reported frame count
            ++current;

            // A recent pose helps find the dancer again if the detector misses them.
            const bool recent = previous && target - previousFrame <= maxTrackingGap;
            Pose pose = estimator_.estimate(frame, recent ? &*previous : nullptr);
            if (pose.detected)
            {
                previous = pose;
                previousFrame = target;
            }

            {
                std::lock_guard lock(mutex_);
                results_.emplace_back(target, std::move(pose));
            }
            ++done_;
        }
    }
    catch (const std::exception& e)
    {
        fail(std::string("Pose detection failed: ") + e.what());
    }
    running_ = false;
}
