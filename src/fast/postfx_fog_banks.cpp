#include "fast/postfx_fog_banks.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace Fast {

namespace {

// Each bank's middle lies this far in from its square's edges, as a share of the square, so that banks never crowd
constexpr float kCellMargin = 0.15f;
// Banks range in size between these shares of the average
constexpr float kSizeSpread[2] = { 0.75f, 1.25f };

// A number from 0 to 1 for a square and which of its numbers is wanted, the same every time
float CellRandom(int32_t i, int32_t j, uint32_t which) {
    uint32_t h = (uint32_t)i * 0x8da6b343u ^ (uint32_t)j * 0xd8163841u ^ which * 0xcb1ab31fu ^ 0x9e3779b9u;
    h ^= h >> 16;
    h *= 0x7feb352du;
    h ^= h >> 15;
    h *= 0x846ca68bu;
    h ^= h >> 16;
    return (h >> 8) * (1.0f / 16777216.0f);
}

// The bank square (i, j) holds, if any, its middle in the air's frame, before the wind carries it
bool BankInCell(int32_t i, int32_t j, const PostFxFogBankLayout& layout, PostFxFogBank& bank) {
    if (CellRandom(i, j, 0) >= layout.amount) {
        return false;
    }
    float span = 1.0f - 2.0f * kCellMargin;
    bank.x = (i + kCellMargin + span * CellRandom(i, j, 1)) * kPostFxFogBankCell;
    bank.z = (j + kCellMargin + span * CellRandom(i, j, 2)) * kPostFxFogBankCell;
    bank.radius = 0.5f * layout.size * (kSizeSpread[0] + (kSizeSpread[1] - kSizeSpread[0]) * CellRandom(i, j, 3));
    bank.seed = CellRandom(i, j, 4);
    return true;
}

// Whether a bank's middle lies over the floors the map covers
bool OverTerrain(const PostFxTerrainMap& terrain, const PostFxFogBank& bank) {
    float u = (bank.x - terrain.originX) / terrain.texelSize;
    float v = (bank.z - terrain.originZ) / terrain.texelSize;
    return u >= 0.0f && v >= 0.0f && u < terrain.width && v < terrain.height;
}

// The lowest and the highest floors under a disc
void FloorsUnder(const PostFxTerrainMap& terrain, float x, float z, float radius, float& lowY, float& highY) {
    const float t = terrain.texelSize;
    int x0 = std::max((int)std::floor((x - radius - terrain.originX) / t), 0);
    int x1 = std::min((int)std::ceil((x + radius - terrain.originX) / t), terrain.width - 1);
    int z0 = std::max((int)std::floor((z - radius - terrain.originZ) / t), 0);
    int z1 = std::min((int)std::ceil((z + radius - terrain.originZ) / t), terrain.height - 1);
    lowY = INFINITY;
    highY = -INFINITY;
    for (int tz = z0; tz <= z1; tz++) {
        for (int tx = x0; tx <= x1; tx++) {
            lowY = std::min(lowY, terrain.At(tx, tz, PostFxTerrainMap::kLowest));
            highY = std::max(highY, terrain.At(tx, tz, PostFxTerrainMap::kHighest));
        }
    }
}

// Water over the disc lifts the highest floor under it, as the mist lies on the water
float WaterOver(const PostFxWaterPlane* water, int numWater, float x, float z, float radius, float highY) {
    for (int i = 0; i < numWater; i++) {
        const PostFxWaterPlane& w = water[i];
        if (x + radius >= w.minX && x - radius <= w.maxX && z + radius >= w.minZ && z - radius <= w.maxZ) {
            highY = std::max(highY, w.y);
        }
    }
    return highY;
}

// Lays a bank on what lies under it, false where it lies off the map's floors
bool LayBank(const PostFxTerrainMap& terrain, const PostFxWaterPlane* water, int numWater,
             const PostFxFogBankLayout& layout, float groundY, PostFxFogBank& bank) {
    float radius = FogBankReach(bank, layout);
    if (terrain.Empty()) {
        bank.lowY = bank.highY = groundY;
    } else if (OverTerrain(terrain, bank)) {
        FloorsUnder(terrain, bank.x, bank.z, radius, bank.lowY, bank.highY);
    } else {
        return false;
    }
    bank.highY = WaterOver(water, numWater, bank.x, bank.z, radius, bank.highY);
    return true;
}

float DistanceSq(const PostFxFogBank& bank, const float eye[3]) {
    float dx = bank.x - eye[0], dz = bank.z - eye[2];
    return dx * dx + dz * dz;
}

} // namespace

int PlacePostFxFogBanks(const PostFxTerrainMap& terrain, const PostFxWaterPlane* water, int numWater,
                        const float eye[3], const float drifted[2], const PostFxFogBankLayout& layout, float groundY,
                        PostFxFogBank out[kPostFxMaxFogBanks]) {
    if (layout.amount <= 0.0f || layout.size <= 0.0f) {
        return 0;
    }
    // In the air's frame, the squares any bank in range may lie in
    float reachOut = layout.range + layout.size * (1.0f + kPostFxFogBankLumps) + layout.sway;
    int32_t i0 = (int32_t)std::floor((eye[0] - drifted[0] - reachOut) / kPostFxFogBankCell);
    int32_t i1 = (int32_t)std::floor((eye[0] - drifted[0] + reachOut) / kPostFxFogBankCell);
    int32_t j0 = (int32_t)std::floor((eye[2] - drifted[1] - reachOut) / kPostFxFogBankCell);
    int32_t j1 = (int32_t)std::floor((eye[2] - drifted[1] + reachOut) / kPostFxFogBankCell);
    PostFxFogBank found[64];
    int count = 0;
    for (int32_t j = j0; j <= j1; j++) {
        for (int32_t i = i0; i <= i1 && count < 64; i++) {
            PostFxFogBank bank;
            if (!BankInCell(i, j, layout, bank)) {
                continue;
            }
            bank.x += drifted[0];
            bank.z += drifted[1];
            float near = layout.range + FogBankReach(bank, layout);
            if (DistanceSq(bank, eye) > near * near) {
                continue;
            }
            if (LayBank(terrain, water, numWater, layout, groundY, bank)) {
                found[count++] = bank;
            }
        }
    }
    std::sort(found, found + count, [eye](const PostFxFogBank& a, const PostFxFogBank& b) {
        return DistanceSq(a, eye) < DistanceSq(b, eye);
    });
    count = std::min(count, kPostFxMaxFogBanks);
    std::copy(found, found + count, out);
    return count;
}

} // namespace Fast
