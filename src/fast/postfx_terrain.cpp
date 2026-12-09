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
// World units over which the smoothed heights are spread (about one standard deviation)
constexpr float kSmoothRadius = 160.0f;
// Box blurs that make up the smoothing; three are close to a gaussian
constexpr int kSmoothPasses = 3;

constexpr float kNone = std::numeric_limits<float>::quiet_NaN();

constexpr int kLayers = PostFxTerrainMap::kLayers;
constexpr float kStep = PostFxTerrainMap::kStep;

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

// The floors over one texel, the highest first. Floors within kStep of each other are one, as high as the highest.
// Past kLayers the lowest are left out.
struct TexelLayers {
    float y[kLayers];
    bool grass[kLayers];
    int count = 0;
};

void AddFloor(TexelLayers& t, float y, bool grass) {
    // All of them in order, this one among them
    float ys[kLayers + 1];
    bool grasses[kLayers + 1];
    int at = 0;
    while (at < t.count && t.y[at] >= y) {
        at++;
    }
    std::copy(t.y, t.y + at, ys);
    std::copy(t.grass, t.grass + at, grasses);
    ys[at] = y;
    grasses[at] = grass;
    std::copy(t.y + at, t.y + t.count, ys + at + 1);
    std::copy(t.grass + at, t.grass + t.count, grasses + at + 1);
    const int n = t.count + 1;
    t.count = 0;
    for (int i = 0; i < n && t.count < kLayers; i++) {
        if (t.count > 0 && t.y[t.count - 1] - ys[i] <= kStep) {
            continue;
        }
        t.y[t.count] = ys[i];
        t.grass[t.count++] = grasses[i];
    }
}

struct LayerGrid {
    int width;
    int height;
    std::vector<TexelLayers> texels;

    TexelLayers& At(int x, int z) {
        return texels[(size_t)z * width + x];
    }
    // Null outside the map
    const TexelLayers* Find(int x, int z) const {
        return x < 0 || z < 0 || x >= width || z >= height ? nullptr : &texels[(size_t)z * width + x];
    }
};

struct Floors {
    Grid highest;
    Grid lowest;
    LayerGrid layers;
};

void Keep(Floors& floors, int x, int z, float y, float grass) {
    float& hi = floors.highest.At(x, z);
    float& lo = floors.lowest.At(x, z);
    hi = std::isnan(hi) ? y : std::max(hi, y);
    lo = std::isnan(lo) ? y : std::min(lo, y);
    AddFloor(floors.layers.At(x, z), y, grass > 0.5f);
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

// The eight texels around one, and how far each lies, in texels. The first four come before it in a sweep along the
// rows, the last four after it.
constexpr int kNeighbors = 8;
constexpr int kNeighborX[kNeighbors] = { -1, 0, 1, -1, 1, 0, -1, 1 };
constexpr int kNeighborZ[kNeighbors] = { -1, -1, -1, 0, 0, 1, 1, 1 };
constexpr float kNeighborDistance[kNeighbors] = { 1.41421356f, 1.0f, 1.41421356f, 1.0f,
                                                  1.0f,        1.0f, 1.41421356f, 1.41421356f };

// The layer of a texel that goes on with a floor at height y, the nearest within kStep, or -1
int Continuing(const TexelLayers& t, float y) {
    int best = -1;
    for (int i = 0; i < t.count; i++) {
        float gap = std::abs(t.y[i] - y);
        if (gap <= kStep && (best < 0 || gap < std::abs(t.y[best] - y))) {
            best = i;
        }
    }
    return best;
}

enum class Ending { kNone, kLedge, kWall };

// How a floor at height y ends going into the next texel: at a ledge where a lower floor lies there, otherwise at a
// wall, where only higher floors or none lie
Ending EndingInto(const TexelLayers* next, float y) {
    if (next != nullptr && Continuing(*next, y) >= 0) {
        return Ending::kNone;
    }
    if (next != nullptr && std::any_of(next->y, next->y + next->count, [&](float other) { return other < y; })) {
        return Ending::kLedge;
    }
    return Ending::kWall;
}

// Each layer's distance in texels to its floor's nearest ledge and wall
struct EdgeDistances {
    std::vector<float> ledge;
    std::vector<float> wall;
};

// Edges lie between texels: half a step from the texel where the floor ends
void SeedEdges(const LayerGrid& grid, EdgeDistances& d) {
    for (int z = 0; z < grid.height; z++) {
        for (int x = 0; x < grid.width; x++) {
            const TexelLayers& t = *grid.Find(x, z);
            for (int i = 0; i < t.count; i++) {
                size_t node = ((size_t)z * grid.width + x) * kLayers + i;
                for (int n = 0; n < kNeighbors; n++) {
                    Ending end = EndingInto(grid.Find(x + kNeighborX[n], z + kNeighborZ[n]), t.y[i]);
                    float at = kNeighborDistance[n] * 0.5f;
                    if (end == Ending::kLedge) {
                        d.ledge[node] = std::min(d.ledge[node], at);
                    } else if (end == Ending::kWall) {
                        d.wall[node] = std::min(d.wall[node], at);
                    }
                }
            }
        }
    }
}

// Carries the distances along each floor from the neighbors already swept: the four before each texel going forward
// along the rows, the four after it going back (a chamfer distance)
void SweepEdges(const LayerGrid& grid, EdgeDistances& d, bool forward) {
    const int first = forward ? 0 : kNeighbors / 2;
    for (int k = 0; k < grid.width * grid.height; k++) {
        int texel = forward ? k : grid.width * grid.height - 1 - k;
        int x = texel % grid.width, z = texel / grid.width;
        const TexelLayers& t = grid.texels[texel];
        for (int i = 0; i < t.count; i++) {
            size_t node = (size_t)texel * kLayers + i;
            for (int n = first; n < first + kNeighbors / 2; n++) {
                int nx = x + kNeighborX[n], nz = z + kNeighborZ[n];
                const TexelLayers* next = grid.Find(nx, nz);
                int j = next != nullptr ? Continuing(*next, t.y[i]) : -1;
                if (j < 0) {
                    continue;
                }
                size_t from = ((size_t)nz * grid.width + nx) * kLayers + j;
                d.ledge[node] = std::min(d.ledge[node], d.ledge[from] + kNeighborDistance[n]);
                d.wall[node] = std::min(d.wall[node], d.wall[from] + kNeighborDistance[n]);
            }
        }
    }
}

EdgeDistances FindEdges(const LayerGrid& grid, float texelSize) {
    const float far = PostFxTerrainMap::kEdgeReach / texelSize;
    const size_t nodes = grid.texels.size() * kLayers;
    EdgeDistances d{ std::vector<float>(nodes, far), std::vector<float>(nodes, far) };
    SeedEdges(grid, d);
    // Twice each way reaches around the corners of floors that wind
    for (int pass = 0; pass < 2; pass++) {
        SweepEdges(grid, d, true);
        SweepEdges(grid, d, false);
    }
    return d;
}

uint8_t EdgeByte(float texels, float texelSize) {
    return (uint8_t)std::lround(std::clamp(texels * texelSize / PostFxTerrainMap::kEdgeReach, 0.0f, 1.0f) * 255.0f);
}

void WriteLayers(PostFxTerrainMap& map, const LayerGrid& grid, const EdgeDistances& d) {
    const size_t texels = grid.texels.size();
    map.layers.assign(texels * kLayers, PostFxTerrainMap::kNoLayer);
    map.edges.assign(texels * kLayers * PostFxTerrainMap::kEdgeChannels, 0);
    for (size_t t = 0; t < texels; t++) {
        const TexelLayers& layers = grid.texels[t];
        for (int i = 0; i < layers.count; i++) {
            size_t node = t * kLayers + i;
            map.layers[node] = layers.y[i];
            uint8_t* edge = &map.edges[node * PostFxTerrainMap::kEdgeChannels];
            edge[PostFxTerrainMap::kToLedge] = EdgeByte(d.ledge[node], map.texelSize);
            edge[PostFxTerrainMap::kToWall] = EdgeByte(d.wall[node], map.texelSize);
            edge[PostFxTerrainMap::kGrass] = layers.grass[i] ? 255 : 0;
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
    LayerGrid layers{ map.width, map.height, std::vector<TexelLayers>((size_t)map.width * map.height) };
    Floors floors{ empty, empty, std::move(layers) };
    Rasterize(map, floorTris, numTris, floors);
    WriteLayers(map, floors.layers, FindEdges(floors.layers, map.texelSize));
    for (Grid* grid : { &floors.highest, &floors.lowest }) {
        FillGaps(*grid);
    }
    Grid smooth = Smoothed(floors.highest, kSmoothRadius, map.texelSize);
    const Grid* channels[] = { &floors.highest, &floors.lowest, &smooth };
    Interleave(map, channels);
    return map;
}

} // namespace Fast
