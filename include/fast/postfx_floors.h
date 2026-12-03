#pragma once

#include <cstdint>
#include <vector>

#include "fast/postfx.h"

namespace Fast {

// Floats per floor corner in PostFxParams::floorTris: x, y, z, and whether the floor is grass
constexpr int kPostFxFloorVertexFloats = 4;

// The scene's floors, sorted into cells across the ground so the floors around a point are quick to find. Plants on
// walls root on them.
class PostFxFloorIndex {
  public:
    // Sorts the floors again only when they have changed
    void Update(const PostFxParams& params);
    // Where a plant growing up a wall from below (x, y, z) roots: the highest floor there no higher than y, or the
    // water over it. False with neither.
    bool RootBelow(const PostFxParams& params, float x, float y, float z, float& rootY) const;

  private:
    bool FloorBelow(float x, float y, float z, float& floorY) const;
    int CellOf(float x, float z) const;

    std::vector<float> mCorners;      // x, y, z of each floor's three corners
    std::vector<uint32_t> mCellStart; // Each cell's first entry in mCellFloors, then one past the last cell's
    std::vector<uint32_t> mCellFloors;
    float mMin[2] = {};
    float mCellSize = 1.0f;
    int mCells[2] = {};
    uint32_t mVersion = 0;
    bool mBuilt = false;
};

} // namespace Fast
