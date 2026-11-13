// Runs the real BlazePose models on frames of the sample video. Exits with 77 (skipped)
// when the models or the sample video are missing.
// Pass a folder as the first argument to also save annotated frames there for inspection.
#include "PoseEstimator.hpp"

#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <opencv2/videoio.hpp>

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <string>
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
constexpr double kSampleFractions[] = {0.1, 0.3, 0.5, 0.7, 0.9};

int visibleLandmarks(const Pose& pose)
{
    int n = 0;
    for (const Landmark& lm : pose.landmarks)
        if (lm.visibility > 0.5f && lm.x >= 0.f && lm.x <= 1.f && lm.y >= 0.f && lm.y <= 1.f)
            ++n;
    return n;
}

void saveAnnotated(const std::filesystem::path& dir, int frameIndex, cv::Mat frame, const Pose& pose)
{
    // Tint the segmentation mask, mapped onto the frame the same way the app's overlay does.
    cv::Matx23f cropToPixels = pose.maskToFrame;
    for (int c = 0; c < 3; ++c)
    {
        cropToPixels(0, c) *= static_cast<float>(frame.cols);
        cropToPixels(1, c) *= static_cast<float>(frame.rows);
    }
    cv::Mat mask;
    cv::warpAffine(pose.mask, mask, cv::Mat(cropToPixels), frame.size());
    cv::Mat tinted = frame.clone();
    tinted.setTo(cv::Scalar(200, 60, 255), mask > 127);
    cv::addWeighted(frame, 0.55, tinted, 0.45, 0.0, frame);

    const auto px = [&](const Landmark& lm) { return cv::Point(int(lm.x * frame.cols), int(lm.y * frame.rows)); };
    for (const PoseConnection& c : kPoseConnections)
        cv::line(frame, px(pose.landmarks[c.a]), px(pose.landmarks[c.b]), {0, 255, 255}, 3);
    for (const Landmark& lm : pose.landmarks)
        cv::circle(frame, px(lm), 5, lm.visibility > 0.5f ? cv::Scalar(0, 140, 255) : cv::Scalar(90, 90, 90), cv::FILLED);
    cv::imwrite((dir / ("pose_" + std::to_string(frameIndex) + ".jpg")).string(), frame);
}
}

int main(int argc, char* argv[])
{
    const std::filesystem::path models = DANCE_APP_MODELS_DIR;
    const std::string video =
        std::string(DANCE_APP_ASSETS_DIR) + "/how-difficult-is-tiktack-illit-mirrored-kpop-illit-tiktak-ailris-ytmp4.savetube.vip.mp4";
    if (!std::filesystem::exists(models / "pose_detection.onnx") || !std::filesystem::exists(video))
    {
        std::printf("SKIP: models or sample video missing\n");
        return kSkipped;
    }
    const std::filesystem::path debugDir = argc > 1 ? argv[1] : "";

    PoseEstimator estimator;
    std::string error;
    if (!estimator.load(models, error))
    {
        std::printf("FAIL: %s\n", error.c_str());
        return 1;
    }

    cv::VideoCapture capture(video, cv::CAP_FFMPEG);
    CHECK(capture.isOpened());
    const int frameCount = static_cast<int>(capture.get(cv::CAP_PROP_FRAME_COUNT));

    double totalMs = 0.0;
    int timed = 0;
    for (double fraction : kSampleFractions)
    {
        const int index = static_cast<int>(frameCount * fraction);
        cv::Mat frame;
        capture.set(cv::CAP_PROP_POS_FRAMES, index);
        if (!capture.read(frame))
        {
            CHECK(!"could not read sample frame");
            continue;
        }

        const auto start = std::chrono::steady_clock::now();
        const Pose pose = estimator.estimate(frame);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        if (fraction != kSampleFractions[0]) // the first run includes one-time warm-up
        {
            totalMs += ms;
            ++timed;
        }

        const int visible = visibleLandmarks(pose);
        std::printf("frame %5d: detected %d, score %.2f, %2d/33 visible, %.0f ms\n", index, pose.detected, pose.score,
                    visible, ms);
        CHECK(pose.detected);
        if (!pose.detected)
            continue;
        CHECK(pose.score > 0.5f);
        CHECK(visible >= 25);
        // Upright dancer: head above the hips.
        CHECK(pose.landmarks[Nose].y < std::min(pose.landmarks[LeftHip].y, pose.landmarks[RightHip].y));
        // The crop is centered on the body, so the mask should be "on" in the middle.
        CHECK(pose.mask.rows == 256 && pose.mask.at<uchar>(128, 128) > 127);

        if (!debugDir.empty())
            saveAnnotated(debugDir, index, frame, pose);
    }
    if (timed > 0)
        std::printf("average %.0f ms per frame\n", totalMs / timed);

    // Nobody in a black frame, even with a previous pose to fall back on.
    {
        capture.set(cv::CAP_PROP_POS_FRAMES, frameCount / 2);
        cv::Mat frame;
        capture.read(frame);
        const Pose previous = estimator.estimate(frame);
        const Pose none = estimator.estimate(cv::Mat::zeros(frame.size(), frame.type()), &previous);
        CHECK(!none.detected);
    }

    // ---- Following one dancer through consecutive frames ----
    {
        std::vector<cv::Mat> frames;
        capture.set(cv::CAP_PROP_POS_FRAMES, frameCount / 2);
        for (cv::Mat frame; frames.size() < 12 && capture.read(frame);)
            frames.push_back(frame.clone());
        CHECK(frames.size() == 12);

        const auto hips = [](const Pose& p) {
            return cv::Point2f((p.landmarks[LeftHip].x + p.landmarks[RightHip].x) / 2.f,
                               (p.landmarks[LeftHip].y + p.landmarks[RightHip].y) / 2.f);
        };

        // Alone in the frame: found on every frame, moving smoothly.
        {
            TrackState state;
            cv::Point2f previous;
            double ms = 0.0;
            for (std::size_t i = 0; i < frames.size(); ++i)
            {
                const auto start = std::chrono::steady_clock::now();
                const Pose pose = estimator.track(frames[i], state);
                ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
                CHECK(pose.detected && pose.tracked);
                CHECK(state.lostFrames == 0);
                if (i > 0)
                    CHECK(cv::norm(hips(pose) - previous) < 0.1);
                previous = hips(pose);
            }
            std::printf("tracking: %.0f ms per frame\n", ms / frames.size());
        }

        // A group: each frame beside its mirror image. Whichever dancer is picked is the one followed,
        // on every frame, and the other one never is.
        std::vector<cv::Mat> group;
        for (const cv::Mat& frame : frames)
        {
            cv::Mat mirrored, both;
            cv::flip(frame, mirrored, 1);
            cv::hconcat(frame, mirrored, both);
            group.push_back(both);
        }
        for (const float side : {0.25f, 0.75f})
        {
            TrackState state;
            state.pick = cv::Point2f(side, 0.5f);
            for (const cv::Mat& frame : group)
            {
                const Pose pose = estimator.track(frame, state);
                CHECK(pose.detected);
                if (pose.detected)
                    CHECK(side < 0.5f ? hips(pose).x < 0.5f : hips(pose).x > 0.5f);
            }
        }
        // Nobody picked: the most confident person is taken and then kept, never swapped for the other.
        {
            TrackState state;
            bool leftSide = false;
            for (std::size_t i = 0; i < group.size(); ++i)
            {
                const Pose pose = estimator.track(group[i], state);
                CHECK(pose.detected);
                if (!pose.detected)
                    continue;
                if (i == 0)
                    leftSide = hips(pose).x < 0.5f;
                CHECK((hips(pose).x < 0.5f) == leftSide);
            }
        }

        // The dancer leaves: nothing is found, and they're not mistaken for anyone else. When they
        // return where they were, they're found again.
        {
            TrackState state;
            CHECK(estimator.track(frames[0], state).detected);
            const Pose gone = estimator.track(cv::Mat::zeros(frames[0].size(), frames[0].type()), state);
            CHECK(!gone.detected && gone.tracked && state.lostFrames == 1);
            CHECK(estimator.track(frames[1], state).detected && state.lostFrames == 0);
        }
    }

    if (failures == 0)
        std::printf("All pose estimator tests passed\n");
    return failures == 0 ? 0 : 1;
}
