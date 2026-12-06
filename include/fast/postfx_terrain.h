#pragma once

#include <cstdint>
#include <vector>

namespace Fast {

// The scene's ground seen from above, for mist that lies on the land and follows it. Each texel holds the highest and
// the lowest floor over it, the highest smoothed, for the thick mist that shouldn't show every ledge, and how much of
// the highest floor around it is grass, which the ground cover lies on top of. Places no floor covers, as under walls,
// take the heights around them and kNoFloor for their grass, so the cover can tell them from floors.
struct PostFxTerrainMap {
    enum Channel { kHighest, kLowest, kSmooth, kGrass, kChannels };
    static constexpr float kNoFloor = -1.0f;

    int width = 0;
    int height = 0;
    float originX = 0.0f; // World x and z of the map's corner
    float originZ = 0.0f;
    float texelSize = 1.0f;
    std::vector<float> texels; // kChannels per texel, rows along x

    bool Empty() const {
        return width == 0;
    }
    float At(int x, int z, Channel c) const {
        return texels[((size_t)z * width + x) * kChannels + c];
    }
};

// From the scene's floors, kPostFxFloorVertexFloats per corner (see PostFxParams::floorTris). Empty with no floors.
PostFxTerrainMap BuildPostFxTerrainMap(const float* floorTris, int numTris);

} // namespace Fast
