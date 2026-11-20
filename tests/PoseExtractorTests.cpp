// Runs the extractor's dancer-tracking job on the sample video: every frame of the span gets a tracked
// pose (forward from the clicked frame, then back to the start), and only keyframes keep their mask.
// Several picks each restart tracking with the dancer picked there, and part of the video can be redone.
// Exits with 77 (skipped) when the models or the sample video are missing.
#include "PoseCache.hpp"
#include "PoseExtractor.hpp"

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

namespace
{
int failures = 0;

void check(bool condition, const char* what, int line)
{
    if (!condition)
    {
        std::printf("FAIL (line %d): %s\n", line, what);
        ++failures;
    }
}
#define CHECK(cond) check((cond), #cond, __LINE__)

constexpr int kSkipped = 77;

bool waitForJob(PoseExtractor& extractor, PoseCache& cache)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::minutes(2);
    while (extractor.isRunning() && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    extractor.drainResults(cache);
    return !extractor.isRunning();
}

cv::Point2f hips(const Pose& p)
{
    return {(p.landmarks[LeftHip].x + p.landmarks[RightHip].x) / 2.f,
            (p.landmarks[LeftHip].y + p.landmarks[RightHip].y) / 2.f};
}
}

int main()
{
    const std::filesystem::path models = DANCE_APP_MODELS_DIR;
    const std::string video =
        std::string(DANCE_APP_ASSETS_DIR) + "/how-difficult-is-tiktack-illit-mirrored-kpop-illit-tiktak-ailris-ytmp4.savetube.vip.mp4";
    if (!std::filesystem::exists(models / "pose_detection.onnx") || !std::filesystem::exists(video))
    {
        std::printf("SKIP: models or sample video missing\n");
        return kSkipped;
    }

    PoseExtractor extractor(models);
    PoseCache cache;
    const FrameSpan span{100, 124};
    const std::vector<int> keyframes{100, 112, 124};

    // Clicked on the middle of the span, on the dancer standing in the middle of the frame.
    {
        extractor.startTracking(video, span, {TrackSeed{112, {0.5f, 0.5f}}}, keyframes);
        CHECK(extractor.total() == span.size());
        CHECK(waitForJob(extractor, cache));
        CHECK(extractor.error().empty());
        CHECK(extractor.done() == span.size());
        CHECK(untrackedFrameCount(span, cache) == 0);

        cv::Point2f previous;
        for (int frame = span.first; frame <= span.last; ++frame)
        {
            const Pose* pose = cache.find(frame);
            CHECK(pose && pose->tracked && pose->detected);
            if (!pose || !pose->detected)
                continue;
            if (frame > span.first)
                CHECK(cv::norm(hips(*pose) - previous) < 0.1);
            previous = hips(*pose);
            const bool isKeyframe = frame == 100 || frame == 112 || frame == 124;
            CHECK(pose->mask.empty() != isKeyframe); // masks only on keyframes
        }
        CHECK(!cache.find(99) && !cache.find(125)); // nothing outside the span
    }

    // Without a seed it starts at the span's first frame, and a stopped job leaves what it found.
    {
        PoseCache fresh;
        extractor.startTracking(video, span, {}, keyframes);
        CHECK(waitForJob(extractor, fresh));
        CHECK(untrackedFrameCount(span, fresh) == 0);
        extractor.startTracking(video, span, {}, keyframes);
        extractor.cancel();
        CHECK(!extractor.isRunning());
    }

    // Two picks: each restarts tracking at its frame, and every frame of the span still gets a pose.
    {
        PoseCache picked;
        extractor.startTracking(video, span, {TrackSeed{118, {0.5f, 0.5f}}, TrackSeed{106, {0.5f, 0.5f}}}, keyframes);
        CHECK(waitForJob(extractor, picked));
        CHECK(extractor.error().empty());
        CHECK(untrackedFrameCount(span, picked) == 0);
        for (int frame = span.first; frame <= span.last; ++frame)
        {
            const Pose* pose = picked.find(frame);
            CHECK(pose && pose->tracked && pose->detected);
        }
    }

    // Redoing only the stretch from a new pick (frame 112) to the frame before the next one (117)
    // touches only those frames.
    {
        PoseCache part;
        const FrameSpan stretch{112, 117};
        extractor.startTracking(video, stretch, {TrackSeed{106, {0.5f, 0.5f}}, TrackSeed{112, {0.5f, 0.5f}},
                                                 TrackSeed{118, {0.5f, 0.5f}}},
                                keyframes);
        CHECK(extractor.total() == stretch.size());
        CHECK(waitForJob(extractor, part));
        CHECK(part.size() == static_cast<std::size_t>(stretch.size()));
        CHECK(untrackedFrameCount(stretch, part) == 0);
        CHECK(!part.find(111) && !part.find(118));
        const Pose* first = part.find(112);
        CHECK(first && first->detected && !first->mask.empty()); // 112 is a keyframe: it keeps its mask
    }

    // An empty span does nothing, and the extractor can go on to another job.
    {
        PoseCache fresh;
        extractor.startTracking(video, FrameSpan{}, {}, {});
        CHECK(waitForJob(extractor, fresh));
        CHECK(fresh.size() == 0);
    }

    if (failures == 0)
        std::printf("All pose extractor tests passed\n");
    return failures == 0 ? 0 : 1;
}
