#include "fast/postfx_terrain.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include "fast/postfx_floors.h"

namespace Fast {

namespace {

// Texels at least this wide, and at most this many along a side
constexpr float kMinTexelSize = 8.0f;
constexpr int kMaxTexels = 1024;
// World units over which the smoothed heights are spread (about one standard deviation), and the grass
constexpr float kSmoothRadius = 160.0f;
constexpr float kGrassRadius = 16.0f;
// Box blurs that make up the smoothing; three are close to a gaussian
constexpr int kSmoothPasses = 3;

constexpr float kNone = std::numeric_limits<float>::quiet_NaN();

// One channel of heights, NaN where no floor lies
struct Grid {
    int width;
    int height;
    std::vector<float> values;

    float& At(int x, int z) {
        return values[(size_t)z * width + x];
    }
};

struct Bounds {
    float min[2] = { 1e30f, 1e30f };
    float max[2] = { -1e30f, -1e30f };
};

Bounds FloorBounds(const float* tris, int numTris) {
    Bounds b;
    for (int i = 0; i < numTris * 3; i++) {
        const float* v = tris + (size_t)i * kPostFxFloorVertexFloats;
        b.min[0] = std::min(b.min[0], v[0]);
        b.min[1] = std::min(b.min[1], v[2]);
        b.max[0] = std::max(b.max[0], v[0]);
        b.max[1] = std::max(b.max[1], v[2]);
    }
    return b;
}

// Lays the map over the floors with a texel of margin all around
PostFxTerrainMap LayOut(const Bounds& b) {
    PostFxTerrainMap map;
    float extent = std::max(b.max[0] - b.min[0], b.max[1] - b.min[1]);
    map.texelSize = std::max(kMinTexelSize, extent / (kMaxTexels - 2));
    map.originX = b.min[0] - map.texelSize;
    map.originZ = b.min[1] - map.texelSize;
    map.width = std::min((int)std::ceil((b.max[0] - b.min[0]) / map.texelSize) + 2, kMaxTexels);
    map.height = std::min((int)std::ceil((b.max[1] - b.min[1]) / map.texelSize) + 2, kMaxTexels);
    return map;
}

struct Floors {
    Grid highest;
    Grid lowest;
    Grid grass; // Of the highest
};

void Keep(Floors& floors, int x, int z, float y, float grass) {
    float& hi = floors.highest.At(x, z);
    float& lo = floors.lowest.At(x, z);
    if (std::isnan(hi) || y > hi) {
        hi = y;
        floors.grass.At(x, z) = grass;
    }
    lo = std::isnan(lo) ? y : std::min(lo, y);
}

// Each floor's height at the texel centers it covers, and at its corners' texels so that floors narrower than a texel
// still leave a mark
void Rasterize(const PostFxTerrainMap& map, const float* tris, int numTris, Floors& floors) {
    const float inv = 1.0f / map.texelSize;
    for (int f = 0; f < numTris; f++) {
        const float* a = tris + (size_t)f * 3 * kPostFxFloorVertexFloats;
        const float* b = a + kPostFxFloorVertexFloats;
        const float* c = b + kPostFxFloorVertexFloats;
        const float grass = a[3];
        // Corners in texel space
        float ax = (a[0] - map.originX) * inv, az = (a[2] - map.originZ) * inv;
        float bx = (b[0] - map.originX) * inv, bz = (b[2] - map.originZ) * inv;
        float cx = (c[0] - map.originX) * inv, cz = (c[2] - map.originZ) * inv;
        for (const float* v : { a, b, c }) {
            int x = std::clamp((int)((v[0] - map.originX) * inv), 0, map.width - 1);
            int z = std::clamp((int)((v[2] - map.originZ) * inv), 0, map.height - 1);
            Keep(floors, x, z, v[1], grass);
        }
        float det = (bz - cz) * (ax - cx) + (cx - bx) * (az - cz);
        if (std::abs(det) < 1e-6f) {
            continue;
        }
        int x0 = std::max((int)std::floor(std::min({ ax, bx, cx }) - 0.5f), 0);
        int x1 = std::min((int)std::ceil(std::max({ ax, bx, cx }) - 0.5f), map.width - 1);
        int z0 = std::max((int)std::floor(std::min({ az, bz, cz }) - 0.5f), 0);
        int z1 = std::min((int)std::ceil(std::max({ az, bz, cz }) - 0.5f), map.height - 1);
        for (int z = z0; z <= z1; z++) {
            for (int x = x0; x <= x1; x++) {
                float px = x + 0.5f, pz = z + 0.5f;
                float u = ((bz - cz) * (px - cx) + (cx - bx) * (pz - cz)) / det;
                float v = ((cz - az) * (px - cx) + (ax - cx) * (pz - cz)) / det;
                float w = 1.0f - u - v;
                if (u >= 0.0f && v >= 0.0f && w >= 0.0f) {
                    Keep(floors, x, z, u * a[1] + v * b[1] + w * c[1], grass);
                }
            }
        }
    }
}

// Fills the texels no floor covers from the ones around them: each coarser level averages what its finer one has,
// and every empty texel takes its parent's value (push-pull)
void FillGaps(Grid& grid) {
    if (grid.width <= 1 && grid.height <= 1) {
        if (std::isnan(grid.values[0])) {
            grid.values[0] = 0.0f;
        }
        return;
    }
    Grid coarse{ (grid.width + 1) / 2, (grid.height + 1) / 2, {} };
    coarse.values.assign((size_t)coarse.width * coarse.height, kNone);
    for (int z = 0; z < coarse.height; z++) {
        for (int x = 0; x < coarse.width; x++) {
            float sum = 0.0f;
            int count = 0;
            for (int dz = 0; dz < 2; dz++) {
                for (int dx = 0; dx < 2; dx++) {
                    int fx = std::min(x * 2 + dx, grid.width - 1), fz = std::min(z * 2 + dz, grid.height - 1);
                    float v = grid.At(fx, fz);
                    if (!std::isnan(v)) {
                        sum += v;
                        count++;
                    }
                }
            }
            if (count > 0) {
                coarse.At(x, z) = sum / count;
            }
        }
    }
    FillGaps(coarse);
    for (int z = 0; z < grid.height; z++) {
        for (int x = 0; x < grid.width; x++) {
            float& v = grid.At(x, z);
            if (std::isnan(v)) {
                v = coarse.At(x / 2, z / 2);
            }
        }
    }
}

// A box blur along one axis, from running sums, with the edge texels standing in past the edges
void BoxBlur(Grid& grid, int radius, bool alongX) {
    int length = alongX ? grid.width : grid.height;
    int lines = alongX ? grid.height : grid.width;
    std::vector<float> line(length);
    for (int l = 0; l < lines; l++) {
        auto at = [&](int i) -> float& { return alongX ? grid.At(i, l) : grid.At(l, i); };
        for (int i = 0; i < length; i++) {
            line[i] = at(i);
        }
        auto clamped = [&](int i) { return line[std::clamp(i, 0, length - 1)]; };
        float sum = 0.0f;
        for (int i = -radius; i <= radius; i++) {
            sum += clamped(i);
        }
        float scale = 1.0f / (2 * radius + 1);
        for (int i = 0; i < length; i++) {
            at(i) = sum * scale;
            sum += clamped(i + radius + 1) - clamped(i - radius);
        }
    }
}

Grid Smoothed(const Grid& grid, float radiusUnits, float texelSize) {
    Grid smooth = grid;
    int radius = std::max((int)std::lround(radiusUnits / texelSize / std::sqrt((float)kSmoothPasses)), 1);
    for (int pass = 0; pass < kSmoothPasses; pass++) {
        BoxBlur(smooth, radius, true);
        BoxBlur(smooth, radius, false);
    }
    return smooth;
}

// Grass shares of kNoFloor where no floor lies
void MarkNoFloor(Grid& grass, const std::vector<bool>& covered) {
    for (size_t i = 0; i < covered.size(); i++) {
        if (!covered[i]) {
            grass.values[i] = PostFxTerrainMap::kNoFloor;
        }
    }
}

void Interleave(PostFxTerrainMap& map, const Grid* channels[PostFxTerrainMap::kChannels]) {
    size_t count = (size_t)map.width * map.height;
    map.texels.resize(count * PostFxTerrainMap::kChannels);
    for (size_t i = 0; i < count; i++) {
        for (int c = 0; c < PostFxTerrainMap::kChannels; c++) {
            map.texels[i * PostFxTerrainMap::kChannels + c] = channels[c]->values[i];
        }
    }
}

} // namespace

PostFxTerrainMap BuildPostFxTerrainMap(const float* floorTris, int numTris) {
    if (floorTris == nullptr || numTris <= 0) {
        return {};
    }
    PostFxTerrainMap map = LayOut(FloorBounds(floorTris, numTris));
    Grid empty{ map.width, map.height, std::vector<float>((size_t)map.width * map.height, kNone) };
    Floors floors{ empty, empty, empty };
    Rasterize(map, floorTris, numTris, floors);
    std::vector<bool> covered(floors.highest.values.size());
    std::transform(floors.highest.values.begin(), floors.highest.values.end(), covered.begin(),
                   [](float y) { return !std::isnan(y); });
    for (Grid* grid : { &floors.highest, &floors.lowest, &floors.grass }) {
        FillGaps(*grid);
    }
    Grid smooth = Smoothed(floors.highest, kSmoothRadius, map.texelSize);
    Grid grass = Smoothed(floors.grass, kGrassRadius, map.texelSize);
    MarkNoFloor(grass, covered);
    const Grid* channels[] = { &floors.highest, &floors.lowest, &smooth, &grass };
    Interleave(map, channels);
    return map;
}

} // namespace Fast
