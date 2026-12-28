#pragma once

// The clump layout grass and moss share, on the ground and on walls, and the triangles plants and ice crystals are
// placed over

#include "gfx_opengl_postfx_internal.h"

#include <algorithm>
#include <cmath>

namespace Fast {

// World units between clumps on the grid they grow on, and cells along a side of the tiles the grid is culled in
constexpr float kGrassCell = 4.5f;
constexpr int kGrassTileCells = 16;
constexpr float kGrassTileSize = kGrassCell * kGrassTileCells;
// A clump's leaves (blades of grass or of moss), each a triangle strip zigzagging up its rows to a point, joined to
// the next by repeating its first and last vertex
constexpr int kGrassBladeRows = 3;
constexpr int kGrassBladeVerts = 2 * kGrassBladeRows + 3;
// Blades in a full clump of grass
constexpr int kGrassBlades = 8;
constexpr int kGrassClumpVerts = kGrassBlades * kGrassBladeVerts;
// Grass turns around a wall's top edge over this many times its height, on either side of it
constexpr float kGrassCornerScale = 2.0f;
// Ground map texels the corner map looks out at most
constexpr int kGrassCornerMaxSteps = 8;
// Clumps an instance draws. A tile's clumps divide evenly among its instances, every cell of it or the fewest kept.
constexpr int kGrassClumpsPerInstance = 16;
// Plants thin out with distance: every cell grows a clump out to the first share of the reach, every second cell along
// each side out to the second, and every fourth to the reach itself
constexpr float kGrassThinReach[3] = { 0.5f, 0.75f, 1.0f };
constexpr int kGrassMaxStride = 4;
static_assert((kGrassTileCells / kGrassMaxStride) * (kGrassTileCells / kGrassMaxStride) % kGrassClumpsPerInstance == 0);
// Moss grows a few blades a plant, on a finer grid in the same tiles, its spacing a setting. Its plants are the grid's
// clumps; its own clumps are groups of them.
constexpr int kMossLeaves = 4;
constexpr float kMossSpacingRange[2] = { 1.0f, 8.0f };
// How far moss stands off its surface, for the largest it's set to grow, grown to fill in as finer levels thin out
constexpr float kMossTallestScale = 2.0f;
// A tile's cells along a side round up to a multiple of this, so the clumps of a tile divide evenly among its instances
constexpr int kTileCellsMultiple = 4;
static_assert(kTileCellsMultiple * kTileCellsMultiple % kGrassClumpsPerInstance == 0);
// Moss's blades run their strip over an outline of seven points
static_assert(kGrassBladeVerts - 2 == 7);

// World units over which grass turns around a wall's top edge, on either side of it
inline float GrassCornerRadius(const PostFxSettings& s) {
    return std::max(s.grassHeight * kGrassCornerScale, 1.0f);
}

// Every how many cells along each side can grow a clump this far off
inline int StrideAt(float dist, float reach) {
    int stride = 1;
    for (int level = 0; level < 2 && dist >= reach * kGrassThinReach[level]; level++) {
        stride *= 2;
    }
    return stride;
}

// The cells along a tile's side a stride draws, on a grid of cells this many world units apart: every cell of the grid
// whose origin lies in the tile, then any left over to fill out the multiple, which grow nothing
inline int TileCellsAt(float cell, int stride) {
    const int cells = (int)std::ceil(kGrassTileSize / (cell * stride) - 1e-3f);
    return (cells + kTileCellsMultiple - 1) / kTileCellsMultiple * kTileCellsMultiple;
}

// The moss clump map's squares, side by side: the ground's plants', then walls' on the world plane nearest theirs, by
// the axis they face most along
enum MossClumpSquare { kMossClumpGround, kMossClumpWallX, kMossClumpWallZ, kMossClumpWallY, kMossClumpSquares };

inline float MossSpacing(const PostFxSettings& s) {
    return std::clamp(s.mossSpacing, kMossSpacingRange[0], kMossSpacingRange[1]);
}

// World units across an average clump of moss
inline float MossClumpSpan(const PostFxSettings& s) {
    return std::max(s.mossClumpSize, 1.0f) * MossSpacing(s);
}

inline float MossReach(const PostFxSettings& s) {
    return std::max(s.mossDistance, 1.0f);
}

inline float MossTallest(const PostFxSettings& s) {
    return s.mossSize * kMossTallestScale;
}

// A wall or ground triangle as captured: its corners, its area and which way it faces
struct PlantTriangle {
    const float* corners[3];
    float area;
    float normal[3];
};

inline PlantTriangle TriangleOf(const float* verts, int tri) {
    PlantTriangle t;
    for (int k = 0; k < 3; k++) {
        t.corners[k] = verts + ((size_t)tri * 3 + k) * kPostFxGroundVertexFloats;
    }
    float ab[3], ac[3];
    for (int j = 0; j < 3; j++) {
        ab[j] = t.corners[1][j] - t.corners[0][j];
        ac[j] = t.corners[2][j] - t.corners[0][j];
    }
    const float cross[3] = { ab[1] * ac[2] - ab[2] * ac[1], ab[2] * ac[0] - ab[0] * ac[2],
                             ab[0] * ac[1] - ab[1] * ac[0] };
    const float length = std::sqrt(cross[0] * cross[0] + cross[1] * cross[1] + cross[2] * cross[2]);
    t.area = 0.5f * length;
    for (int j = 0; j < 3; j++) {
        t.normal[j] = length > 0.0f ? cross[j] / length : 0.0f;
    }
    return t;
}

// Whether the triangle, its bounds widened by pad, lies within reach of the eye, and how far off squared
inline bool TriangleNear(const PostFxFrame& frame, const PlantTriangle& t, float reach, float pad, PostFxBounds& bounds,
                         float& distSq) {
    distSq = 0.0f;
    for (int j = 0; j < 3; j++) {
        bounds.min[j] = std::min({ t.corners[0][j], t.corners[1][j], t.corners[2][j] }) - pad;
        bounds.max[j] = std::max({ t.corners[0][j], t.corners[1][j], t.corners[2][j] }) + pad;
        const float d = std::max({ bounds.min[j] - frame.eye[j], 0.0f, frame.eye[j] - bounds.max[j] });
        distSq += d * d;
    }
    return distSq <= reach * reach;
}

// ...and shows in the camera's view
inline bool TriangleShows(const PostFxFrame& frame, const PlantTriangle& t, float reach, float pad, float& distSq) {
    PostFxBounds bounds;
    return TriangleNear(frame, t, reach, pad, bounds, distSq) && PostFxBoxVisible(&frame.viewProj[0][0], bounds, true);
}

// Whether any of the batches' growth maps grow a placed plant (kPostFxWallMoss, ...)
inline bool AnyBatchGrows(const PostFxGroundBatch* batches, size_t count, uint8_t flag) {
    return std::any_of(batches, batches + count,
                       [flag](const PostFxGroundBatch& batch) { return (batch.material.placedPlants & flag) != 0; });
}

} // namespace Fast
