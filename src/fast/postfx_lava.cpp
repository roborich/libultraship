#include "fast/postfx_lava.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <utility>

namespace Fast {

namespace {

// The shore map: texels at least this wide and at most this many along a side, and how far it reaches past the pools
constexpr float kMinTexel = 6.0f;
constexpr int kMaxTexels = 256;
constexpr float kShoreMargin = 80.0f;
// Shores are looked at in pieces this long, as a pool's triangles need not share whole edges
constexpr float kShorePiece = 16.0f;

// Patches of lava that light the room: at least this wide, and about this many at most
constexpr float kMinPatch = 24.0f;
constexpr float kMaxPatches = 220.0f;
// The light shines from this far off the lava, as the hot air over it glows too. Ground level with a pool, which it
// wouldn't reach otherwise, is lit by it.
constexpr float kGlowHeight = 35.0f;
// Share of its light lava throws along itself, against straight up
constexpr float kSideGlow = 0.45f;
// How far behind the lava its light is kept, for what stands in it
constexpr float kLightBehind = 30.0f;
// The range at which light falls off by its natural distance. A longer one stretches the falloff with it, or what it
// newly reached would be too dim to see.
constexpr float kNaturalRange = 500.0f;

struct Point {
    float x, z;
};

struct Segment {
    Point a, b;
};

using Triangle = std::array<Point, 3>;

float Side(const Point& a, const Point& b, const Point& p) {
    return (b.x - a.x) * (p.z - a.z) - (b.z - a.z) * (p.x - a.x);
}

bool Inside(const Triangle& t, const Point& p) {
    float s0 = Side(t[0], t[1], p), s1 = Side(t[1], t[2], p), s2 = Side(t[2], t[0], p);
    return (s0 >= 0.0f && s1 >= 0.0f && s2 >= 0.0f) || (s0 <= 0.0f && s1 <= 0.0f && s2 <= 0.0f);
}

bool InsideAny(const std::vector<Triangle>& tris, const Point& p) {
    return std::any_of(tris.begin(), tris.end(), [&](const Triangle& t) { return Inside(t, p); });
}

float DistanceSq(const Segment& s, const Point& p) {
    float dx = s.b.x - s.a.x, dz = s.b.z - s.a.z;
    float length = dx * dx + dz * dz;
    float t = length > 0.0f ? std::clamp(((p.x - s.a.x) * dx + (p.z - s.a.z) * dz) / length, 0.0f, 1.0f) : 0.0f;
    float ox = s.a.x + dx * t - p.x, oz = s.a.z + dz * t - p.z;
    return ox * ox + oz * oz;
}

std::vector<Triangle> FlatTriangles(const std::vector<float>& tris) {
    std::vector<Triangle> flat(tris.size() / 9);
    for (size_t i = 0; i < flat.size(); i++) {
        for (size_t k = 0; k < 3; k++) {
            flat[i][k] = { tris[i * 9 + k * 3], tris[i * 9 + k * 3 + 2] };
        }
    }
    return flat;
}

// The pieces of an edge with lava on one side only
void AddShorePieces(const std::vector<Triangle>& tris, const Segment& edge, std::vector<Segment>& out) {
    float dx = edge.b.x - edge.a.x, dz = edge.b.z - edge.a.z;
    float length = std::hypot(dx, dz);
    if (length <= 0.0f) {
        return;
    }
    int pieces = std::max((int)std::ceil(length / kShorePiece), 1);
    auto at = [&](float t) { return Point{ edge.a.x + dx * t, edge.a.z + dz * t }; };
    for (int i = 0; i < pieces; i++) {
        Point middle = at((i + 0.5f) / pieces);
        float nx = -dz / length, nz = dx / length;
        bool bothSides =
            InsideAny(tris, { middle.x + nx, middle.z + nz }) && InsideAny(tris, { middle.x - nx, middle.z - nz });
        if (!bothSides) {
            out.push_back({ at((float)i / pieces), at((i + 1.0f) / pieces) });
        }
    }
}

std::vector<Segment> FindShore(const std::vector<Triangle>& tris) {
    // Edges two triangles share lie within a pool
    std::map<std::array<float, 4>, int> uses;
    auto key = [](const Point& a, const Point& b) {
        bool ordered = std::pair(a.x, a.z) < std::pair(b.x, b.z);
        return ordered ? std::array{ a.x, a.z, b.x, b.z } : std::array{ b.x, b.z, a.x, a.z };
    };
    for (const Triangle& t : tris) {
        for (int k = 0; k < 3; k++) {
            uses[key(t[k], t[(k + 1) % 3])]++;
        }
    }
    std::vector<Segment> shore;
    for (const auto& [edge, count] : uses) {
        if (count == 1) {
            AddShorePieces(tris, { { edge[0], edge[1] }, { edge[2], edge[3] } }, shore);
        }
    }
    return shore;
}

struct Bounds {
    Point min = { 1e30f, 1e30f };
    Point max = { -1e30f, -1e30f };
};

Bounds BoundsOf(const std::vector<Triangle>& tris) {
    Bounds b;
    for (const Triangle& t : tris) {
        for (const Point& p : t) {
            b.min = { std::min(b.min.x, p.x), std::min(b.min.z, p.z) };
            b.max = { std::max(b.max.x, p.x), std::max(b.max.z, p.z) };
        }
    }
    return b;
}

float ShoreDistance(const std::vector<Triangle>& tris, const std::vector<Segment>& shore, const Point& p) {
    float nearest = 1e12f;
    for (const Segment& s : shore) {
        nearest = std::min(nearest, DistanceSq(s, p));
    }
    float distance = std::sqrt(nearest);
    return InsideAny(tris, p) ? distance : -distance;
}

void MapShore(const std::vector<Triangle>& tris, const Bounds& bounds, PostFxLavaMap& map) {
    const std::vector<Segment> shore = FindShore(tris);
    const float sizeX = bounds.max.x - bounds.min.x + 2.0f * kShoreMargin;
    const float sizeZ = bounds.max.z - bounds.min.z + 2.0f * kShoreMargin;
    const float texel = std::max(kMinTexel, std::max(sizeX, sizeZ) / kMaxTexels);
    map.shoreWidth = std::min((int)std::ceil(sizeX / texel), kMaxTexels);
    map.shoreHeight = std::min((int)std::ceil(sizeZ / texel), kMaxTexels);
    const Point corner = { bounds.min.x - kShoreMargin, bounds.min.z - kShoreMargin };
    map.shoreRect[0] = corner.x;
    map.shoreRect[1] = corner.z;
    map.shoreRect[2] = 1.0f / (map.shoreWidth * texel);
    map.shoreRect[3] = 1.0f / (map.shoreHeight * texel);
    map.shore.reserve((size_t)map.shoreWidth * map.shoreHeight);
    for (int z = 0; z < map.shoreHeight; z++) {
        for (int x = 0; x < map.shoreWidth; x++) {
            map.shore.push_back(
                ShoreDistance(tris, shore, { corner.x + (x + 0.5f) * texel, corner.z + (z + 0.5f) * texel }));
        }
    }
}

struct Patches {
    std::vector<Point> middles;
    float area;
};

float AreaOf(const std::vector<Triangle>& tris) {
    float area = 0.0f;
    for (const Triangle& t : tris) {
        area += std::abs(Side(t[0], t[1], t[2])) * 0.5f;
    }
    return area;
}

Patches SplitIntoPatches(const std::vector<Triangle>& tris, const Bounds& bounds) {
    const float area = AreaOf(tris);
    const float size = std::max(kMinPatch, std::sqrt(area / kMaxPatches));
    Patches patches;
    for (float z = bounds.min.z + size * 0.5f; z < bounds.max.z; z += size) {
        for (float x = bounds.min.x + size * 0.5f; x < bounds.max.x; x += size) {
            if (InsideAny(tris, { x, z })) {
                patches.middles.push_back({ x, z });
            }
        }
    }
    if (patches.middles.empty()) {
        patches.middles.push_back({ (bounds.min.x + bounds.max.x) * 0.5f, (bounds.min.z + bounds.max.z) * 0.5f });
    }
    // They light as much as the pools do, however the grid fell on them
    patches.area = area / patches.middles.size();
    return patches;
}

// The light of every patch at a point this high over the lava, as PostFxLavaMap::light holds it
std::array<float, 4> LightAt(const Patches& patches, float facing, float range, float x, float above, float z) {
    constexpr float kPi = 3.14159265f;
    const float up = above - kGlowHeight;
    const float falloff = kPi * kNaturalRange / range;
    std::array<float, 4> total{};
    for (const Point& patch : patches.middles) {
        float dx = patch.x - x, dz = patch.z - z;
        float distSq = dx * dx + up * up + dz * dz;
        float ease = 1.0f - distSq / (range * range);
        if (ease <= 0.0f) {
            continue;
        }
        float inverse = 1.0f / std::sqrt(distSq + 1.0f);
        float straight = std::max(up * inverse, 0.0f);
        // Softened by the patch's own size, which a point right over it would otherwise see as endlessly bright
        float light = patches.area * (kSideGlow + (1.0f - kSideGlow) * straight) / (falloff * distSq + patches.area) *
                      ease * ease;
        total[0] += dx * inverse * light;
        total[1] -= up * inverse * light * facing;
        total[2] += dz * inverse * light;
        total[3] += light;
    }
    return total;
}

void MapLight(const std::vector<Triangle>& tris, const Bounds& bounds, float range, PostFxLavaMap& map) {
    const Patches patches = SplitIntoPatches(tris, bounds);
    const float ends[2] = { map.y - kLightBehind * map.facing, map.y + range * map.facing };
    const float min[3] = { bounds.min.x - range, std::min(ends[0], ends[1]), bounds.min.z - range };
    const float max[3] = { bounds.max.x + range, std::max(ends[0], ends[1]), bounds.max.z + range };
    std::copy(min, min + 3, map.lightMin);
    std::copy(max, max + 3, map.lightMax);
    constexpr int kWidth = PostFxLavaMap::kLightWidth, kHeight = PostFxLavaMap::kLightHeight;
    auto at = [&](int axis, int i, int count) { return min[axis] + (max[axis] - min[axis]) * (i + 0.5f) / count; };
    map.light.reserve((size_t)kWidth * kHeight * kWidth * 4);
    for (int z = 0; z < kWidth; z++) {
        for (int y = 0; y < kHeight; y++) {
            float above = (at(1, y, kHeight) - map.y) * map.facing;
            for (int x = 0; x < kWidth; x++) {
                std::array<float, 4> light =
                    LightAt(patches, map.facing, range, at(0, x, kWidth), above, at(2, z, kWidth));
                map.light.insert(map.light.end(), light.begin(), light.end());
            }
        }
    }
}

float Fract(float x) {
    return x - std::floor(x);
}

// As in kNoise
std::array<float, 4> Hash4(float x, float y) {
    std::array<float, 4> p = { Fract(x * 0.1031f), Fract(y * 0.1030f), Fract(x * 0.0973f), Fract(y * 0.1099f) };
    float add = p[0] * (p[3] + 33.33f) + p[1] * (p[2] + 33.33f) + p[2] * (p[0] + 33.33f) + p[3] * (p[1] + 33.33f);
    for (float& v : p) {
        v += add;
    }
    return { Fract((p[0] + p[1]) * p[2]), Fract((p[0] + p[2]) * p[1]), Fract((p[1] + p[2]) * p[3]),
             Fract((p[2] + p[3]) * p[0]) };
}

int Wrap(int i, int size) {
    return ((i % size) + size) % size;
}

std::vector<float> CellValues() {
    constexpr int kCells = PostFxLavaPattern::kCells;
    auto signedCell = [](int i) { return (float)(i < kCells / 2 ? i : i - kCells); };
    std::vector<float> values;
    values.reserve((size_t)kCells * kCells * 4);
    for (int y = 0; y < kCells; y++) {
        for (int x = 0; x < kCells; x++) {
            std::array<float, 4> h = Hash4(signedCell(x), signedCell(y));
            values.insert(values.end(), h.begin(), h.end());
        }
    }
    return values;
}

// The point a chip lies around, near the middle of its cell
Point ChipPoint(int x, int y) {
    constexpr int kChips = PostFxLavaPattern::kChips;
    constexpr float kTurn = 2.0f * 3.14159265f;
    std::array<float, 4> h = Hash4((float)Wrap(x, kChips), (float)Wrap(y, kChips));
    return { x + 0.5f + 0.36f * std::sin(kTurn * h[0]), y + 0.5f + 0.36f * std::sin(kTurn * h[1]) };
}

float ChipEdge(const Point& p) {
    std::array<Point, 25> around; // From p to each
    for (int i = 0; i < 25; i++) {
        Point chip = ChipPoint((int)std::floor(p.x) + i % 5 - 2, (int)std::floor(p.z) + i / 5 - 2);
        around[i] = { chip.x - p.x, chip.z - p.z };
    }
    Point own = *std::min_element(around.begin(), around.end(), [](const Point& a, const Point& b) {
        return std::hypot(a.x, a.z) < std::hypot(b.x, b.z);
    });
    float edge = 8.0f;
    for (const Point& other : around) {
        float dx = other.x - own.x, dz = other.z - own.z;
        float between = std::hypot(dx, dz);
        if (between > 0.01f) {
            edge = std::min(edge, ((own.x + other.x) * dx + (own.z + other.z) * dz) * 0.5f / between);
        }
    }
    return edge;
}

std::vector<uint8_t> ChipEdges() {
    constexpr int kTexels = PostFxLavaPattern::kChipTexels;
    constexpr float kTexel = (float)PostFxLavaPattern::kChips / kTexels;
    std::vector<uint8_t> edges;
    edges.reserve((size_t)kTexels * kTexels);
    for (int y = 0; y < kTexels; y++) {
        for (int x = 0; x < kTexels; x++) {
            float edge = ChipEdge({ (x + 0.5f) * kTexel, (y + 0.5f) * kTexel });
            edges.push_back((uint8_t)std::lround(std::clamp(edge, 0.0f, 1.0f) * 255.0f));
        }
    }
    return edges;
}

} // namespace

PostFxLavaPattern BuildPostFxLavaPattern() {
    return { CellValues(), ChipEdges() };
}

PostFxLavaMap BuildPostFxLavaMap(const std::vector<float>& tris, float facing, float range) {
    PostFxLavaMap map;
    const std::vector<Triangle> flat = FlatTriangles(tris);
    if (flat.empty()) {
        return map;
    }
    map.y = tris[1];
    map.facing = facing;
    const Bounds bounds = BoundsOf(flat);
    MapShore(flat, bounds, map);
    MapLight(flat, bounds, std::max(range, 1.0f), map);
    return map;
}

} // namespace Fast
