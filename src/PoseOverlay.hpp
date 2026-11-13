#pragma once

#include "Pose.hpp"

#include <SFML/Graphics.hpp>

// Draws the pose's skeleton over the video, which is shown at `videoRect` (window coordinates).
// Left side orange, right side blue, center white; landmarks the model can't see are skipped.
void drawSkeleton(sf::RenderTarget& target, const Pose& pose, sf::FloatRect videoRect);

// Draws the dancer's segmentation mask over the video, which is shown at `videoRect`. Body parts are
// shaded by depth, so a limb in front of another is brighter (see maskDepthShade).
class MaskOverlay
{
public:
    // Tint strength when the mask is laid over the video. A mask drawn alone uses opacity 1.
    static constexpr float kTintOpacity = 0.45f;

    // `opacity` is 0..1. `frame` identifies the pose: the mask texture is only rebuilt when it changes
    // or the video is shown at a different size. Returns false when there is no mask to draw.
    bool draw(sf::RenderTarget& target, const Pose& pose, int frame, sf::FloatRect videoRect, float opacity);
    // Forget the cached mask (call when a different video is loaded).
    void invalidate() { frame_ = -1; }

private:
    int frame_ = -1;
    sf::Texture texture_;
};

// The split view's mask pane: `rect` filled with black, with the mask drawn solid on it when `pose`
// has one. Returns false when there is no mask (the pane is still cleared to black).
bool drawMaskOnBlack(sf::RenderTarget& target, MaskOverlay& overlay, const Pose* pose, int frame, sf::FloatRect rect);
