#pragma once

#include <cstdint>
#include <vector>

namespace Fast {

// What running water carries along with it, tiling both ways: white water and ripples. Four bytes a texel: the white
// water, a lace of foam around clear holes, the slopes of the ripples along x and y, 128 for level, and their height.
// White water is ranked: as many texels hold any value as any other, so the texels over 1 - x are x of them all, and
// cutting it at a level turns that share of the water white.
struct PostFxRunningWater {
    static constexpr int kSize = 512;
    std::vector<uint8_t> texels;
};
PostFxRunningWater BuildPostFxRunningWater();

} // namespace Fast
