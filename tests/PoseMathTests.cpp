// Tests for the BlazePose geometry/decoding, the pose cache and the mask's depth shading. No models needed.
#include "BlazePoseMath.hpp"
#include "DancerCamera.hpp"
#include "MaskDepth.hpp"
#include "PoseCache.hpp"
#include "TimeFormat.hpp"

#include <opencv2/imgproc.hpp>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <numbers>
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

bool near(double a, double b, double eps = 1e-4)
{
    return std::abs(a - b) < eps;
}

bool near(cv::Point2f a, cv::Point2f b, double eps = 1e-3)
{
    return near(a.x, b.x, eps) && near(a.y, b.y, eps);
}

blazepose::Detection detection(float x, float y, float size, float score)
{
    blazepose::Detection d;
    d.box = {x, y, size, size};
    d.keypoints.fill({x + size / 2.f, y + size / 2.f});
    d.score = score;
    return d;
}
}

int main()
{
    using namespace blazepose;

    // ---- Anchors ----
    const std::vector<cv::Point2f> anchors = generateAnchors();
    CHECK(anchors.size() == static_cast<std::size_t>(kNumAnchors));
    CHECK(near(anchors[0], {0.5f / 28.f, 0.5f / 28.f}));
    CHECK(near(anchors[1], anchors[0]));                         // 2 anchors per cell at stride 8
    CHECK(near(anchors[2], {1.5f / 28.f, 0.5f / 28.f}));
    CHECK(near(anchors[28 * 28 * 2], {0.5f / 14.f, 0.5f / 14.f})); // first stride-16 anchor
    CHECK(near(anchors.back(), {6.5f / 7.f, 6.5f / 7.f}));         // last stride-32 anchor

    // ---- Detection decoding ----
    {
        std::vector<float> boxes(kNumAnchors * kDetectorValuesPerBox, 0.f);
        std::vector<float> scores(kNumAnchors, -10.f); // sigmoid ~ 0: filtered out
        const int i = 100;
        float* r = &boxes[i * kDetectorValuesPerBox];
        r[0] = 22.4f; // +0.1 in normalized units
        r[1] = -11.2f; // -0.05
        r[2] = 44.8f; // w 0.2
        r[3] = 89.6f; // h 0.4
        r[4] = 0.f;
        r[5] = 22.4f; // keypoint 0 at anchor + (0, 0.1)
        scores[i] = 2.f;
        scores[i + 1] = 300.f; // clipped, still a valid score of ~1
        const auto dets = decodeDetections(boxes.data(), scores.data(), anchors);
        CHECK(dets.size() == 2);
        const cv::Point2f a = anchors[i];
        CHECK(near(dets[0].score, sigmoid(2.f)));
        CHECK(near(dets[0].box.x + dets[0].box.width / 2.f, a.x + 0.1f));
        CHECK(near(dets[0].box.y + dets[0].box.height / 2.f, a.y - 0.05f));
        CHECK(near(dets[0].box.width, 0.2f) && near(dets[0].box.height, 0.4f));
        CHECK(near(dets[0].keypoints[0], {a.x, a.y + 0.1f}));
        CHECK(near(dets[1].score, 1.f));
    }

    // ---- Weighted NMS ----
    {
        // Two overlapping boxes merge into a score-weighted average; a distant one stays separate.
        const auto merged = weightedNms({detection(0.10f, 0.10f, 0.2f, 0.6f), detection(0.12f, 0.10f, 0.2f, 0.9f),
                                         detection(0.70f, 0.70f, 0.2f, 0.8f)});
        CHECK(merged.size() == 2);
        CHECK(near(merged[0].score, 0.9f)); // keeps the best score
        CHECK(near(merged[0].box.x, (0.10f * 0.6f + 0.12f * 0.9f) / 1.5f));
        CHECK(near(merged[1].box.x, 0.70f));
        // A degenerate (zero-area) box must not loop forever.
        CHECK(weightedNms({detection(0.5f, 0.5f, 0.f, 0.7f)}).size() == 1);
    }

    // ---- ROI geometry ----
    {
        // Full frame of a portrait video: square ROI the size of the long side, centered.
        const Roi full = fullFrameRoi({720, 1280});
        CHECK(near(full.center, {360.f, 640.f}) && near(full.size, 1280.f) && near(full.rotation, 0.f));
        // Letterboxing: the frame's top-left corner lands at the padding offset in the crop.
        const cv::Matx23f m = cropToFrame(full, 224);
        CHECK(near(transformPoint(m, {(224.f - 224.f * 720 / 1280) / 2.f, 0.f}), {0.f, 0.f}));
        CHECK(near(transformPoint(m, {112.f, 112.f}), {360.f, 640.f}));

        // Upright person: scale point straight above the hips -> no rotation.
        const Roi upright = alignedRoi({400.f, 600.f}, {400.f, 400.f});
        CHECK(near(upright.rotation, 0.f));
        CHECK(near(upright.size, 2.f * 200.f * kRoiScale));
        CHECK(near(upright.center, {400.f, 600.f}));
        // The crop's top-middle is directly above the center in the frame.
        const cv::Matx23f up = cropToFrame(upright, 256);
        CHECK(near(transformPoint(up, {128.f, 0.f}), {400.f, 600.f - upright.size / 2.f}));

        // Person lying with the head to the right: the crop's "up" points right in the frame.
        const Roi sideways = alignedRoi({400.f, 600.f}, {600.f, 600.f});
        CHECK(near(sideways.rotation, std::numbers::pi_v<float> / 2.f));
        CHECK(near(transformPoint(cropToFrame(sideways, 256), {128.f, 0.f}), {400.f + sideways.size / 2.f, 600.f}));

        // Projecting crop points back to the frame round-trips through the inverse transform.
        const Roi tilted = alignedRoi({300.f, 500.f}, {380.f, 350.f});
        const cv::Matx23f t = cropToFrame(tilted, 256);
        const cv::Matx33f full3(t(0, 0), t(0, 1), t(0, 2), t(1, 0), t(1, 1), t(1, 2), 0.f, 0.f, 1.f);
        const cv::Matx33f inv3 = full3.inv();
        const cv::Matx23f inv(inv3(0, 0), inv3(0, 1), inv3(0, 2), inv3(1, 0), inv3(1, 1), inv3(1, 2));
        const cv::Point2f p(123.f, 456.f);
        CHECK(near(transformPoint(t, transformPoint(inv, p)), p));

        // extractCrop samples the right place: a bright pixel at the ROI center ends up mid-crop.
        cv::Mat frame(400, 300, CV_8UC3, cv::Scalar::all(0));
        cv::circle(frame, {150, 250}, 6, cv::Scalar::all(255), cv::FILLED);
        const cv::Mat crop = extractCrop(frame, alignedRoi({150.f, 250.f}, {150.f, 150.f}), 256);
        CHECK(crop.cols == 256 && crop.rows == 256);
        CHECK(crop.at<cv::Vec3b>(128, 128)[0] == 255);
        CHECK(crop.at<cv::Vec3b>(5, 5)[0] == 0);
    }

    // ---- Landmark decoding ----
    {
        std::vector<float> raw(kLandmarkModelPoints * kLandmarkValuesPerPoint, 0.f);
        // Landmark 0 at the crop's top-middle, aux point 33 at its center.
        raw[0] = 128.f;
        raw[1] = 0.f;
        raw[3] = 3.f;
        raw[33 * kLandmarkValuesPerPoint + 0] = 128.f;
        raw[33 * kLandmarkValuesPerPoint + 1] = 128.f;
        const Roi roi = alignedRoi({400.f, 600.f}, {400.f, 400.f});
        Pose pose;
        decodeLandmarks(raw.data(), roi, {800, 1000}, pose);
        CHECK(near(pose.landmarks[Nose].x, 0.5f));
        CHECK(near(pose.landmarks[Nose].y, (600.f - roi.size / 2.f) / 1000.f));
        CHECK(near(pose.landmarks[Nose].visibility, sigmoid(3.f)));
        CHECK(near(pose.roiHint[0], {0.5f, 0.6f}));
    }

    // ---- frameForTime ----
    CHECK(frameForTime(3.0 / 30.0, 30.0, 100) == 3); // k / fps maps to frame k despite rounding
    CHECK(frameForTime(-1.0, 30.0, 100) == 0);
    CHECK(frameForTime(10.0, 30.0, 100) == 99);

    // ---- Pose cache: missing keyframe frames ----
    {
        BeatTimeline beats;
        beats.reset(2.0); // 120 BPM: keyframes at 0, 0.5, 1.0, 1.5 s
        PoseCache cache;
        CHECK((missingKeyframeFrames(beats, cache, 30.0, 60) == std::vector<int>{0, 15, 30, 45}));
        cache.insert(15, Pose{});
        CHECK((missingKeyframeFrames(beats, cache, 30.0, 60) == std::vector<int>{0, 30, 45}));
        // Grid edits reuse cached frames; only the new frames go missing.
        beats.setStartTime(0.5); // keyframes at 0.5, 1.0, 1.5
        CHECK((missingKeyframeFrames(beats, cache, 30.0, 60) == std::vector<int>{30, 45}));
        // At a very low frame rate two keyframes share a frame; it's listed once.
        CHECK((missingKeyframeFrames(beats, PoseCache{}, 1.0, 2) == std::vector<int>{0, 1}));
    }

    // ---- Following a dancer: the frames to cover, and which of them are done ----
    {
        BeatTimeline beats;
        beats.reset(2.0); // keyframe frames 0, 15, 30, 45 at 30 fps
        const FrameSpan span = keyframeSpan(beats, 30.0, 60);
        CHECK(span.first == 0 && span.last == 45 && span.size() == 46);
        CHECK((keyframeFrames(beats, 30.0, 60) == std::vector<int>{0, 15, 30, 45}));
        CHECK(FrameSpan{}.empty() && FrameSpan{}.size() == 0);

        PoseCache cache;
        CHECK(untrackedFrameCount(span, cache) == 46);
        Pose untracked;
        cache.insert(0, untracked); // found by plain keyframe detection: still to be tracked
        CHECK(untrackedFrameCount(span, cache) == 46);
        Pose tracked;
        tracked.tracked = true; // even a frame where the dancer was lost counts as done
        for (int frame = 0; frame <= 20; ++frame)
            cache.insert(frame, tracked);
        CHECK(untrackedFrameCount(span, cache) == 25);
        CHECK(untrackedFrameCount({}, cache) == 0);
    }

    // ---- Following a dancer: which person the detector found is meant ----
    {
        // Three dancers 100 px apart, boxes 80 wide and 200 tall, mid-hips at their centers.
        std::vector<Candidate> group;
        for (int i = 0; i < 3; ++i)
        {
            Candidate c;
            c.box = cv::Rect2f(100.f * i, 0.f, 80.f, 200.f);
            c.roi.center = {100.f * i + 40.f, 100.f};
            group.push_back(c);
        }
        CHECK(nearestCandidate(group, {135.f, 100.f}, 50.f) == 1); // 5 px from the middle dancer's hips
        CHECK(nearestCandidate(group, {65.f, 100.f}, 50.f) == 0);  // nearer the first than the second
        CHECK(nearestCandidate(group, {135.f, 100.f}, 2.f) == -1); // nobody that close
        CHECK(nearestCandidate({}, {0.f, 0.f}, 1e6f) == -1);

        CHECK(candidateAt(group, {240.f, 10.f}) == 2);   // on the third dancer's head
        CHECK(candidateAt(group, {10.f, 190.f}) == 0);   // at the first one's feet
        CHECK(candidateAt(group, {85.f, 100.f}) == 0);   // between two boxes: the nearer center
        CHECK(candidateAt(group, {600.f, 100.f}) == 2);  // outside every box: still the nearest
        CHECK(candidateAt({}, {1.f, 1.f}) == -1);

        // Overlapping boxes (one dancer behind another): the click goes to the box it's nearer the middle of.
        std::vector<Candidate> overlapping(2);
        overlapping[0].box = cv::Rect2f(0.f, 0.f, 100.f, 200.f);
        overlapping[1].box = cv::Rect2f(60.f, 0.f, 100.f, 200.f);
        CHECK(candidateAt(overlapping, {100.f, 100.f}) == 1); // inside both; middle of the second
        CHECK(candidateAt(overlapping, {70.f, 100.f}) == 0);  // inside both; nearer the first's middle
        CHECK(candidateAt(overlapping, {20.f, 100.f}) == 0);  // only the first holds it
    }

    // ---- Dancer camera: follows the tracked dancer, smoothed, and frames them at a steady size ----
    {
        const auto trackedPose = [](float x, float y, bool detected = true) {
            Pose p;
            p.tracked = true;
            p.detected = detected;
            p.roiHint[0] = {x, y};
            p.roiHint[1] = {x, y - 0.2f}; // a body radius of 0.2 frame heights
            return p;
        };
        DancerCamera camera;
        PoseCache cache;
        CHECK(!camera.center(cache, 10, 30.0));
        CHECK(camera.bodyRadius(cache, {100, 200}) == 0.f);

        // The dancer walks right at a steady pace, one hundredth of the frame per frame.
        for (int f = 0; f <= 100; ++f)
            cache.insert(f, trackedPose(0.2f + 0.01f * f, 0.5f));
        const auto middle = camera.center(cache, 50, 30.0);
        CHECK(middle && near(middle->x, 0.7f, 1e-3) && near(middle->y, 0.5f, 1e-3)); // the average of a line is its middle
        // Looking where they were last seen when nothing is near: 30 frames past the end (inside 2 s)...
        const auto after = camera.center(cache, 130, 30.0);
        CHECK(after && near(after->x, 1.2f, 1e-3));
        CHECK(!camera.center(cache, 400, 30.0)); // ...but not 300 frames past it
        CHECK(near(camera.bodyRadius(cache, {100, 200}), 40.f, 1e-3)); // 0.2 of 200 px
        CHECK(near(camera.bodyRadius(cache, {100, 400}), 80.f, 1e-3)); // the frame size matters

        // A frame the dancer was lost on (and a pose the tracker didn't make) doesn't count.
        PoseCache sparse;
        sparse.insert(10, trackedPose(0.4f, 0.4f, false));
        Pose plain = trackedPose(0.9f, 0.9f);
        plain.tracked = false;
        sparse.insert(11, plain);
        CHECK(!camera.center(sparse, 10, 30.0));
        CHECK(camera.bodyRadius(sparse, {100, 200}) == 0.f); // recomputed: the poses changed
        sparse.insert(12, trackedPose(0.3f, 0.6f));
        const auto lone = camera.center(sparse, 10, 30.0);
        CHECK(lone && near(lone->x, 0.3f, 1e-3) && near(lone->y, 0.6f, 1e-3));

        // A sudden move (a step to another place) is eased over about half a second either side.
        PoseCache jump;
        for (int f = 0; f <= 100; ++f)
            jump.insert(f, trackedPose(f < 60 ? 0.2f : 0.8f, 0.5f));
        const auto before = camera.center(jump, 30, 30.0), during = camera.center(jump, 59, 30.0),
                   later = camera.center(jump, 60, 30.0), well = camera.center(jump, 90, 30.0);
        CHECK(before && near(before->x, 0.2f, 1e-3) && well && near(well->x, 0.8f, 1e-3));
        CHECK(during && later && during->x > 0.2f && later->x > during->x && later->x < 0.8f);

        // Framing: the dancer's center lands in the middle of the pane, at a zoom that doesn't depend on where they are.
        const cv::Rect2f pane(100.f, 50.f, 400.f, 300.f);
        const auto left = DancerCamera::shot({100, 200}, pane, {0.3f, 0.5f}, 40.f);
        const auto right = DancerCamera::shot({100, 200}, pane, {0.7f, 0.2f}, 40.f);
        CHECK(left && right);
        if (left && right)
        {
            const float zoom = 0.85f * 300.f / (2.f * 40.f * 1.25f); // the dancer's box fills 85% of the short side
            CHECK(near(left->width, 100.f * zoom, 1e-2) && near(left->height, 200.f * zoom, 1e-2));
            CHECK(near(left->width, right->width, 1e-3));
            CHECK(near(left->x + 0.3f * left->width, 300.f, 1e-2) && near(left->y + 0.5f * left->height, 200.f, 1e-2));
            CHECK(near(right->x + 0.7f * right->width, 300.f, 1e-2) && near(right->y + 0.2f * right->height, 200.f, 1e-2));
        }
        CHECK(!DancerCamera::shot({100, 200}, pane, {0.5f, 0.5f}, 0.f)); // no dancer size known
        const auto tiny = DancerCamera::shot({100, 200}, pane, {0.5f, 0.5f}, 0.5f); // a speck isn't zoomed in forever
        CHECK(tiny && near(tiny->width, 100.f * DancerCamera::kMaxZoom, 1e-2));
    }

    // ---- Held keyframe: the last keyframe's frame until the next one ----
    {
        BeatTimeline beats;
        beats.reset(2.0); // keyframe frames 0, 15, 30, 45 at 30 fps
        CHECK(heldKeyframeFrame(beats, 0, 30.0, 60) == 0);
        CHECK(heldKeyframeFrame(beats, 14, 30.0, 60) == 0);
        CHECK(heldKeyframeFrame(beats, 15, 30.0, 60) == 15);
        CHECK(heldKeyframeFrame(beats, 59, 30.0, 60) == 45);
        beats.setStartTime(0.5);
        CHECK(heldKeyframeFrame(beats, 10, 30.0, 60) == -1); // before the start beat
        // A keyframe between frames is held from the frame it's cached under (frame 30 for 1.02 s).
        beats.moveKeyframe(1, 1.02);
        CHECK(heldKeyframeFrame(beats, 30, 30.0, 60) == 30);
    }

    // ---- Mask depth shading ----
    {
        // A square frame whose 256x256 mask crop covers it exactly, so crop pixel = normalized * 256.
        Pose pose;
        pose.detected = true;
        pose.mask = cv::Mat(256, 256, CV_8U, cv::Scalar(255));
        pose.maskToFrame = cv::Matx23f(1.f / 256, 0.f, 0.f, 0.f, 1.f / 256, 0.f);
        const auto place = [&](PoseLandmark i, float x, float y, float z = 0.f) {
            pose.landmarks[i] = {x / 256.f, y / 256.f, z / 256.f, 1.f, 1.f};
        };
        // Everything at the hips except the torso and the right arm, whose forearm crosses the torso.
        for (int i = 0; i < kNumPoseLandmarks; ++i)
            place(static_cast<PoseLandmark>(i), 128.f, 150.f);
        place(LeftShoulder, 156.f, 80.f);
        place(RightShoulder, 100.f, 80.f);
        place(LeftHip, 148.f, 150.f);
        place(RightHip, 108.f, 150.f);
        const auto armDepth = [&](float z) {
            place(RightElbow, 110.f, 115.f, z);
            place(RightWrist, 170.f, 115.f, z);
            place(RightIndex, 170.f, 115.f, z);
            return maskDepthShade(pose);
        };
        // The shade is finer than the mask; look things up by crop pixel.
        const auto at = [](const cv::Mat& shade, cv::Point cropPixel) {
            return static_cast<int>(shade.at<std::uint8_t>(cropPixel * kMaskDepthScale));
        };
        const cv::Point overlap(140, 115), torsoOnly(140, 135);

        const cv::Mat front = armDepth(-60.f); // forearm close to the camera, in front of the torso
        CHECK(front.size() == pose.mask.size() * kMaskDepthScale && front.type() == CV_8U);
        CHECK(cv::countNonZero(front) == static_cast<int>(front.total())); // shaded even where no part reaches
        CHECK(at(front, overlap) > at(front, torsoOnly) + 30);
        // No dark line where the forearm's edge crosses the torso: nothing in that column is darker.
        double darkest = 0.0;
        cv::minMaxLoc(front(cv::Rect(overlap.x * kMaskDepthScale, 100 * kMaskDepthScale, 1, 40 * kMaskDepthScale)),
                      &darkest);
        CHECK(darkest == at(front, torsoOnly));

        const cv::Mat behind = armDepth(60.f); // the torso covers the forearm
        CHECK(at(behind, overlap) == at(behind, torsoOnly));
        // Past the torso the forearm shows, dimmer than when it was in front.
        const cv::Point pastTorso(200, 115);
        CHECK(at(behind, pastTorso) + 30 < at(front, pastTorso));

        CHECK(maskDepthShade(Pose{}).empty());
    }

    if (failures == 0)
        std::printf("All pose math tests passed\n");
    return failures == 0 ? 0 : 1;
}
