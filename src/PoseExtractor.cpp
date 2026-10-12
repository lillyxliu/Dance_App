#include "PoseExtractor.hpp"

#include "PoseCache.hpp"

#include <opencv2/videoio.hpp>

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

void PoseExtractor::run(std::stop_token stop, std::string videoPath, std::vector<int> frames)
{
    try
    {
        std::string loadError;
        if (!estimator_.isLoaded() && !estimator_.load(modelsDir_, loadError))
        {
            fail(loadError);
            running_ = false;
            return;
        }

        cv::VideoCapture capture(videoPath, cv::CAP_FFMPEG);
        if (!capture.isOpened())
        {
            fail("Pose detection could not open the video");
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
