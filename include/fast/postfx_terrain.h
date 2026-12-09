#pragma once

#include <cstdint>
#include <vector>

namespace Fast {

// The scene's ground seen from above, for mist that lies on the land and follows it. Each texel holds the highest and
// the lowest floor over it, and the highest smoothed, for the thick mist that shouldn't show every ledge. Places no
// floor covers, as under walls, take the heights around them.
//
// The ground cover needs every floor, as floors stack: a ledge under a balcony lies between the balcony and the pit
// below. So each texel also holds up to kLayers floors, the highest first, and for each how far it goes on before it
// ends at a ledge, dropping away to a lower floor, or at a wall, where the ground rises or stops. Floors at
// neighboring texels within kStep of each other are one floor going on, up a slope or a small step.
struct PostFxTerrainMap {
    enum Channel { kHighest, kLowest, kSmooth, kChannels };
    enum Edge { kToLedge, kToWall, kGrass, kEdgeChannels = 4 };
    static constexpr int kLayers = 4;
    static constexpr float kNoLayer = -60000.0f; // A layer's height past the texel's last floor
    static constexpr float kStep = 40.0f;
    static constexpr float kEdgeReach = 128.0f; // World units the distances to edges span; further is as far

    int width = 0;
    int height = 0;
    float originX = 0.0f; // World x and z of the map's corner
    float originZ = 0.0f;
    float texelSize = 1.0f;
    std::vector<float> texels; // kChannels per texel, rows along x
    std::vector<float> layers; // kLayers heights per texel, rows along x
    // kLayers texels of kEdgeChannels per texel, each layer's beside the last, rows along x: the distances to its
    // floor's nearest ledge and wall, 0 to 255 over kEdgeReach, and 255 where the floor is grass
    std::vector<uint8_t> edges;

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
