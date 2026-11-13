#include "PoseEstimator.hpp"

#include "BlazePoseMath.hpp"

#include <onnxruntime_cxx_api.h>
#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cmath>
#include <optional>
#include <vector>

namespace
{
using namespace blazepose;

constexpr float kMinPresence = 0.5f;
// How far from where a lost dancer was a detection may be to count as them, in body radii (the distance
// from the hips to the point that sets the body's size). It grows each frame they stay lost, as they
// can have moved further, up to a cap.
constexpr float kMatchRadii = 1.5f;
constexpr float kMatchRadiiPerLostFrame = 0.15f;
constexpr float kMaxMatchRadii = 6.f;

std::int64_t elementCount(const std::vector<std::int64_t>& shape)
{
    std::int64_t n = 1;
    for (std::int64_t d : shape)
        n *= d;
    return n;
}

struct Model
{
    std::unique_ptr<Ort::Session> session;
    std::string inputName;
    std::vector<std::string> outputNames;
    std::vector<std::vector<std::int64_t>> outputShapes;

    // Index of the first output whose shape matches, or -1. Outputs are found by shape
    // because their names depend on how the model was converted.
    int findOutput(auto&& matches) const
    {
        for (std::size_t i = 0; i < outputShapes.size(); ++i)
            if (matches(outputShapes[i]))
                return static_cast<int>(i);
        return -1;
    }

    // Runs the model on an NHWC float image and returns the requested outputs, in order.
    std::vector<Ort::Value> run(cv::Mat& input, std::initializer_list<int> outputs)
    {
        const std::array<std::int64_t, 4> shape{1, input.rows, input.cols, input.channels()};
        const Ort::MemoryInfo memory = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
        Ort::Value tensor = Ort::Value::CreateTensor<float>(memory, input.ptr<float>(), input.total() * input.channels(),
                                                            shape.data(), shape.size());
        const char* inputNamePtr = inputName.c_str();
        std::vector<const char*> names;
        for (int i : outputs)
            names.push_back(outputNames[i].c_str());
        return session->Run(Ort::RunOptions{nullptr}, &inputNamePtr, &tensor, 1, names.data(), names.size());
    }
};

bool loadModel(Ort::Env& env, const std::filesystem::path& path, int inputSize, Model& model, std::string& error)
{
    if (!std::filesystem::exists(path))
    {
        error = "Pose model not found: " + path.string();
        return false;
    }
    Ort::SessionOptions options;
    options.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
    model.session = std::make_unique<Ort::Session>(env, path.c_str(), options);

    Ort::AllocatorWithDefaultOptions allocator;
    model.inputName = model.session->GetInputNameAllocated(0, allocator).get();
    const auto inputShape = model.session->GetInputTypeInfo(0).GetTensorTypeAndShapeInfo().GetShape();
    if (inputShape.size() != 4 || inputShape[1] != inputSize || inputShape[2] != inputSize || inputShape[3] != 3)
    {
        error = "Unexpected input shape (expected 1x" + std::to_string(inputSize) + "x" + std::to_string(inputSize) +
                "x3): " + path.filename().string();
        return false;
    }
    for (std::size_t i = 0; i < model.session->GetOutputCount(); ++i)
    {
        model.outputNames.emplace_back(model.session->GetOutputNameAllocated(i, allocator).get());
        model.outputShapes.push_back(model.session->GetOutputTypeInfo(i).GetTensorTypeAndShapeInfo().GetShape());
    }
    return true;
}
}

struct PoseEstimator::Impl
{
    Ort::Env env{ORT_LOGGING_LEVEL_WARNING, "DanceApp"};
    Model detector;
    Model landmarker;
    std::vector<cv::Point2f> anchors = generateAnchors();

    int boxesOutput = -1;     // [1, 2254, 12]
    int scoresOutput = -1;    // [1, 2254, 1]
    int landmarksOutput = -1; // [1, 195]
    int presenceOutput = -1;  // [1, 1]
    int maskOutput = -1;      // [1, 256, 256, 1]

    cv::Mat input; // reused model input buffer

    // Everyone the detector finds in the frame, most confident first.
    std::vector<Candidate> detectAll(const cv::Mat& rgb)
    {
        const Roi full = fullFrameRoi(rgb.size());
        extractCrop(rgb, full, kDetectorInputSize).convertTo(input, CV_32FC3, 1.0 / 127.5, -1.0);
        const auto out = detector.run(input, {boxesOutput, scoresOutput});
        const auto detections =
            weightedNms(decodeDetections(out[0].GetTensorData<float>(), out[1].GetTensorData<float>(), anchors));

        const cv::Matx23f toFrame = cropToFrame(full, kDetectorInputSize);
        const float inputSize = static_cast<float>(kDetectorInputSize);
        std::vector<Candidate> candidates;
        for (const Detection& d : detections)
        {
            Candidate c;
            c.box = cv::Rect2f(transformPoint(toFrame, d.box.tl() * inputSize),
                               transformPoint(toFrame, d.box.br() * inputSize));
            c.roi = alignedRoi(transformPoint(toFrame, d.keypoints[0] * inputSize),
                               transformPoint(toFrame, d.keypoints[1] * inputSize));
            candidates.push_back(c);
        }
        return candidates;
    }

    // The ROI around the most confident person in the frame, if any.
    std::optional<Roi> detect(const cv::Mat& rgb)
    {
        const std::vector<Candidate> candidates = detectAll(rgb);
        if (candidates.empty())
            return std::nullopt;
        return candidates.front().roi;
    }

    Pose landmarks(const cv::Mat& rgb, const Roi& roi)
    {
        Pose pose;
        if (roi.size < 1.f)
            return pose;
        extractCrop(rgb, roi, kLandmarkInputSize).convertTo(input, CV_32FC3, 1.0 / 255.0);
        const auto out = landmarker.run(input, {landmarksOutput, presenceOutput, maskOutput});

        // The presence output is already a probability (the model ends in a sigmoid).
        pose.score = out[1].GetTensorData<float>()[0];
        pose.detected = pose.score >= kMinPresence;
        if (!pose.detected)
            return pose;
        decodeLandmarks(out[0].GetTensorData<float>(), roi, rgb.size(), pose);

        // Segmentation logits -> probability -> 8-bit mask.
        const cv::Mat logits(kLandmarkInputSize, kLandmarkInputSize, CV_32F,
                             const_cast<float*>(out[2].GetTensorData<float>()));
        cv::Mat expNeg;
        cv::exp(-logits, expNeg);
        cv::Mat probability = 1.0 / (1.0 + expNeg);
        probability.convertTo(pose.mask, CV_8U, 255.0);

        cv::Matx23f toFrame = cropToFrame(roi, kLandmarkInputSize);
        for (int c = 0; c < 3; ++c)
        {
            toFrame(0, c) /= rgb.cols;
            toFrame(1, c) /= rgb.rows;
        }
        pose.maskToFrame = toFrame;
        return pose;
    }
};

PoseEstimator::PoseEstimator() = default;
PoseEstimator::~PoseEstimator() = default;

bool PoseEstimator::load(const std::filesystem::path& modelsDir, std::string& error)
{
    impl_.reset();
    try
    {
        auto impl = std::make_unique<Impl>();
        if (!loadModel(impl->env, modelsDir / "pose_detection.onnx", kDetectorInputSize, impl->detector, error) ||
            !loadModel(impl->env, modelsDir / "pose_landmark_full.onnx", kLandmarkInputSize, impl->landmarker, error))
            return false;

        const Model& d = impl->detector;
        impl->boxesOutput = d.findOutput([](const auto& s) { return s.size() == 3 && s[2] == kDetectorValuesPerBox; });
        impl->scoresOutput = d.findOutput([](const auto& s) { return s.size() == 3 && s[1] == kNumAnchors && s[2] == 1; });

        const Model& l = impl->landmarker;
        impl->landmarksOutput = l.findOutput(
            [](const auto& s) { return elementCount(s) == kLandmarkModelPoints * kLandmarkValuesPerPoint; });
        impl->presenceOutput = l.findOutput([](const auto& s) { return elementCount(s) == 1; });
        impl->maskOutput = l.findOutput([](const auto& s) {
            return s.size() == 4 && s[1] == kLandmarkInputSize && s[2] == kLandmarkInputSize && s[3] == 1;
        });

        if (impl->boxesOutput < 0 || impl->scoresOutput < 0 || impl->landmarksOutput < 0 ||
            impl->presenceOutput < 0 || impl->maskOutput < 0)
        {
            error = "Pose models have unexpected outputs";
            return false;
        }
        impl_ = std::move(impl);
        return true;
    }
    catch (const Ort::Exception& e)
    {
        error = std::string("Could not load pose models: ") + e.what();
        return false;
    }
}

bool PoseEstimator::isLoaded() const
{
    return impl_ != nullptr;
}

Pose PoseEstimator::estimate(const cv::Mat& bgr, const Pose* previous)
{
    if (!impl_ || bgr.empty())
        return {};

    cv::Mat rgb;
    cv::cvtColor(bgr, rgb, cv::COLOR_BGR2RGB);

    Pose pose;
    if (const auto roi = impl_->detect(rgb))
        pose = impl_->landmarks(rgb, *roi);

    if (!pose.detected && previous && previous->detected)
    {
        const cv::Point2f scale(static_cast<float>(rgb.cols), static_cast<float>(rgb.rows));
        const auto toPixels = [&](cv::Point2f p) { return cv::Point2f(p.x * scale.x, p.y * scale.y); };
        pose = impl_->landmarks(rgb, alignedRoi(toPixels(previous->roiHint[0]), toPixels(previous->roiHint[1])));
    }
    return pose;
}

Pose PoseEstimator::track(const cv::Mat& bgr, TrackState& state)
{
    if (!impl_ || bgr.empty())
        return {};

    cv::Mat rgb;
    cv::cvtColor(bgr, rgb, cv::COLOR_BGR2RGB);
    const cv::Point2f scale(static_cast<float>(rgb.cols), static_cast<float>(rgb.rows));
    const auto toPixels = [&](cv::Point2f p) { return cv::Point2f(p.x * scale.x, p.y * scale.y); };

    const bool following = state.last.detected;
    Roi lastRoi;
    float radius = 0.f;
    if (following)
    {
        const cv::Point2f hips = toPixels(state.last.roiHint[0]), size = toPixels(state.last.roiHint[1]);
        lastRoi = alignedRoi(hips, size);
        radius = std::hypot(size.x - hips.x, size.y - hips.y);
    }

    Pose pose;
    // Straight on from the previous frame: no detector, so it can't hop to another dancer.
    if (following && state.lostFrames == 0)
        pose = impl_->landmarks(rgb, lastRoi);

    if (!pose.detected)
    {
        const std::vector<Candidate> candidates = impl_->detectAll(rgb);
        int chosen = -1;
        if (following)
        {
            const float radii = std::min(kMaxMatchRadii, kMatchRadii + kMatchRadiiPerLostFrame * state.lostFrames);
            chosen = blazepose::nearestCandidate(candidates, lastRoi.center, radius * radii);
        }
        else if (state.pick)
            chosen = blazepose::candidateAt(candidates, toPixels(*state.pick));
        else if (!candidates.empty())
            chosen = 0;

        if (chosen >= 0)
            pose = impl_->landmarks(rgb, candidates[chosen].roi);
        else if (following && state.lostFrames > 0) // the detector missed them: look where they were
            pose = impl_->landmarks(rgb, lastRoi);
    }

    pose.tracked = true;
    if (pose.detected)
    {
        state.last = pose;
        state.lostFrames = 0;
        state.pick.reset();
    }
    else
    {
        ++state.lostFrames;
    }
    return pose;
}
