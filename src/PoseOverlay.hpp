#pragma once

#include "Pose.hpp"

#include <SFML/Graphics.hpp>

// Draws the pose's skeleton over the video, which is shown at `videoRect` (window coordinates).
// Left side orange, right side blue, center white; landmarks the model can't see are skipped.
void drawSkeleton(sf::RenderTarget& target, const Pose& pose, sf::FloatRect videoRect);

// Tints the dancer using the pose's segmentation mask.
class MaskOverlay
{
public:
    // `frame` identifies the pose: the mask texture is only rebuilt when it changes.
    void draw(sf::RenderTarget& target, const Pose& pose, int frame, sf::Vector2u frameSize, sf::FloatRect videoRect);
    // Forget the cached mask (call when a different video is loaded).
    void invalidate() { frame_ = -1; }

private:
    int frame_ = -1;
    sf::Texture texture_;
};
