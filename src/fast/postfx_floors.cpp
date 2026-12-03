#include "fast/postfx_floors.h"

#include <algorithm>
#include <cmath>

namespace Fast {

namespace {

constexpr int kFloorFloats = 4; // x, y, z, and whether it is grass, a corner
// Cells across the ground at least this wide, and at most this many along a side
constexpr float kMinCellSize = 64.0f;
constexpr int kMaxCells = 512;
// A floor may lie this far above the point it is looked for under, which sits on a wall a little above its foot
constexpr float kFloorMargin = 1.0f;

// The height of the triangle at (x, z), false outside it seen from above
bool HeightIn(const float* c, float x, float z, float& y) {
    const float ax = c[0], az = c[2], bx = c[3], bz = c[5], cx = c[6], cz = c[8];
    const float det = (bz - cz) * (ax - cx) + (cx - bx) * (az - cz);
    if (std::abs(det) < 1e-6f) {
        return false;
    }
    const float u = ((bz - cz) * (x - cx) + (cx - bx) * (z - cz)) / det;
    const float v = ((cz - az) * (x - cx) + (ax - cx) * (z - cz)) / det;
    const float w = 1.0f - u - v;
    constexpr float kEdge = -1e-4f;
    if (u < kEdge || v < kEdge || w < kEdge) {
        return false;
    }
    y = u * c[1] + v * c[4] + w * c[7];
    return true;
}

} // namespace

void PostFxFloorIndex::Update(const PostFxParams& params) {
    if (mBuilt && mVersion == params.floorsVersion) {
        return;
    }
    mBuilt = true;
    mVersion = params.floorsVersion;
    const int floors = params.floorTris != nullptr ? std::max(params.numFloorTris, 0) : 0;
    mCorners.resize((size_t)floors * 9);
    float max[2] = { -1e30f, -1e30f };
    mMin[0] = mMin[1] = 1e30f;
    for (int f = 0; f < floors; f++) {
        for (int k = 0; k < 3; k++) {
            const float* in = params.floorTris + ((size_t)f * 3 + k) * kFloorFloats;
            std::copy(in, in + 3, mCorners.begin() + (size_t)f * 9 + k * 3);
            mMin[0] = std::min(mMin[0], in[0]);
            mMin[1] = std::min(mMin[1], in[2]);
            max[0] = std::max(max[0], in[0]);
            max[1] = std::max(max[1], in[2]);
        }
    }
    if (floors == 0) {
        mCells[0] = mCells[1] = 0;
        mCellStart.assign(1, 0);
        mCellFloors.clear();
        return;
    }
    mCellSize = std::max(kMinCellSize, std::max(max[0] - mMin[0], max[1] - mMin[1]) / kMaxCells);
    for (int a = 0; a < 2; a++) {
        mCells[a] = (int)((max[a] - mMin[a]) / mCellSize) + 1;
    }
    // Each floor goes in every cell its bounds cross: counted, then laid out cell by cell
    std::vector<uint32_t> counts((size_t)mCells[0] * mCells[1] + 1, 0);
    auto forCells = [&](int f, auto visit) {
        const float* c = &mCorners[(size_t)f * 9];
        const int x0 = (int)((std::min({ c[0], c[3], c[6] }) - mMin[0]) / mCellSize);
        const int x1 = (int)((std::max({ c[0], c[3], c[6] }) - mMin[0]) / mCellSize);
        const int z0 = (int)((std::min({ c[2], c[5], c[8] }) - mMin[1]) / mCellSize);
        const int z1 = (int)((std::max({ c[2], c[5], c[8] }) - mMin[1]) / mCellSize);
        for (int z = z0; z <= z1; z++) {
            for (int x = x0; x <= x1; x++) {
                visit((size_t)z * mCells[0] + x);
            }
        }
    };
    for (int f = 0; f < floors; f++) {
        forCells(f, [&](size_t cell) { counts[cell]++; });
    }
    mCellStart.assign(counts.size(), 0);
    for (size_t i = 1; i < counts.size(); i++) {
        mCellStart[i] = mCellStart[i - 1] + counts[i - 1];
    }
    mCellFloors.resize(mCellStart.back());
    std::vector<uint32_t> filled(mCellStart.begin(), mCellStart.end() - 1);
    for (int f = 0; f < floors; f++) {
        forCells(f, [&](size_t cell) { mCellFloors[filled[cell]++] = (uint32_t)f; });
    }
}

int PostFxFloorIndex::CellOf(float x, float z) const {
    const int cx = (int)std::floor((x - mMin[0]) / mCellSize);
    const int cz = (int)std::floor((z - mMin[1]) / mCellSize);
    if (cx < 0 || cz < 0 || cx >= mCells[0] || cz >= mCells[1]) {
        return -1;
    }
    return cz * mCells[0] + cx;
}

bool PostFxFloorIndex::FloorBelow(float x, float y, float z, float& floorY) const {
    const int cell = CellOf(x, z);
    if (cell < 0) {
        return false;
    }
    bool found = false;
    for (uint32_t i = mCellStart[cell]; i < mCellStart[cell + 1]; i++) {
        float h;
        if (HeightIn(&mCorners[(size_t)mCellFloors[i] * 9], x, z, h) && h <= y + kFloorMargin &&
            (!found || h > floorY)) {
            floorY = h;
            found = true;
        }
    }
    return found;
}

bool PostFxFloorIndex::RootBelow(const PostFxParams& params, float x, float y, float z, float& rootY) const {
    bool found = FloorBelow(x, y, z, rootY);
    const int water = std::clamp(params.numWaterPlanes, 0, POSTFX_MAX_WATER_PLANES);
    for (int i = 0; i < water; i++) {
        const PostFxWaterPlane& w = params.waterPlanes[i];
        if (x >= w.minX && x <= w.maxX && z >= w.minZ && z <= w.maxZ && w.y <= y + kFloorMargin &&
            (!found || w.y > rootY)) {
            rootY = w.y;
            found = true;
        }
    }
    return found;
}

} // namespace Fast
