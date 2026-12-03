#include "JobService.hpp"

#include "AudioDecode.hpp"
#include "CutoutExporter.hpp"
#include "PoseCache.hpp"

#include <opencv2/videoio.hpp>

#include <chrono>
#include <cstdio>
#include <iostream>
#include <random>
#include <system_error>
#include <thread>

namespace
{
std::string randomId()
{
    static std::mt19937_64 engine{std::random_device{}()};
    static constexpr char kHex[] = "0123456789abcdef";
    std::string id = "job-";
    for (int i = 0; i < 16; ++i)
        id += kHex[engine() & 0xF];
    return id;
}
}

JobService::JobService(std::filesystem::path dataDir, std::filesystem::path modelsDir)
    : dataDir_(std::move(dataDir)), extractor_(std::move(modelsDir))
{
    std::error_code ignored;
    std::filesystem::create_directories(dataDir_ / "uploads", ignored);
    std::filesystem::create_directories(dataDir_ / "outputs", ignored);
    thread_ = std::thread([this] { worker(); });
}

JobService::~JobService()
{
    {
        std::lock_guard lock(mutex_);
        stopping_ = true;
    }
    wake_.notify_all();
    if (thread_.joinable())
        thread_.join();
}

std::string JobService::createJob()
{
    std::lock_guard lock(mutex_);
    std::string id = randomId();
    Job job;
    job.id = id;
    jobs_.emplace(id, job);
    return id;
}

std::filesystem::path JobService::uploadPath(const std::string& id) const
{
    return dataDir_ / "uploads" / (id + ".mp4");
}

std::filesystem::path JobService::outputPath(const std::string& id) const
{
    return dataDir_ / "outputs" / (id + ".mp4");
}

bool JobService::markUploaded(const std::string& id)
{
    std::lock_guard lock(mutex_);
    auto it = jobs_.find(id);
    if (it == jobs_.end())
        return false;
    // A second upload before starting just replaces the first.
    if (it->second.status == "awaiting-upload" || it->second.status == "uploaded")
        it->second.status = "uploaded";
    return true;
}

bool JobService::start(const std::string& id, const JobOptions& options)
{
    {
        std::lock_guard lock(mutex_);
        auto it = jobs_.find(id);
        if (it == jobs_.end() || it->second.status != "uploaded")
            return false;
        it->second.options = options;
        it->second.status = "queued";
        queue_.push_back(id);
    }
    wake_.notify_one();
    return true;
}

std::optional<Job> JobService::find(const std::string& id) const
{
    std::lock_guard lock(mutex_);
    auto it = jobs_.find(id);
    if (it == jobs_.end())
        return std::nullopt;
    return it->second;
}

void JobService::worker()
{
    for (;;)
    {
        std::string id;
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock, [this] { return stopping_ || !queue_.empty(); });
            if (queue_.empty())
                return; // stopping, and nothing left to do
            id = queue_.front();
            queue_.pop_front();
        }
        run(id);
    }
}

void JobService::run(const std::string& id)
{
    JobOptions options;
    {
        std::lock_guard lock(mutex_);
        Job& job = jobs_.at(id);
        job.status = "preparing"; // reading the video's length, loading the pose models
        options = job.options;
    }

    const std::string input = uploadPath(id).string();
    const std::string output = outputPath(id).string();

    // The video's frame rate and length set the beat grid and the frames to read.
    double fps = 0.0;
    double duration = 0.0;
    int frameCount = 0;
    {
        cv::VideoCapture capture(input, cv::CAP_FFMPEG);
        fps = capture.get(cv::CAP_PROP_FPS);
        const double frames = capture.get(cv::CAP_PROP_FRAME_COUNT);
        if (fps > 0.0 && frames > 0.0)
        {
            duration = frames / fps;
            frameCount = static_cast<int>(frames);
        }
    }
    if (duration <= 0.0)
        return fail(id, "Could not read the video's length.");

    BeatTimeline beats;
    beats.reset(duration);
    beats.setBpm(options.bpm);
    beats.setStartTime(options.startTime);

    // Find poses on the keyframes, as the desktop app does by default; only those frames get a pose.
    // Following the dancer instead tracks one person through every frame from the first keyframe to the
    // last (the most confident person at the start, as the desktop app does before a dancer is picked),
    // keeping masks only on the keyframes.
    PoseCache poses;
    const std::vector<int> frames = keyframeFrames(beats, fps, frameCount);
    if (!frames.empty())
    {
        const FrameSpan span = keyframeSpan(beats, fps, frameCount);
        if (options.track)
            extractor_.startTracking(input, span, {}, frames);
        else
            extractor_.start(input, frames);
        const int total = options.track ? span.size() : static_cast<int>(frames.size());
        const char* status = options.track ? "following-dancer" : "finding-poses";
        while (extractor_.isRunning())
        {
            extractor_.drainResults(poses);
            {
                std::lock_guard lock(mutex_);
                Job& job = jobs_.at(id);
                job.status = status;
                job.done = extractor_.done();
                job.total = total;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        extractor_.drainResults(poses);
        if (const std::string error = extractor_.error(); !error.empty())
            return fail(id, error);
    }

    {
        std::lock_guard lock(mutex_);
        Job& job = jobs_.at(id);
        job.status = "rendering";
        job.done = 0;
        job.total = 0;
    }

    const headless::ExportResult result = headless::exportVideo(
        input, output, options.view, beats, poses, nullptr, [this, &id](int done, int total) {
            std::lock_guard lock(mutex_);
            Job& job = jobs_.at(id);
            job.done = done;
            job.total = total;
        },
        [this, &id] {
            std::lock_guard lock(mutex_);
            Job& job = jobs_.at(id);
            job.status = "finishing"; // writing the last frames and copying the audio in
            job.done = 0;
            job.total = 0;
        });

    if (!result.warning.empty())
        std::cerr << id << ": " << result.warning << "\n";
    if (!result.ok)
        return fail(id, result.error);

    // The dancer cut out of each keyframe that has a pose, as transparent PNGs, named after the video.
    std::vector<std::filesystem::path> cutoutFiles;
    if (options.cutouts)
    {
        const std::string stem = options.filename.size() > 4 ? options.filename.substr(0, options.filename.size() - 4)
                                                              : std::string("dance");
        std::vector<CutoutFrame> cutoutFrames;
        for (int frame : frames)
        {
            const Pose* pose = poses.find(frame);
            if (!pose || pose->mask.empty())
                continue;
            char suffix[32];
            std::snprintf(suffix, sizeof(suffix), "-cutout-%03d", static_cast<int>(cutoutFrames.size()) + 1);
            cutoutFrames.push_back({frame, *pose, stem + suffix});
        }
        {
            std::lock_guard lock(mutex_);
            Job& job = jobs_.at(id);
            job.status = "saving-cutouts";
            job.done = 0;
            job.total = static_cast<int>(cutoutFrames.size());
        }
        std::string error;
        cutoutFiles = writeCutoutPngs(input, cutoutFrames, dataDir_ / "outputs" / (id + "-cutouts"), error, {},
                                      [this, &id](int done, int) {
                                          std::lock_guard lock(mutex_);
                                          jobs_.at(id).done = done;
                                      });
        if (!error.empty())
            std::cerr << id << ": cutouts: " << error << "\n"; // the video is still fine; keep what was saved
    }

    std::lock_guard lock(mutex_);
    Job& job = jobs_.at(id);
    job.cutoutFiles = std::move(cutoutFiles);
    job.status = "done";
}

std::optional<BpmEstimate> JobService::analyze(const std::string& id, std::string& message)
{
    {
        std::lock_guard lock(mutex_);
        const auto it = jobs_.find(id);
        if (it == jobs_.end())
        {
            message = "Unknown job";
            return std::nullopt;
        }
        if (it->second.status == "awaiting-upload")
        {
            message = "Upload the video first";
            return std::nullopt;
        }
    }

    DecodedAudio audio;
    std::optional<BpmEstimate> estimate;
    if (!decodeAudio(uploadPath(id).string(), audio, {}))
        message = "Could not read the video's audio";
    else if (audio.samples.empty())
        message = "This video has no audio to find the beat in";
    else if (!(estimate = detectBpm(audio)))
        message = "No steady beat found in the audio";

    std::lock_guard lock(mutex_);
    jobs_.at(id).bpm = estimate;
    return estimate;
}

void JobService::fail(const std::string& id, const std::string& error)
{
    std::lock_guard lock(mutex_);
    Job& job = jobs_.at(id);
    job.status = "failed";
    job.error = error;
}
