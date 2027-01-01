#pragma once

#include <cstdint>
#include <vector>

namespace Fast {

// What the shaders read of a room's pools of lava: how far each point of their level lies from a shore, and the light
// the pools throw into the room above them
struct PostFxLavaMap {
    float y = 0.0f;
    float facing = 1.0f; // 1 where the lava lies on the ground, -1 where it hangs overhead

    // World units to the nearest shore from above, negative outside the pools. A texel is read at its middle.
    int shoreWidth = 0, shoreHeight = 0;
    float shoreRect[4] = {}; // World x and z of its corner, 1 / its size in world units
    std::vector<float> shore;

    // At points in the room: xyz = the way the light comes from, as long as it is strong, w = the light from all
    // around. About 1 close over a pool.
    static constexpr int kLightWidth = 48;
    static constexpr int kLightHeight = 20;
    float lightMin[3] = {};
    float lightMax[3] = {};
    std::vector<float> light; // By x, then y, then z

    bool Empty() const {
        return shore.empty();
    }
};

// From flat, level triangles, x, y and z of each corner. range: world units their light reaches.
PostFxLavaMap BuildPostFxLavaMap(const std::vector<float>& tris, float facing, float range);

// The random values and the finer cracks of the crust's pattern, the same for all lava
struct PostFxLavaPattern {
    // Hash4 (kNoise) of cells from -kCells / 2 up, each at its place modulo kCells
    static constexpr int kCells = 256;
    std::vector<float> cells;

    // How far each point lies from the edges between chips of crust, in chips, repeating every kChips
    static constexpr int kChips = 16;
    static constexpr int kChipTexels = 512;
    std::vector<uint8_t> chips;
};

PostFxLavaPattern BuildPostFxLavaPattern();

} // namespace Fast
