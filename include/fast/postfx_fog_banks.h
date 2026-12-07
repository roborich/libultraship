#pragma once

#include "fast/postfx.h"
#include "fast/postfx_terrain.h"

namespace Fast {

// Fog banks: a few thick clouds of mist lying on the ground here and there. The land is cut into squares
// kPostFxFogBankCell across, laid on the air that carries the banks on, and a share of them hold one at a place of its
// own, so that a bank stays where it lies until the wind carries it on, and new ones come in on the wind.
constexpr float kPostFxFogBankCell = 3000.0f;
constexpr int kPostFxMaxFogBanks = 8;
// How far a bank's billows push its outline out and in, as a share of its radius
constexpr float kPostFxFogBankLumps = 0.35f;

struct PostFxFogBank {
    float x = 0.0f; // Its middle
    float z = 0.0f;
    float radius = 0.0f;
    float seed = 0.0f; // 0 to 1, which sets its shape
    float lowY = 0.0f; // The lowest floor under it and the highest floor or water, as far out as it may reach
    float highY = 0.0f;
};

struct PostFxFogBankLayout {
    float amount = 0.0f; // Share of the squares that hold one, 0 to 1
    float size = 0.0f;   // World units across one, on average
    float sway = 0.0f;   // World units the gusts and Link's stirring may carry its shape from its middle
    float range = 0.0f;  // World units from the eye within which they are wanted
};

// World units from a bank's middle that it may reach
inline float FogBankReach(const PostFxFogBank& bank, const PostFxFogBankLayout& layout) {
    return bank.radius * (1.0f + kPostFxFogBankLumps) + layout.sway;
}

// The banks within range of the eye, nearest first, with the floors under them as far as they may reach
// (FogBankReach). drifted: how far the wind has carried them along x and z. groundY: where they lie in a scene with no
// floors to map. Returns how many it placed in out.
int PlacePostFxFogBanks(const PostFxTerrainMap& terrain, const PostFxWaterPlane* water, int numWater,
                        const float eye[3], const float drifted[2], const PostFxFogBankLayout& layout, float groundY,
                        PostFxFogBank out[kPostFxMaxFogBanks]);

} // namespace Fast
