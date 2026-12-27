#include "fast/postfx_fountain.h"

#include <algorithm>
#include <cmath>

namespace Fast {

namespace {

constexpr float kPi = 3.14159265f;
constexpr int kSectors = 20;       // Around the fountain
constexpr int kRows = 8;           // Down it
constexpr float kInset = 0.94f;    // Of the sheet's own foot, where the bell lands, just within the pool's rim
constexpr float kBelowFoot = 3.0f; // World units the bell runs on past its foot, so no gap shows over the pool
constexpr float kJetFoot = 0.09f;  // The jet's radius where it rises, of the bell's
constexpr float kJetHead = 0.2f;   // ...and at the top, where it opens into the bell
constexpr float kFineness = 1.7f;  // How much finer its strands are than a waterfall's

float Distance(const float* a, const float center[2]) {
    return std::hypot(a[0] - center[0], a[2] - center[1]);
}

// How near a center an edge comes seen from above, and the angle it takes up around it
void AroundCenter(const float* a, const float* b, const float center[2], float& distance, float& angle) {
    const float ax = a[0] - center[0], az = a[2] - center[1], bx = b[0] - center[0], bz = b[2] - center[1];
    const float cross = ax * bz - az * bx;
    distance = std::fabs(cross) / std::max(std::hypot(bx - ax, bz - az), 1e-3f);
    angle = std::fabs(std::atan2(cross, ax * bx + az * bz));
}

// A surface around the fountain's middle: how far out and how high it is, and how far its water has fallen, at a share
// of the way down
struct Ring {
    float radius, y, fallen;
};

// Thrown out from the peak, the water falls faster the farther out it is
Ring BellAt(const PostFxFountain& f, float share) {
    const float fallen = (f.top - f.foot + kBelowFoot) * share * share;
    return { f.radius * share, f.top - fallen, fallen };
}

// Rises to where the bell is as wide as it. Water rising slows as falling water gains speed, so its distance below the
// peak counts as fallen.
Ring JetAt(const PostFxFountain& f, float share) {
    const Ring head = BellAt(f, kJetHead);
    const float fallen = head.fallen + (f.top - f.foot + kBelowFoot - head.fallen) * share;
    return { f.radius * (kJetHead + (kJetFoot - kJetHead) * std::sqrt(share)), f.top - fallen, fallen };
}

struct Surface {
    Ring (*at)(const PostFxFountain&, float);
    float girth; // How wide it counts as for laying its strands out, of the bell's foot
};
constexpr Surface kBell = { BellAt, 1.0f };
constexpr Surface kJet = { JetAt, 0.3f };

// angle: 0 to 2 pi around it
PostFxFallVertex VertexAt(const PostFxFountain& f, const Surface& surface, float angle, float share) {
    constexpr float kStep = 0.02f;
    const Ring ring = surface.at(f, share);
    const Ring above = surface.at(f, std::max(share - kStep, 0.0f)),
               below = surface.at(f, std::min(share + kStep, 1.0f));
    // Straight out from the way it runs down
    const float down = above.y - below.y, out = below.radius - above.radius;
    const float length = std::max(std::hypot(down, out), 1e-4f);
    const float x = std::cos(angle), z = std::sin(angle);
    PostFxFallVertex v = {};
    v.world[0] = f.center[0] + x * ring.radius;
    v.world[1] = ring.y;
    v.world[2] = f.center[1] + z * ring.radius;
    v.along = ring.fallen;
    // Up one side and back down the other, so the texture meets itself all around
    v.across = (kPi - std::fabs(angle - kPi)) * f.radius * surface.girth * kFineness;
    v.share = 0.5f; // It has no sides
    v.width = 2.0f * kPi * f.radius;
    v.toFoot = surface.at(f, 1.0f).fallen - ring.fallen;
    v.out[0] = x * down / length;
    v.out[1] = out / length;
    v.out[2] = z * down / length;
    v.shown = 1.0f;
    return v;
}

// A surface's vertices, kRows + 1 down each of kSectors + 1 lines, the last where the first is
std::vector<PostFxFallVertex> GridOf(const PostFxFountain& f, const Surface& surface) {
    std::vector<PostFxFallVertex> grid;
    grid.reserve((kSectors + 1) * (kRows + 1));
    for (int line = 0; line <= kSectors; line++) {
        for (int row = 0; row <= kRows; row++) {
            grid.push_back(VertexAt(f, surface, 2.0f * kPi * line / kSectors, (float)row / kRows));
        }
    }
    return grid;
}

// Half of the way around a surface: the sectors facing the eye, or those facing away
void AddHalf(const PostFxFountain& f, const std::vector<PostFxFallVertex>& grid, const float eye[3], bool facing,
             std::vector<PostFxFallVertex>& verts) {
    const float toEye = std::atan2(eye[2] - f.center[1], eye[0] - f.center[0]);
    for (int sector = 0; sector < kSectors; sector++) {
        const float middle = 2.0f * kPi * (sector + 0.5f) / kSectors;
        if ((std::cos(middle - toEye) > 0.0f) != facing) {
            continue;
        }
        const PostFxFallVertex* a = &grid[sector * (kRows + 1)];
        const PostFxFallVertex* b = a + kRows + 1;
        for (int row = 0; row < kRows; row++) {
            verts.insert(verts.end(), { a[row], a[row + 1], b[row + 1], a[row], b[row + 1], b[row] });
        }
    }
}

} // namespace

bool PostFxFountainOf(const std::vector<PostFxFallCorner>& corners, PostFxFountain& fountain) {
    constexpr float kNarrow = 0.15f; // Of its foot's width, how wide its peak may be
    constexpr float kAllAround = kPi * 1.95f;
    constexpr float kNearFoot = 0.1f; // Of its height
    const auto [low, high] =
        std::minmax_element(corners.begin(), corners.end(), [](const PostFxFallCorner& a, const PostFxFallCorner& b) {
            return a.world[1] < b.world[1];
        });
    const float foot = low->world[1], top = high->world[1], margin = (top - foot) * kNearFoot;
    PostFxFountain found = { { high->world[0], high->world[2] }, top, foot, 1e9f };
    float peak = 0.0f, around = 0.0f;
    for (size_t i = 0; i + 2 < corners.size(); i += 3) {
        for (int c = 0; c < 3; c++) {
            const float *a = corners[i + c].world, *b = corners[i + (c + 1) % 3].world;
            if (a[1] > top - margin) {
                peak = std::max(peak, Distance(a, found.center));
            }
            if (a[1] < foot + margin && b[1] < foot + margin) {
                float distance, angle;
                AroundCenter(a, b, found.center, distance, angle);
                found.radius = std::min(found.radius, distance);
                around += angle;
            }
        }
    }
    if (around < kAllAround || peak > found.radius * kNarrow) {
        return false;
    }
    found.radius *= kInset;
    fountain = found;
    return true;
}

bool PostFxInsideFountain(const PostFxFountain& f, const float* const world[3]) {
    constexpr float kOverFoot = 2.0f; // What rises no higher is the pool
    float top = f.foot;
    for (int i = 0; i < 3; i++) {
        if (Distance(world[i], f.center) > f.radius || world[i][1] > f.top) {
            return false;
        }
        top = std::max(top, world[i][1]);
    }
    return top > f.foot + kOverFoot;
}

void PostFxAddFountain(const PostFxFountain& f, const float eye[3], std::vector<PostFxFallVertex>& verts,
                       std::vector<PostFxFallBatch>& batches) {
    const std::vector<PostFxFallVertex> bell = GridOf(f, kBell), jet = GridOf(f, kJet);
    auto add = [&](const std::vector<PostFxFallVertex>& grid, bool facing, PostFxFallKind kind) {
        const size_t first = verts.size();
        AddHalf(f, grid, eye, facing, verts);
        batches.push_back({ first, verts.size() - first, kind });
    };
    add(bell, false, PostFxFallKind::Bell);
    add(jet, false, PostFxFallKind::Jet);
    add(jet, true, PostFxFallKind::Jet);
    add(bell, true, PostFxFallKind::Bell);
}

PostFxFallImpact PostFxFountainImpact(const PostFxFountain& f) {
    PostFxFallImpact impact = {};
    impact.line[0] = impact.line[2] = f.center[0];
    impact.line[1] = impact.line[3] = f.center[1];
    impact.y = f.foot;
    impact.drop = f.top - f.foot;
    impact.reach = impact.round = f.radius;
    return impact;
}

} // namespace Fast
