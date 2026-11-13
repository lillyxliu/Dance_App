#pragma once

#include <opencv2/core.hpp>

#include <array>

// One BlazePose landmark. x and y are normalized to the video frame ([0, 1] when on screen);
// z is relative depth (smaller = closer to the camera), roughly in the same scale as x.
struct Landmark
{
    float x = 0.f;
    float y = 0.f;
    float z = 0.f;
    float visibility = 0.f; // probability the point is visible (not occluded), 0..1
    float presence = 0.f;   // probability the point is inside the frame, 0..1
};

// BlazePose's 33 landmarks. "Left"/"right" are the dancer's own left and right.
enum PoseLandmark
{
    Nose,
    LeftEyeInner, LeftEye, LeftEyeOuter,
    RightEyeInner, RightEye, RightEyeOuter,
    LeftEar, RightEar,
    MouthLeft, MouthRight,
    LeftShoulder, RightShoulder,
    LeftElbow, RightElbow,
    LeftWrist, RightWrist,
    LeftPinky, RightPinky,
    LeftIndex, RightIndex,
    LeftThumb, RightThumb,
    LeftHip, RightHip,
    LeftKnee, RightKnee,
    LeftAnkle, RightAnkle,
    LeftHeel, RightHeel,
    LeftFootIndex, RightFootIndex,
    kNumPoseLandmarks
};

struct Pose
{
    bool detected = false; // false when no person was found in the frame
    bool tracked = false;  // found by following one dancer through the video, not by looking at this frame alone
    float score = 0.f;     // the model's confidence that a person is in the crop
    std::array<Landmark, kNumPoseLandmarks> landmarks{};

    // Person segmentation in the 256x256 crop the landmark model saw (CV_8U, 255 = person),
    // and the transform from crop pixels to normalized frame coordinates.
    cv::Mat mask;
    cv::Matx23f maskToFrame = cv::Matx23f::zeros();

    // The model's two auxiliary points (normalized frame coords): body center and a point
    // setting body size/rotation. Used to find the dancer again when the detector misses.
    std::array<cv::Point2f, 2> roiHint{};
};

enum class BodySide
{
    Left,
    Right,
    Center
};

constexpr BodySide landmarkSide(int index)
{
    if (index == Nose)
        return BodySide::Center;
    if (index <= LeftEyeOuter)
        return BodySide::Left;
    if (index <= RightEyeOuter)
        return BodySide::Right;
    return index % 2 == 1 ? BodySide::Left : BodySide::Right; // from LeftEar on, left/right alternate
}

struct PoseConnection
{
    PoseLandmark a;
    PoseLandmark b;
    BodySide side;
};

// The skeleton's bones (same edges as MediaPipe's POSE_CONNECTIONS).
inline constexpr std::array<PoseConnection, 35> kPoseConnections{{
    {Nose, LeftEyeInner, BodySide::Left},
    {LeftEyeInner, LeftEye, BodySide::Left},
    {LeftEye, LeftEyeOuter, BodySide::Left},
    {LeftEyeOuter, LeftEar, BodySide::Left},
    {Nose, RightEyeInner, BodySide::Right},
    {RightEyeInner, RightEye, BodySide::Right},
    {RightEye, RightEyeOuter, BodySide::Right},
    {RightEyeOuter, RightEar, BodySide::Right},
    {MouthLeft, MouthRight, BodySide::Center},
    {LeftShoulder, RightShoulder, BodySide::Center},
    {LeftShoulder, LeftElbow, BodySide::Left},
    {LeftElbow, LeftWrist, BodySide::Left},
    {LeftWrist, LeftPinky, BodySide::Left},
    {LeftWrist, LeftIndex, BodySide::Left},
    {LeftWrist, LeftThumb, BodySide::Left},
    {LeftPinky, LeftIndex, BodySide::Left},
    {RightShoulder, RightElbow, BodySide::Right},
    {RightElbow, RightWrist, BodySide::Right},
    {RightWrist, RightPinky, BodySide::Right},
    {RightWrist, RightIndex, BodySide::Right},
    {RightWrist, RightThumb, BodySide::Right},
    {RightPinky, RightIndex, BodySide::Right},
    {LeftShoulder, LeftHip, BodySide::Left},
    {RightShoulder, RightHip, BodySide::Right},
    {LeftHip, RightHip, BodySide::Center},
    {LeftHip, LeftKnee, BodySide::Left},
    {LeftKnee, LeftAnkle, BodySide::Left},
    {LeftAnkle, LeftHeel, BodySide::Left},
    {LeftHeel, LeftFootIndex, BodySide::Left},
    {LeftAnkle, LeftFootIndex, BodySide::Left},
    {RightHip, RightKnee, BodySide::Right},
    {RightKnee, RightAnkle, BodySide::Right},
    {RightAnkle, RightHeel, BodySide::Right},
    {RightHeel, RightFootIndex, BodySide::Right},
    {RightAnkle, RightFootIndex, BodySide::Right},
}};
