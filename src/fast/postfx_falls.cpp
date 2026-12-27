#include "fast/postfx_falls.h"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace Fast {

namespace {

// Rapids lie at most this far over their water box's surface, and falls that end this close above one land in it
constexpr float kRapidsHeight = 45.0f;
// A fall that lands in water runs on this far below its surface, so no gap shows between them from above
constexpr float kFootDepth = 3.0f;
// Triangles this level lie flat
constexpr float kFlat = 4.0f;
// Corners this close are the same one
constexpr float kSamePoint = 1.0f;
constexpr float kSameTexel = 0.5f;
// Lower steps than this churn and mist nothing
constexpr float kMinDrop = 20.0f;
// A fall whose foot lies less far out from its top than this falls straight down
constexpr float kLeans = 5.0f;
// Water that falls less far than this spills over a step
constexpr float kSpillDrop = 100.0f;
// World units before the edge water runs over that it whitens
constexpr float kLipReach = 85.0f;
// Seconds a fall that isn't drawn any more still churns the water for: a room's may only be out of view, an actor's may
// be gone (frozen)
constexpr double kRoomFallSeconds = 5.0;
constexpr double kActorFallSeconds = 0.5;
// The game leaves out what lies behind the camera, while what a room's fall churns and wets may reach past it: within
// this far of the eye, or its churn's reach, the fall is kept
constexpr float kKeptNear = 1000.0f;
constexpr double kLongestFrame = 0.1; // Seconds a stall counts for at most

using Vec = PostFxFallCapture::Vec;

Vec Between(const float a[3], const float b[3]) {
    return { b[0] - a[0], b[1] - a[1], b[2] - a[2] };
}

float Length(const Vec& v) {
    return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
}

Vec Cross(const Vec& a, const Vec& b) {
    return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x };
}

// A triangle's normal, as long as twice its area
Vec NormalOf(const float* const world[3]) {
    return Cross(Between(world[0], world[1]), Between(world[0], world[2]));
}

// Whether x and z lie within a triangle seen from above
bool InsideXZ(const std::array<float, 9>& t, float x, float z) {
    bool left = false, right = false;
    for (int i = 0; i < 9; i += 3) {
        const int j = (i + 3) % 9;
        const float side = (t[j] - t[i]) * (z - t[i + 2]) - (t[j + 2] - t[i + 2]) * (x - t[i]);
        left = left || side > 0.0f;
        right = right || side < 0.0f;
    }
    return !(left && right);
}

float DistanceXZ(const float a[2], const float b[2]) {
    return std::hypot(a[0] - b[0], a[1] - b[1]);
}

// How a triangle's texture lies on it: the world vector one texel along u and along v spans, and its area
struct TexelSpan {
    Vec u, v;
    float area;
    bool valid;
};

// How far a triangle's second and third corners lie from its first on its texture: (a, b) and (c, d) texels
struct TexelEdges {
    float a, b, c, d;
    // Negative where the texture reads mirrored from the side the triangle is wound to face
    float Det() const {
        return a * d - b * c;
    }
};

TexelEdges TexelEdgesOf(const PostFxFallCorner tri[3]) {
    return { tri[1].texel[0] - tri[0].texel[0], tri[1].texel[1] - tri[0].texel[1], tri[2].texel[0] - tri[0].texel[0],
             tri[2].texel[1] - tri[0].texel[1] };
}

TexelSpan SpanOf(const PostFxFallCorner tri[3]) {
    const Vec e1 = Between(tri[0].world, tri[1].world), e2 = Between(tri[0].world, tri[2].world);
    const TexelEdges t = TexelEdgesOf(tri);
    const float det = t.Det();
    TexelSpan span = { {}, {}, Length(Cross(e1, e2)) * 0.5f, std::fabs(det) > 1e-6f };
    if (span.valid) {
        auto along = [&](float s, float u) {
            return Vec{ s * e1.x + u * e2.x, s * e1.y + u * e2.y, s * e1.z + u * e2.z };
        };
        span.u = along(t.d / det, -t.b / det);
        span.v = along(-t.c / det, t.a / det);
    }
    return span;
}

// A triangle's normal, on the side its texture reads the right way around from, which is the same all along a strip
Vec TextureSide(const PostFxFallCorner tri[3]) {
    const float* const world[3] = { tri[0].world, tri[1].world, tri[2].world };
    const Vec n = NormalOf(world);
    return TexelEdgesOf(tri).Det() < 0.0f ? Vec{ -n.x, -n.y, -n.z } : n;
}

bool SamePoint(const PostFxFallCorner& a, const PostFxFallCorner& b) {
    return Length(Between(a.world, b.world)) < kSamePoint;
}

bool SameTexel(const PostFxFallCorner& a, const PostFxFallCorner& b) {
    return std::fabs(a.texel[0] - b.texel[0]) < kSameTexel && std::fabs(a.texel[1] - b.texel[1]) < kSameTexel;
}

int RootOf(std::vector<int>& parent, int i) {
    while (parent[i] != i) {
        i = parent[i] = parent[parent[i]];
    }
    return i;
}

// Each triangle's group, named after its first triangle: those joined, directly or through others, by corners `same`
// calls alike
template <typename Tris, typename Same> std::vector<int> GroupTris(const Tris& tris, Same same) {
    const int count = (int)tris.size();
    std::vector<int> parent(count);
    std::iota(parent.begin(), parent.end(), 0);
    for (int i = 0; i < count; i++) {
        for (int j = i + 1; j < count; j++) {
            bool joined = false;
            for (int k = 0; k < 9 && !joined; k++) {
                joined = same(tris[i].corners[k / 3], tris[j].corners[k % 3]);
            }
            if (joined) {
                int a = RootOf(parent, i), b = RootOf(parent, j);
                parent[std::max(a, b)] = std::min(a, b);
            }
        }
    }
    for (int i = 0; i < count; i++) {
        parent[i] = RootOf(parent, i);
    }
    return parent;
}

// Where a triangle crosses the height y, as x and z of the two ends of a line; false where it doesn't
bool CrossingAt(const float* const world[3], float y, float out[2][2]) {
    int found = 0;
    for (int i = 0; i < 3 && found < 2; i++) {
        const float *a = world[i], *b = world[(i + 1) % 3];
        if ((a[1] > y) == (b[1] > y)) {
            continue;
        }
        float t = (y - a[1]) / (b[1] - a[1]);
        out[found][0] = a[0] + (b[0] - a[0]) * t;
        out[found][1] = a[2] + (b[2] - a[2]) * t;
        found++;
    }
    return found == 2 && DistanceXZ(out[0], out[1]) > kSamePoint;
}

struct Line {
    float ends[2][2];
};

// Joins a line that carries straight on from another into it. Of two that lie over each other the longer stays.
bool JoinLines(Line& a, const Line& b) {
    constexpr float kStraight = 0.97f;
    float la = DistanceXZ(a.ends[0], a.ends[1]), lb = DistanceXZ(b.ends[0], b.ends[1]);
    float dot = ((a.ends[1][0] - a.ends[0][0]) * (b.ends[1][0] - b.ends[0][0]) +
                 (a.ends[1][1] - a.ends[0][1]) * (b.ends[1][1] - b.ends[0][1])) /
                (la * lb);
    if (std::fabs(dot) < kStraight) {
        return false;
    }
    for (int i = 0; i < 2; i++) {
        for (int j = 0; j < 2; j++) {
            if (DistanceXZ(a.ends[i], b.ends[j]) < kSamePoint * 2.0f) {
                const bool startsAlike = i == j;
                const bool overlap = startsAlike == (dot > 0.0f);
                if (!overlap) {
                    std::copy(b.ends[1 - j], b.ends[1 - j] + 2, a.ends[i]);
                } else if (lb > la) {
                    a = b;
                }
                return true;
            }
        }
    }
    return false;
}

void AddLine(std::vector<Line>& lines, Line line) {
    for (size_t i = 0; i < lines.size(); i++) {
        if (JoinLines(line, lines[i])) {
            lines.erase(lines.begin() + i);
            i = (size_t)-1; // The longer line may now meet others
        }
    }
    lines.push_back(line);
}

// How far the water churns around where a fall lands: farther the higher it falls and the wider it is
float ChurnReach(float drop, float width) {
    const float least =
        std::clamp(width * 0.25f, 50.0f, 120.0f); // Wide water churns even where it spills over a low step
    return std::clamp(drop * 0.6f * std::clamp(std::sqrt(width / 250.0f), 0.4f, 1.1f), least, 750.0f);
}

// The unit vector straight across from a line, on the side `lean` points to
void AcrossFrom(const Line& line, const float lean[2], float out[2]) {
    const float x = line.ends[1][0] - line.ends[0][0], z = line.ends[1][1] - line.ends[0][1];
    const float side = lean[1] * x - lean[0] * z < 0.0f ? -1.0f : 1.0f;
    const float length = std::max(std::hypot(x, z), 1e-3f) * side;
    out[0] = -z / length;
    out[1] = x / length;
}

// Where a fall lands
struct Landing {
    std::vector<Line> lines; // Where its triangles cross the height of its foot
    float width = 0.0f;      // World units of them in all
    float out[2] = {};       // From the middle of its top to the middle of its foot, x and z
    bool found = false;
};

Landing LandingOf(const std::vector<PostFxFallVertex>& verts, const std::vector<int>& falls, int fall,
                  const PostFxFallCapture::Foot& foot) {
    Landing landing;
    float top[3] = {}, bottom[3] = {}; // x, z and how many
    const float topY = foot.highest->world[1];
    for (size_t i = fall; i < falls.size(); i++) {
        if (falls[i] != fall) {
            continue;
        }
        const float* world[3] = { verts[i * 3].world, verts[i * 3 + 1].world, verts[i * 3 + 2].world };
        Line line;
        if (CrossingAt(world, foot.y + 1.0f, line.ends)) {
            for (const float* end : line.ends) {
                bottom[0] += end[0], bottom[1] += end[1], bottom[2] += 1.0f;
            }
            AddLine(landing.lines, line);
        }
        for (const float* w : world) {
            if (w[1] > topY - foot.drop * 0.1f) {
                top[0] += w[0], top[1] += w[2], top[2] += 1.0f;
            }
        }
    }
    for (const Line& line : landing.lines) {
        landing.width += DistanceXZ(line.ends[0], line.ends[1]);
    }
    landing.found = !landing.lines.empty() && top[2] > 0.0f;
    if (landing.found) {
        landing.out[0] = bottom[0] / bottom[2] - top[0] / top[2];
        landing.out[1] = bottom[1] / bottom[2] - top[1] / top[2];
    }
    return landing;
}

// What one of a fall's lines churns, mists and wets. lean: how far out the fall leans, 0 for one that hangs straight.
PostFxFallImpact ImpactOn(const Line& line, const PostFxFallCapture::Foot& foot, const Landing& landing, float lean) {
    PostFxFallImpact impact = {};
    std::copy(&line.ends[0][0], &line.ends[0][0] + 4, impact.line);
    impact.y = foot.y;
    impact.lean = lean;
    impact.drop = foot.drop;
    impact.reach = ChurnReach(foot.drop, landing.width);
    impact.inWater = foot.inWater;
    const float* facing = foot.highest->out;
    if (lean > kLeans) {
        AcrossFrom(line, landing.out, impact.out);
    } else if (std::hypot(facing[0], facing[2]) > 0.9f) {
        const float outward[2] = { facing[0], facing[2] };
        AcrossFrom(line, outward, impact.out);
    }
    return impact;
}

} // namespace

float PostFxDistanceToImpact(const PostFxFallImpact& impact, const float point[3]) {
    const float ax = impact.line[0], az = impact.line[1], bx = impact.line[2] - ax, bz = impact.line[3] - az;
    const float len2 = std::max(bx * bx + bz * bz, 1e-3f);
    const float t = std::clamp(((point[0] - ax) * bx + (point[2] - az) * bz) / len2, 0.0f, 1.0f);
    const float dx = point[0] - ax - bx * t, dy = point[1] - impact.y, dz = point[2] - az - bz * t;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

void PostFxFallCapture::BeginWorld(const PostFxParams& params, const float eye[3], bool drawable) {
    mOn = drawable;
    mWaterOn = PostFxWantsWater(params);
    mUnderwater = params.underwater.on;
    AdvanceClock();
    if (params.floorsVersion != mFloorsVersion || !mOn) {
        mRapids.clear();
        mFountains.clear();
        mImpacts.clear();
        mImpactAges.clear();
        mFloorsVersion = params.floorsVersion;
    }
    mNumPlanes = std::clamp(params.numWaterPlanes, 0, POSTFX_MAX_WATER_PLANES);
    std::copy(params.waterPlanes, params.waterPlanes + mNumPlanes, mPlanes);
    std::copy(eye, eye + 3, mEye);
    UpdateTextures(params);
    ForgetOldImpacts(eye);
    ClearRun();
}

void PostFxFallCapture::EndWorld() {
    mOn = false;
    mWaterOn = false;
}

// The game keeps its list where it is, so it is only read again when the game hands over another
void PostFxFallCapture::UpdateTextures(const PostFxParams& params) {
    if (params.fallTextures == mTextureList && params.numFallTextures == mTextureCount) {
        return;
    }
    mTextureList = params.fallTextures;
    mTextureCount = params.numFallTextures;
    mTextures.clear();
    for (int32_t i = 0; mTextureList != nullptr && i < mTextureCount; i++) {
        mTextures.emplace(mTextureList[i]);
    }
}

void PostFxFallCapture::AdvanceClock() {
    const auto now = std::chrono::steady_clock::now();
    mClock += std::min(std::chrono::duration<double>(now - mClockAt).count(), kLongestFrame);
    mClockAt = now;
}

void PostFxFallCapture::ForgetOldImpacts(const float eye[3]) {
    for (size_t i = mImpacts.size(); i-- > 0;) {
        const bool room = mImpactAges[i].room;
        const bool near = room && PostFxDistanceToImpact(mImpacts[i], eye) < std::max(kKeptNear, mImpacts[i].reach);
        if (!near && mClock - mImpactAges[i].seen > (room ? kRoomFallSeconds : kActorFallSeconds)) {
            mImpacts.erase(mImpacts.begin() + i);
            mImpactAges.erase(mImpactAges.begin() + i);
        }
    }
}

// The water box over whose rectangle (x, z) lies, with its surface between two heights
const PostFxWaterPlane* PostFxFallCapture::PlaneUnder(float x, float z, float lowest, float highest) const {
    for (int i = 0; i < mNumPlanes; i++) {
        const PostFxWaterPlane& p = mPlanes[i];
        if (p.y >= lowest && p.y <= highest && x >= p.minX && x <= p.maxX && z >= p.minZ && z <= p.maxZ) {
            return &p;
        }
    }
    return nullptr;
}

void PostFxFallCapture::NoteRapids(const PostFxFallCorner tri[3]) {
    std::array<float, 9> corners;
    for (int i = 0; i < 9; i++) {
        corners[i] = tri[i / 3].world[i % 3];
    }
    if (std::find(mRapids.begin(), mRapids.end(), corners) == mRapids.end()) {
        mRapids.push_back(corners);
    }
}

// Whether water lies at a point: rapids where any lie that high, else a water box
bool PostFxFallCapture::WaterAt(float x, float y, float z) const {
    bool rapids = false;
    for (const std::array<float, 9>& t : mRapids) {
        if (std::fabs(t[1] - y) > kFlat) {
            continue;
        }
        rapids = true;
        if (InsideXZ(t, x, z)) {
            return true;
        }
    }
    return !rapids && PlaneUnder(x, z, y - kFlat, y + kFlat) != nullptr;
}

// For a steep triangle that hangs at the edge of the water whose surface its top lies at, the side of it without that
// water: 1 where its normal points, -1 behind it. 0 for one with water on both sides or neither.
float PostFxFallCapture::DrySide(const float* const world[3]) const {
    constexpr float kBeside = 30.0f;
    const Vec n = NormalOf(world);
    const float scale = kBeside / std::max(std::hypot(n.x, n.z), 1e-3f);
    const float x = (world[0][0] + world[1][0] + world[2][0]) / 3.0f;
    const float z = (world[0][2] + world[1][2] + world[2][2]) / 3.0f;
    const float top = std::max({ world[0][1], world[1][1], world[2][1] });
    auto water = [&](float side) { return WaterAt(x + n.x * scale * side, top, z + n.z * scale * side); };
    return (water(-1.0f) ? 1.0f : 0.0f) - (water(1.0f) ? 1.0f : 0.0f);
}

bool PostFxFallCapture::Add(const PostFxFallCorner tri[3], bool room) {
    float x = (tri[0].world[0] + tri[1].world[0] + tri[2].world[0]) / 3.0f;
    float z = (tri[0].world[2] + tri[1].world[2] + tri[2].world[2]) / 3.0f;
    float top = std::max({ tri[0].world[1], tri[1].world[1], tri[2].world[1] });
    const float bottom = std::min({ tri[0].world[1], tri[1].world[1], tri[2].world[1] });
    if (top - bottom < kFlat && PlaneUnder(x, z, top - kRapidsHeight, 1e9f) != nullptr) {
        if (room) {
            NoteRapids(tri);
        }
        return false;
    }
    // Under the water, which hides it, unless it is the lip rapids run over at the water's edge
    const float* const world[3] = { tri[0].world, tri[1].world, tri[2].world };
    if (PlaneUnder(x, z, top - kFlat, 1e9f) != nullptr && DrySide(world) == 0.0f) {
        return mWaterOn;
    }
    mTris.push_back({ { tri[0], tri[1], tri[2] }, room });
    return true;
}

bool PostFxFallCapture::InsideFountain(const float* const world[3]) const {
    return std::any_of(mFountains.begin(), mFountains.end(),
                       [&](const PostFxFountain& f) { return PostFxInsideFountain(f, world); });
}

// The texture's lines across a strip that corners lie on, down the fall, and the world units from the first to each.
// Between two lines the triangles' own texels tell how far apart they are, as the game stretches its texture unevenly.
std::vector<PostFxFallCapture::Level> PostFxFallCapture::StripLevels(const std::vector<int>& strips, int strip) const {
    std::vector<Level> levels;
    float down = 0.0f;
    for (size_t i = strip; i < mTris.size(); i++) {
        if (strips[i] != strip) {
            continue;
        }
        TexelSpan span = SpanOf(mTris[i].corners);
        down -= span.valid ? span.v.y * span.area : 0.0f;
        for (const PostFxFallCorner& c : mTris[i].corners) {
            levels.push_back({ c.texel[1], 0.0f });
        }
    }
    std::sort(levels.begin(), levels.end(),
              [&](const Level& a, const Level& b) { return down < 0.0f ? a.v > b.v : a.v < b.v; });
    levels.erase(std::unique(levels.begin(), levels.end(),
                             [](const Level& a, const Level& b) { return std::fabs(a.v - b.v) < kSameTexel; }),
                 levels.end());
    for (size_t k = 1; k < levels.size(); k++) {
        const float middle = (levels[k - 1].v + levels[k].v) * 0.5f;
        float length = 0.0f, area = 0.0f;
        for (size_t i = strip; i < mTris.size(); i++) {
            const PostFxFallCorner* c = mTris[i].corners;
            const auto [lo, hi] = std::minmax({ c[0].texel[1], c[1].texel[1], c[2].texel[1] });
            if (strips[i] != strip || middle < lo || middle > hi) {
                continue;
            }
            TexelSpan span = SpanOf(c);
            if (span.valid) {
                length += Length(span.v) * span.area;
                area += span.area;
            }
        }
        levels[k].along =
            levels[k - 1].along + (area > 0.0f ? length / area * std::fabs(levels[k].v - levels[k - 1].v) : 0.0f);
    }
    return levels;
}

// How a strip of one texture mapping lies in the world
PostFxFallCapture::StripShape PostFxFallCapture::ShapeOf(const std::vector<int>& strips, int strip) const {
    StripShape shape = { -1e9f, 1e9f, 0.0f, 0.0f };
    float area = 0.0f, maxU = -1e9f;
    for (size_t i = strip; i < mTris.size(); i++) {
        if (strips[i] != strip) {
            continue;
        }
        const TexelSpan span = SpanOf(mTris[i].corners);
        if (span.valid) {
            area += span.area;
            shape.perU += Length(span.u) * span.area;
        }
        for (const PostFxFallCorner& c : mTris[i].corners) {
            shape.top = std::max(shape.top, c.world[1]);
            shape.minU = std::min(shape.minU, c.texel[0]);
            maxU = std::max(maxU, c.texel[0]);
        }
    }
    shape.perU = area > 0.0f ? shape.perU / area : 0.0f;
    shape.width = std::max((maxU - shape.minU) * shape.perU, 1.0f);
    return shape;
}

// The height each fall starts at, by the group its triangles are in
std::vector<float> PostFxFallCapture::FallTops(const std::vector<int>& falls) const {
    std::vector<float> tops(mTris.size(), -1e9f);
    for (size_t i = 0; i < mTris.size(); i++) {
        for (const PostFxFallCorner& c : mTris[i].corners) {
            tops[falls[i]] = std::max(tops[falls[i]], c.world[1]);
        }
    }
    return tops;
}

// Along each strip of one texture mapping: how far the water has fallen, and how far across the strip it lies. A strip
// that starts partway down its fall starts that far fallen.
void PostFxFallCapture::LayOutStrips(const std::vector<int>& strips, const std::vector<int>& falls) {
    const std::vector<float> fallTops = FallTops(falls);
    for (size_t strip = 0; strip < mTris.size(); strip++) {
        if (strips[strip] == (int)strip) {
            LayOutStrip(strips, (int)strip, fallTops[falls[strip]]);
        }
    }
}

void PostFxFallCapture::LayOutStrip(const std::vector<int>& strips, int strip, float fallTop) {
    const StripShape shape = ShapeOf(strips, strip);
    const std::vector<Level> levels = StripLevels(strips, strip);
    const float fallen = fallTop - shape.top;
    for (size_t i = strip; i < mTris.size(); i++) {
        for (int c = 0; c < 3 && strips[i] == strip; c++) {
            const PostFxFallCorner& corner = mTris[i].corners[c];
            const Level& level = *std::min_element(levels.begin(), levels.end(), [&](const Level& a, const Level& b) {
                return std::fabs(a.v - corner.texel[1]) < std::fabs(b.v - corner.texel[1]);
            });
            PostFxFallVertex& v = mVerts[i * 3 + c];
            v.along = level.along + fallen;
            v.toFoot = levels.back().along - level.along;
            v.across = (corner.texel[0] - shape.minU) * shape.perU;
            v.share = v.across / shape.width;
            v.width = shape.width;
        }
    }
}

// Falls that end just over a water box run on down to depth below its surface. May run again for another depth.
void PostFxFallCapture::SinkFeet(float depth) {
    constexpr float kRounding = 0.01f; // Of a foot sunk before
    for (size_t i = 0; i < mVerts.size(); i++) {
        PostFxFallVertex& v = mVerts[i];
        const PostFxWaterPlane* plane =
            PlaneUnder(v.world[0], v.world[2], v.world[1] - kRapidsHeight, v.world[1] + kFootDepth + kRounding);
        // A low step's lip lies as close over the water as a foot may
        if (plane != nullptr && v.toFoot <= v.along) {
            v.along += std::max(v.world[1] - plane->y, 0.0f);
            v.world[1] = plane->y - depth;
        }
    }
}

// How far out from its top a fall's foot lies, as x and z, by the way its texture runs down it: a sheet that hangs
// straight down may still bend around a corner on its way across
Vec PostFxFallCapture::LeanOf(const std::vector<int>& falls, int fall) const {
    Vec down = {};
    float top = -1e9f, foot = 1e9f;
    for (size_t i = fall; i < mTris.size(); i++) {
        if (falls[i] != fall) {
            continue;
        }
        for (const PostFxFallCorner& c : mTris[i].corners) {
            top = std::max(top, c.world[1]);
            foot = std::min(foot, c.world[1]);
        }
        const TexelSpan span = SpanOf(mTris[i].corners);
        if (span.valid) {
            const float weight = span.area / std::max(Length(span.v), 1e-6f) * (span.v.y > 0.0f ? -1.0f : 1.0f);
            down = { down.x + span.v.x * weight, down.y + span.v.y * weight, down.z + span.v.z * weight };
        }
    }
    const float scale = (top - foot) / std::max(-down.y, 1e-3f);
    return { down.x * scale, 0.0f, down.z * scale };
}

// The side a fall that bends on its way across bends around: 1 for its texture's, -1 for the other, 0 for a flat one
float PostFxFallCapture::HollowSide(const std::vector<int>& falls, int fall) const {
    constexpr float kBends = 0.02f; // Of the fall's size, how far it must bend
    Vec middle = {};
    float area = 0.0f;
    auto middleOf = [](const Tri& tri) {
        const PostFxFallCorner* c = tri.corners;
        return Vec{ (c[0].world[0] + c[1].world[0] + c[2].world[0]) / 3.0f, 0.0f,
                    (c[0].world[2] + c[1].world[2] + c[2].world[2]) / 3.0f };
    };
    for (size_t i = fall; i < mTris.size(); i++) {
        if (falls[i] == fall) {
            const Vec at = middleOf(mTris[i]);
            const float weight = Length(TextureSide(mTris[i].corners));
            middle = { middle.x + at.x * weight, 0.0f, middle.z + at.z * weight };
            area += weight;
        }
    }
    middle = { middle.x / std::max(area, 1e-3f), 0.0f, middle.z / std::max(area, 1e-3f) };
    float toward = 0.0f;
    for (size_t i = fall; i < mTris.size(); i++) {
        if (falls[i] == fall) {
            const Vec at = middleOf(mTris[i]), n = TextureSide(mTris[i].corners);
            toward += n.x * (middle.x - at.x) + n.z * (middle.z - at.z);
        }
    }
    // toward / area is in world units, as is the square root of the area
    return std::fabs(toward) < kBends * area * std::sqrt(area) ? 0.0f : toward > 0.0f ? 1.0f : -1.0f;
}

// The way a triangle faces, away from the rock, as long as twice its area. Falls that lean out from what they fall from
// face the way they lean, and water that spills over an edge falls away from where it was. One that hangs straight down
// faces the hollow of its bend; a flat one might face either way, but all of it the same.
Vec PostFxFallCapture::FacingOf(size_t tri, const Vec& lean, float hollow, float dry) const {
    const Vec n = TextureSide(mTris[tri].corners);
    const float leans = std::hypot(lean.x, lean.z);
    float out = hollow;
    if (dry != 0.0f) {
        const float* const world[3] = { mTris[tri].corners[0].world, mTris[tri].corners[1].world,
                                        mTris[tri].corners[2].world };
        const Vec wound = NormalOf(world); // DrySide goes by this one
        out = dry * (wound.x * n.x + wound.y * n.y + wound.z * n.z);
    } else if (leans > kLeans) {
        out = n.x * lean.x + n.z * lean.z + n.y * leans; // A sheet that overhangs faces up as well as out
    }
    return out < 0.0f ? Vec{ -n.x, -n.y, -n.z } : n;
}

// The way the sheet faces at each corner: the triangles' own, averaged where they meet. Vectors half as long tell where
// it might be the other way around.
void PostFxFallCapture::FaceOutward(const std::vector<int>& falls) {
    const size_t count = mTris.size();
    std::vector<Vec> facing(count), leans(count);
    std::vector<float> hollows(count);
    std::vector<uint8_t> known(count);
    for (size_t i = 0; i < count; i++) {
        const int fall = falls[i];
        if (fall == (int)i) {
            leans[i] = LeanOf(falls, fall);
            hollows[i] = HollowSide(falls, fall);
        }
        const float* const world[3] = { mTris[i].corners[0].world, mTris[i].corners[1].world,
                                        mTris[i].corners[2].world };
        const float dry = DrySide(world);
        known[i] = dry != 0.0f || hollows[fall] != 0.0f || std::hypot(leans[fall].x, leans[fall].z) > kLeans;
        facing[i] = FacingOf(i, leans[fall], hollows[fall], dry);
    }
    for (size_t v = 0; v < count * 3; v++) {
        Vec sum = {};
        for (size_t o = 0; o < count * 3; o++) {
            if (falls[o / 3] == falls[v / 3] && Length(Between(mVerts[v].world, mVerts[o].world)) < kSamePoint) {
                sum = { sum.x + facing[o / 3].x, sum.y + facing[o / 3].y, sum.z + facing[o / 3].z };
            }
        }
        const float length = std::max(Length(sum), 1e-3f) * (known[v / 3] ? 1.0f : 2.0f);
        mVerts[v].out[0] = sum.x / length;
        mVerts[v].out[1] = sum.y / length;
        mVerts[v].out[2] = sum.z / length;
    }
}

// Where a fall ends, by its lowest and highest corners: in the water box under its foot, else on the ground there
PostFxFallCapture::Foot PostFxFallCapture::FootOf(const std::vector<int>& falls, int fall) const {
    const PostFxFallVertex *lowest = nullptr, *highest = nullptr;
    for (size_t v = (size_t)fall * 3; v < mVerts.size(); v++) {
        if (falls[v / 3] == fall) {
            lowest = lowest == nullptr || mVerts[v].world[1] < lowest->world[1] ? &mVerts[v] : lowest;
            highest = highest == nullptr || mVerts[v].world[1] > highest->world[1] ? &mVerts[v] : highest;
        }
    }
    const PostFxWaterPlane* plane =
        PlaneUnder(lowest->world[0], lowest->world[2], lowest->world[1] - 1.0f, highest->world[1] - kMinDrop);
    const float y = plane != nullptr ? plane->y : lowest->world[1];
    return { plane != nullptr, y, highest->world[1] - y, highest };
}

// The lines where each fall meets the water box it lands in, or its lowest edge where it lands on the ground
void PostFxFallCapture::FindImpacts(const std::vector<int>& falls) {
    const int count = (int)mTris.size();
    for (int fall = 0; fall < count; fall++) {
        if (falls[fall] != fall) {
            continue;
        }
        const Foot foot = FootOf(falls, fall);
        if (foot.drop < kMinDrop) {
            continue;
        }
        const Landing landing = LandingOf(mVerts, falls, fall, foot);
        if (!landing.found) {
            continue;
        }
        // Falls lean out from what they fall from. Those that don't may still know which way they face.
        const Vec leans = LeanOf(falls, fall);
        const float lean = std::hypot(leans.x, leans.z) > kLeans ? std::hypot(landing.out[0], landing.out[1]) : 0.0f;
        for (const Line& line : landing.lines) {
            NoteImpact(ImpactOn(line, foot, landing, lean), mTris[fall].room);
        }
    }
}

// The lines where water runs over the edge of a surface and falls, which foams there
void PostFxFallCapture::FindLips() {
    constexpr float kBelowLip = 1.0f;
    for (size_t i = 0; i < mTris.size(); i++) {
        const PostFxFallVertex* v = &mVerts[i * 3];
        const float* const world[3] = { mTris[i].corners[0].world, mTris[i].corners[1].world,
                                        mTris[i].corners[2].world };
        const float top = std::max({ world[0][1], world[1][1], world[2][1] });
        const float dry = DrySide(world);
        const bool startsHere = std::min({ v[0].along, v[1].along, v[2].along }) < kFlat;
        Line line;
        if (dry == 0.0f || !startsHere || !CrossingAt(world, top - kBelowLip, line.ends)) {
            continue;
        }
        const Vec n = NormalOf(world);
        const float outward[2] = { n.x * dry, n.z * dry };
        PostFxFallImpact lip = {};
        std::copy(&line.ends[0][0], &line.ends[0][0] + 4, lip.line);
        lip.y = top;
        lip.reach = kLipReach;
        lip.inWater = true;
        lip.lip = true;
        AcrossFrom(line, outward, lip.out);
        NoteImpact(lip, mTris[i].room);
    }
}

void PostFxFallCapture::NoteImpact(const PostFxFallImpact& impact, bool room) {
    for (size_t i = 0; i < mImpacts.size(); i++) {
        const PostFxFallImpact& known = mImpacts[i];
        if (DistanceXZ(known.line, impact.line) < kSamePoint && std::fabs(known.y - impact.y) < kSamePoint &&
            DistanceXZ(known.line + 2, impact.line + 2) < kSamePoint) {
            mImpacts[i] = impact;
            mImpactAges[i].seen = mClock;
            return;
        }
    }
    mImpacts.push_back(impact);
    mImpactAges.push_back({ mClock, room });
}

std::vector<PostFxFallCorner> PostFxFallCapture::CornersOf(const std::vector<int>& falls, int fall) const {
    std::vector<PostFxFallCorner> corners;
    for (size_t i = fall; i < mTris.size(); i++) {
        if (falls[i] == fall) {
            corners.insert(corners.end(), mTris[i].corners, mTris[i].corners + 3);
        }
    }
    return corners;
}

// Takes the fountains' triangles out of the run, as they are drawn as a shape of their own. Returns the falls the
// triangles left are in.
std::vector<int> PostFxFallCapture::TakeFountains() {
    mRunFountains.clear();
    std::vector<int> falls = GroupTris(mTris, SamePoint);
    std::vector<uint8_t> taken(mTris.size());
    for (size_t i = 0; i < mTris.size(); i++) {
        PostFxFountain fountain;
        if (falls[i] != (int)i) {
            taken[i] = taken[falls[i]];
        } else if (PostFxFountainOf(CornersOf(falls, (int)i), fountain)) {
            NoteFountain(fountain, mTris[i].room);
            taken[i] = true;
        }
    }
    if (mRunFountains.empty()) {
        return falls;
    }
    std::vector<Tri> rest;
    for (size_t i = 0; i < mTris.size(); i++) {
        if (!taken[i]) {
            rest.push_back(mTris[i]);
        }
    }
    mTris = std::move(rest);
    return GroupTris(mTris, SamePoint);
}

void PostFxFallCapture::NoteFountain(const PostFxFountain& fountain, bool room) {
    mRunFountains.push_back(fountain);
    if (room && std::find(mFountains.begin(), mFountains.end(), fountain) == mFountains.end()) {
        mFountains.push_back(fountain);
    }
    NoteImpact(PostFxFountainImpact(fountain), room);
}

// The farthest first, as they write no depth
void PostFxFallCapture::AddFountains() {
    const float eye[2] = { mEye[0], mEye[2] };
    std::sort(mRunFountains.begin(), mRunFountains.end(), [&](const PostFxFountain& a, const PostFxFountain& b) {
        return DistanceXZ(a.center, eye) > DistanceXZ(b.center, eye);
    });
    for (const PostFxFountain& fountain : mRunFountains) {
        PostFxAddFountain(fountain, mEye, mVerts, mBatches);
    }
}

// Runs of triangles drawn alike: spills, which write depth, and the rest
void PostFxFallCapture::SplitBatches() {
    mBatches.clear();
    for (size_t i = 0; i < mTris.size(); i++) {
        const PostFxFallVertex& v = mVerts[i * 3];
        const PostFxFallKind kind = v.along + v.toFoot < kSpillDrop ? PostFxFallKind::Spill : PostFxFallKind::Sheet;
        if (mBatches.empty() || mBatches.back().kind != kind) {
            mBatches.push_back({ i * 3, 0, kind });
        }
        mBatches.back().vertCount += 3;
    }
}

PostFxFallRun PostFxFallCapture::BuildRun() {
    const std::vector<int> falls = TakeFountains();
    mVerts.assign(mTris.size() * 3, {});
    for (size_t i = 0; i < mTris.size(); i++) {
        for (int c = 0; c < 3; c++) {
            std::copy(mTris[i].corners[c].world, mTris[i].corners[c].world + 3, mVerts[i * 3 + c].world);
            mVerts[i * 3 + c].shown = mTris[i].corners[c].shown;
        }
    }
    const std::vector<int> strips = GroupTris(
        mTris, [](const PostFxFallCorner& a, const PostFxFallCorner& b) { return SamePoint(a, b) && SameTexel(a, b); });
    LayOutStrips(strips, falls);
    SplitBatches();
    SinkFeet(kFootDepth);
    FaceOutward(falls);
    FindImpacts(falls);
    FindLips();
    // From under water the part below its surface would show. Where falls land is found first, so it stays the same.
    if (mUnderwater) {
        SinkFeet(0.0f);
    }
    AddFountains();
    return { mVerts.data(), mVerts.size(), mBatches.data(), mBatches.size() };
}

void PostFxFallCapture::ClearRun() {
    mTris.clear();
}

} // namespace Fast
