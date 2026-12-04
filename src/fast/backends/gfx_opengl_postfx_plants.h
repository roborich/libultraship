#pragma once

// The clump layout grass and moss share, on the ground and on walls

#include "fast/postfx.h"

#include <algorithm>

namespace Fast {

// World units between clumps on the grid they grow on, and cells along a side of the tiles the grid is culled in
constexpr float kGrassCell = 4.5f;
constexpr int kGrassTileCells = 16;
constexpr float kGrassTileSize = kGrassCell * kGrassTileCells;
// A clump's leaves (blades of grass, lobes of lichen or blades of fan moss), each a triangle strip zigzagging up its
// rows to a point, joined to the next by repeating its first and last vertex
constexpr int kGrassBladeRows = 3;
constexpr int kGrassBladeVerts = 2 * kGrassBladeRows + 3;
// Clumps an instance draws. A tile's clumps divide evenly among its instances, every cell of it or the fewest kept.
constexpr int kGrassClumpsPerInstance = 16;
// Plants thin out with distance: every cell grows a clump out to the first share of the reach, every second cell along
// each side out to the second, and every fourth to the reach itself
constexpr float kGrassThinReach[3] = { 0.5f, 0.75f, 1.0f };
constexpr int kGrassMaxStride = 4;
static_assert((kGrassTileCells / kGrassMaxStride) * (kGrassTileCells / kGrassMaxStride) % kGrassClumpsPerInstance == 0);
// Moss (lobe lichen and fan moss) grows on a finer grid in the same tiles, a few lobes or blades a clump
constexpr int kMossTileCells = 32;
constexpr int kMossLeaves = 4;
// How far moss stands off its surface, for the largest it's set to grow, grown to fill in as finer levels thin out
constexpr float kMossTallestScale = 2.0f;
static_assert((kMossTileCells / kGrassMaxStride) * (kMossTileCells / kGrassMaxStride) % kGrassClumpsPerInstance == 0);
// The lichens' shapes have a width for each row
static_assert(kGrassBladeRows == 3);

// Every how many cells along each side can grow a clump this far off
inline int StrideAt(float dist, float reach) {
    int stride = 1;
    for (int level = 0; level < 2 && dist >= reach * kGrassThinReach[level]; level++) {
        stride *= 2;
    }
    return stride;
}

inline float MossReach(const PostFxSettings& s) {
    return std::max(s.mossDistance, 1.0f);
}

inline float MossTallest(const PostFxSettings& s) {
    return std::max(s.lobeSize, s.fanSize) * kMossTallestScale;
}

} // namespace Fast
