#pragma once

#include <vector>

#include "fast/postfx_frame.h"

namespace Fast {

// A fountain: water that falls from one peak to all sides. The game draws it as a tent of a few triangles, whose
// texture runs down it as a waterfall's does. Post-fx draws a round bell of falling water in its place, and a jet that
// rises inside it. It raises a little mist but wets nothing, which would take work over the whole screen for little
// that shows around something this small.
struct PostFxFountain {
    float center[2]; // x and z
    float top;       // World height of its peak
    float foot;      // ...and of where it lands
    float radius;    // World units from its middle to where it lands
    bool operator==(const PostFxFountain&) const = default;
};

// Whether a sheet of water, three corners a triangle, falls to all sides from a narrow peak, and the fountain that fits
// within it
bool PostFxFountainOf(const std::vector<PostFxFallCorner>& corners, PostFxFountain& fountain);

// Whether a triangle stands inside the bell: what the game draws the jet with, or anything else solid there
bool PostFxInsideFountain(const PostFxFountain& fountain, const float* const world[3]);

// The fountain's water, to draw in order: the far side of the bell, the jet, then the near side
void PostFxAddFountain(const PostFxFountain& fountain, const float eye[3], std::vector<PostFxFallVertex>& verts,
                       std::vector<PostFxFallBatch>& batches);

// Where its water lands
PostFxFallImpact PostFxFountainImpact(const PostFxFountain& fountain);

} // namespace Fast
