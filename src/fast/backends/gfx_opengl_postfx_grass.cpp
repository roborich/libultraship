#ifdef ENABLE_OPENGL

#include "fast/backends/gfx_opengl_postfx.h"
#include "fast/material_maps.h"
#include "gfx_opengl_postfx_devtools.h"
#include "gfx_opengl_postfx_internal.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>

namespace Fast {

namespace {

// Texels along a side of the ground map, which covers PostFxGroundMapHalfSize around the camera
constexpr int kGroundMapSize = 1024;
// Ground this far above or below the camera still lands on the map
constexpr float kGroundMapDepthRange = 4000.0f;
// What the map holds where no ground was drawn, and the height the grass shader takes anything under as none. Drawn
// ground always lies above it.
constexpr float kNoGroundHeight = -30000.0f;
constexpr float kNoGroundBelow = -2.0f * kGroundMapDepthRange;
static_assert(kNoGroundHeight < kNoGroundBelow);
// World units between clumps on the grid they grow on, and cells along a side of the tiles the grid is culled in
constexpr float kGrassCell = 4.5f;
constexpr int kGrassTileCells = 16;
constexpr float kGrassTileSize = kGrassCell * kGrassTileCells;
// Tiles one draw takes
constexpr int kGrassTilesPerDraw = 128;
// A clump's blades, each a triangle strip zigzagging up its rows to a point, joined to the next by repeating its
// first and last vertex
constexpr int kGrassBlades = 8;
constexpr int kGrassBladeRows = 3;
constexpr int kGrassBladeVerts = 2 * kGrassBladeRows + 3;
constexpr int kGrassClumpVerts = kGrassBlades * kGrassBladeVerts;
// Clumps an instance draws. A tile's clumps divide evenly among its instances, every cell of it or the fewest kept.
constexpr int kGrassClumpsPerInstance = 16;
// Grass thins out with distance: every cell grows a clump out to the first share of the reach, every second cell along
// each side out to the second, and every fourth to the reach itself
constexpr float kGrassThinReach[3] = { 0.5f, 0.75f, 1.0f };
// How much larger the clumps left grow as each finer level shrinks away around them
constexpr float kGrassThinGrowth = 0.3f;
constexpr int kGrassMaxStride = 4;
static_assert((kGrassTileCells / kGrassMaxStride) * (kGrassTileCells / kGrassMaxStride) % kGrassClumpsPerInstance == 0);
// Blades the furthest clumps keep at most, from the share of the reach where they start to drop them to where they
// get there
constexpr int kGrassFarBlades = 3;
constexpr float kGrassFewerBlades[2] = { 0.25f, 0.8f };
// Moss (the lichens) grows on a finer grid in the same tiles, a few lobes or cup stalks a clump
constexpr int kMossTileCells = 32;
constexpr int kMossLeaves = 4;
// How far moss stands off its surface, for the largest it's set to grow, grown to fill in as finer levels thin out
constexpr float kMossTallestScale = 2.0f;
static_assert((kMossTileCells / kGrassMaxStride) * (kMossTileCells / kGrassMaxStride) % kGrassClumpsPerInstance == 0);
// The lichens' shapes have a width for each row
static_assert(kGrassBladeRows == 3);
// Moss on walls: a clump to about every cell's area of a triangle, scattered evenly over it
constexpr float kWallMossCellArea = (kGrassTileSize / kMossTileCells) * (kGrassTileSize / kMossTileCells);
// Vines: a spot that may root an ivy plant to about every cell's area of a triangle. Each is kVineStems stems (the main
// one and its branches) of kVineRows rows, then its leaves, every one a triangle strip.
constexpr float kVineCellArea = 16.0f * 16.0f;
constexpr int kVineStems = 6;
constexpr int kVineRows = 22;
constexpr int kVineMainLeaves = 20;
constexpr int kVineBranchLeaves = 8;
constexpr int kVineStalkVerts = 2 * (kVineRows + 1) + 2;
// Where the floor under a plant's top is looked for: this far out from its wall. Plants whose tops are this high above
// it or lower always grow (at full density), higher ones less often, so fewer stems climb higher. Walls must lean at
// least this far out of level for them, as a share of their facing.
constexpr float kVineFloorProbe = 6.0f;
constexpr float kVineSureHeight = 15.0f;
constexpr float kVineSteepest = 0.3f;
// Plants spread over a triangle as evenly as an R2 sequence lays points, as the shader spreads moss
constexpr float kR2Step[2] = { 0.7548776662f, 0.5698402910f };
// An ivy leaf: two halves, each a strip from its middle to its edge over its stem's two rows and its blade's five
constexpr int kIvyLeafVerts = 2 * (2 * (2 + 5) + 2);
constexpr int kVineLeaves = kVineMainLeaves + (kVineStems - 1) * kVineBranchLeaves;
constexpr int kVineVerts = kVineStems * kVineStalkVerts + kVineLeaves * kIvyLeafVerts;
// The leaf claim map's texels a side, a power of two
constexpr int kLeafClaimsSize = 512;
// The wall triangles' corners go to the shader in a float texture this many texels wide, three texels a corner
constexpr int kWallTrisWidth = 1024;
constexpr int kWallCornerTexels = 3;
static_assert(kPostFxGroundVertexFloats <= kWallCornerTexels * 4);
// Bare ground with a growth map weighs this much in the color of the grass on it, against 1 for green ground. Enough
// for 8 bits to keep its own color.
constexpr float kGrowthColorFloor = 0.15f;

// Centered on the camera, snapped to whole texels so the map doesn't shimmer as it moves
void SnapMapCenter(const float eye[3], float halfSize, float center[3]) {
    float texel = 2.0f * halfSize / kGroundMapSize;
    center[0] = std::floor(eye[0] / texel) * texel;
    center[1] = eye[1];
    center[2] = std::floor(eye[2] / texel) * texel;
}

// How far above the ground the tallest clump can reach: blades grow up to 1.55 times the height, in patches up to 1.65
// times their usual size, and large clumps larger still
float TallestClump(const PostFxSettings& s) {
    return s.grassHeight * 1.6f * (1.0f + 0.65f * s.grassSizeVariation) * std::max(s.grassLargeSize, 1.0f);
}

// Tiles from the one holding min to the one holding max, relative to the grid's first, clamped to the grid
void TileRange(float min, float max, int first, int count, int& from, int& to) {
    from = std::max((int)std::floor(min / kGrassTileSize) - first, 0);
    to = std::min((int)std::floor(max / kGrassTileSize) - first, count - 1);
}

float SmoothStep(float edge0, float edge1, float x) {
    float t = std::clamp((x - edge0) / (edge1 - edge0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

float MossReach(const PostFxSettings& s) {
    return std::max(s.mossDistance, 1.0f);
}

float MossTallest(const PostFxSettings& s) {
    return std::max(s.lobeSize, s.cupSize) * kMossTallestScale;
}

// How far vines reach out of their triangle's bounds: down to the floor they root on, wandering off to the side, and
// their leaves
float VinePad(const PostFxSettings& s) {
    return s.vineHeight + s.vineLeafSize * 1.5f;
}

// A wall triangle as captured: its corners, its area and which way it faces
struct WallTriangle {
    const float* corners[3];
    float area;
    float normal[3];
};

WallTriangle WallTriangleOf(const PostFxFrame& frame, int tri) {
    WallTriangle t;
    for (int k = 0; k < 3; k++) {
        t.corners[k] = frame.wallVerts + ((size_t)tri * 3 + k) * kPostFxGroundVertexFloats;
    }
    float ab[3], ac[3];
    for (int j = 0; j < 3; j++) {
        ab[j] = t.corners[1][j] - t.corners[0][j];
        ac[j] = t.corners[2][j] - t.corners[0][j];
    }
    const float cross[3] = { ab[1] * ac[2] - ab[2] * ac[1], ab[2] * ac[0] - ab[0] * ac[2],
                             ab[0] * ac[1] - ab[1] * ac[0] };
    const float length = std::sqrt(cross[0] * cross[0] + cross[1] * cross[1] + cross[2] * cross[2]);
    t.area = 0.5f * length;
    for (int j = 0; j < 3; j++) {
        t.normal[j] = length > 0.0f ? cross[j] / length : 0.0f;
    }
    return t;
}

// Whether the triangle, its bounds widened by pad, lies within reach of the eye, and how far off squared
bool WallTriangleNear(const PostFxFrame& frame, const WallTriangle& t, float reach, float pad, PostFxBounds& bounds,
                      float& distSq) {
    distSq = 0.0f;
    for (int j = 0; j < 3; j++) {
        bounds.min[j] = std::min({ t.corners[0][j], t.corners[1][j], t.corners[2][j] }) - pad;
        bounds.max[j] = std::max({ t.corners[0][j], t.corners[1][j], t.corners[2][j] }) + pad;
        const float d = std::max({ bounds.min[j] - frame.eye[j], 0.0f, frame.eye[j] - bounds.max[j] });
        distSq += d * d;
    }
    return distSq <= reach * reach;
}

// ...and shows in the camera's view
bool WallTriangleShows(const PostFxFrame& frame, const WallTriangle& t, float reach, float pad, float& distSq) {
    PostFxBounds bounds;
    return WallTriangleNear(frame, t, reach, pad, bounds, distSq) &&
           PostFxBoxVisible(&frame.viewProj[0][0], bounds, true);
}

// How much the growth maps grow vines at a point of a wall triangle, as shares of the way along its second and third
// sides, mixed as its textures are
float VineAmountAt(const PostFxGroundMaterial& m, const WallTriangle& t, const float at[2]) {
    float amounts[2] = {};
    for (int i = 0; i < 2; i++) {
        if (m.growthMaps[i] == nullptr) {
            continue;
        }
        float uv[2];
        for (int j = 0; j < 2; j++) {
            const int k = 3 + i * 2 + j; // Each corner's uv for texture i follows its position
            uv[j] = t.corners[0][k] * (1.0f - at[0] - at[1]) + t.corners[1][k] * at[0] + t.corners[2][k] * at[1];
        }
        amounts[i] = GrowthAmountAt(*m.growthMaps[i], uv[0], uv[1], m.wrap[i], kPostFxVineKind);
    }
    if (m.growthMaps[0] != nullptr && m.growthMaps[1] != nullptr) {
        return amounts[0] + (amounts[1] - amounts[0]) * m.texture1Share;
    }
    return m.growthMaps[0] != nullptr ? amounts[0] : amounts[1];
}

uint32_t HashBits(uint32_t h) {
    h ^= h >> 16;
    h *= 0x7FEB352Du;
    h ^= h >> 15;
    h *= 0x846CA68Bu;
    h ^= h >> 16;
    return h;
}

// A number from 0 up to 1 for a seed, a different one for each salt
float HashUnit(uint32_t seed, uint32_t salt) {
    return (float)(HashBits(seed ^ HashBits(salt + 0x68E31DA4u)) >> 8) * (1.0f / 16777216.0f);
}

int32_t FloatBits(float f) {
    int32_t bits;
    std::memcpy(&bits, &f, sizeof(bits));
    return bits;
}

// Seeded by where the triangle lies, so each keeps its plants however the triangles captured change
uint32_t TriangleSeed(const WallTriangle& t) {
    uint32_t h = 0x811C9DC5u;
    for (int k = 0; k < 3; k++) {
        for (int j = 0; j < 3; j++) {
            h = HashBits(h ^ (uint32_t)FloatBits(t.corners[k][j]));
        }
    }
    return h;
}

float Fract(float x) {
    return x - std::floor(x);
}

// The most blades a clump this far off grows, as the grass shader counts them
int BladesAt(float dist, const PostFxSettings& s) {
    float nearBlades = (float)std::clamp((int)std::lround(s.grassBlades), 1, kGrassBlades);
    float nearness =
        1.0f - SmoothStep(s.grassDistance * kGrassFewerBlades[0], s.grassDistance * kGrassFewerBlades[1], dist);
    float farBlades = std::min((float)kGrassFarBlades, nearBlades);
    return (int)(farBlades + (nearBlades - farBlades) * nearness + 0.5f);
}

// Every how many cells along each side can grow a clump this far off
int StrideAt(float dist, float reach) {
    int stride = 1;
    for (int level = 0; level < 2 && dist >= reach * kGrassThinReach[level]; level++) {
        stride *= 2;
    }
    return stride;
}

// Moss may grow on ground whose growth maps grow it, and on unmapped ground in scenes whose grass is moss
bool MayGrowMoss(const PostFxGroundMaterial& material, const PostFxParams& params) {
    return (material.wallPlants & kPostFxWallMoss) != 0 || (!material.Grows() && params.unmappedMoss);
}

// Grass may grow anywhere else, and on growth maps' other plants
bool MayGrowGrass(const PostFxGroundMaterial& material, const PostFxParams& params) {
    return material.Grows() || !params.unmappedMoss;
}

template <typename Pred> bool AnyGroundBatch(const PostFxFrame& frame, Pred pred) {
    return std::any_of(frame.groundBatches, frame.groundBatches + frame.groundBatchCount,
                       [&](const PostFxGroundBatch& batch) { return pred(batch.material); });
}

// Grass grows on grass floors, and on any floor where a growth map says so
bool AnyGrassMayGrow(const PostFxFrame& frame) {
    return PostFxGrowsGrass(frame.params->settings) &&
           (frame.params->numGrassFloorTris > 0 ||
            AnyGroundBatch(frame, [](const PostFxGroundMaterial& m) { return m.Grows(); }));
}

bool AnyMossMayGrow(const PostFxFrame& frame) {
    return frame.params->settings.moss &&
           AnyGroundBatch(frame, [&](const PostFxGroundMaterial& m) { return MayGrowMoss(m, *frame.params); });
}

// A growth map wraps as its texture does
void SetGrowthWrap(GLuint texture, const uint8_t wrap[2]) {
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, gfx_cm_to_opengl(wrap[0]));
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, gfx_cm_to_opengl(wrap[1]));
}

// World units apart the middles of different stems' leaves keep, 0 where they may overlap
float LeafRoom(const PostFxSettings& s) {
    return std::max(s.vineLeafRoom, 0.0f) * s.vineLeafSize;
}

// The vine settings where leaves grow at rest, which the leaf maps are made with
std::array<float, 6> LeafRoomSettings(const PostFxSettings& s) {
    return { s.vineWinding, s.vineWandering, s.vineSplits, s.vineLeafSize, s.vineLeafSpacing, LeafRoom(s) };
}

// Whether vines grow on the frame's walls with their leaves kept apart
bool WantsLeafRoom(const PostFxFrame& frame) {
    return frame.params->settings.vines && LeafRoom(frame.params->settings) > 0.0f && frame.wallBatchCount > 0;
}

} // namespace

// The layout the grass shader is generated for
const char* GrassShaderDefines() {
    static const std::string defines =
        "#define BLADES " + std::to_string(kGrassBlades) + "\n#define BLADE_ROWS " + std::to_string(kGrassBladeRows) +
        "\n#define BLADE_VERTS " + std::to_string(kGrassBladeVerts) + "\n#define TILES_PER_DRAW " +
        std::to_string(kGrassTilesPerDraw) + "\n#define NO_GROUND " + std::to_string(kNoGroundBelow) +
        "\n#define GROWTH_COLOR_FLOOR " + std::to_string(kGrowthColorFloor) + "\n#define THIN_REACH vec3(" +
        std::to_string(kGrassThinReach[0]) + ", " + std::to_string(kGrassThinReach[1]) + ", " +
        std::to_string(kGrassThinReach[2]) + ")\n#define FAR_BLADES " + std::to_string(kGrassFarBlades) +
        ".0\n#define FEWER_BLADES vec2(" + std::to_string(kGrassFewerBlades[0]) + ", " +
        std::to_string(kGrassFewerBlades[1]) + ")\n#define THIN_GROWTH " + std::to_string(kGrassThinGrowth) +
        "\n#define LOBE_KIND " + std::to_string(kPostFxLobeKind) + "\n#define CUP_KIND " +
        std::to_string(kPostFxCupKind) + "\n#define VINE_KIND " + std::to_string(kPostFxVineKind) +
        "\n#define VINE_ROWS " + std::to_string(kVineRows) + "\n#define VINE_STEMS " + std::to_string(kVineStems) +
        "\n#define VINE_MAIN_LEAVES " + std::to_string(kVineMainLeaves) + "\n#define VINE_BRANCH_LEAVES " +
        std::to_string(kVineBranchLeaves) + "\n#define IVY_LEAF_VERTS " + std::to_string(kIvyLeafVerts) +
        "\n#define LEAF_CLAIMS_SIZE " + std::to_string(kLeafClaimsSize) + "\n#define WALL_TRIS_WIDTH " +
        std::to_string(kWallTrisWidth) + "\n";
    return defines.c_str();
}

// The ground map is drawn at the end of the world, where the post-fx passes already leave the game framebuffer.
// Drawing it just before the grass would have a tile-based GPU store and reload the whole game framebuffer and
// G-buffer, which costs more than the grass. It also holds the world's ground whole, overlays and all.
// The vines' leaves claim their room here too, for the same reason.
void PostFxOGL::PreparePostFxGrass(const PostFxFrame& frame) {
    mGroundMapValid = false;
    mLeafRoom = 0.0f;
    if (frame.params == nullptr) {
        return;
    }
    const bool ground = frame.groundVertCount > 0 && (AnyGrassMayGrow(frame) || AnyMossMayGrow(frame));
    const bool leaves = WantsLeafRoom(frame);
    if (!ground && !leaves) {
        return;
    }
    SavedState saved = SaveState();
    mDevTools->BeginPass(PostFxDevTools::kGroundMapPass);
    EnsureQuad();
    if (ground && Ready(mGroundMapProgram) && Ready(mFloorProgram) && RenderGroundMap(frame)) {
        MarkGroundTiles(frame);
        mGroundMapValid = true;
        mGroundMapFloorsVersion = frame.params->floorsVersion;
    }
    if (leaves && KeepLeavesApart(frame)) {
        mLeafRoom = LeafRoom(frame.params->settings);
    }
    mDevTools->EndPass(PostFxDevTools::kGroundMapPass);
    RestoreState(saved);
}

// Plants grown from the ground map, and plants on walls, which need none
void PostFxOGL::DrawPostFxGrass(int fbId, const PostFxFrame& frame) {
    FramebufferOGL* target = Framebuffer(fbId);
    if (target == nullptr || frame.params == nullptr) {
        return;
    }
    const bool ground = mGroundMapValid && mGroundMapFloorsVersion == frame.params->floorsVersion;
    const bool walls = frame.wallBatchCount > 0;
    if (!ground && !walls) {
        return;
    }
    mTime = Seconds();
    SavedState saved = SaveState();
    mDevTools->BeginPass(PostFxDevTools::kGrassPass);
    EnsureQuad();
    if (ground && Ready(mGrassProgram)) {
        DrawGrass(*target, frame);
    }
    if (walls) {
        DrawWallPlants(*target, frame);
    }
    mDevTools->EndPass(PostFxDevTools::kGrassPass);
    RestoreState(saved);
}

bool PostFxOGL::EnsureGroundTargets() {
    EnsureTarget(mGroundMap, kGroundMapSize, kGroundMapSize, { GL_RGBA8, GL_RGBA16F, GL_RGBA8 }, true);
    EnsureTarget(mFloorMap, kGroundMapSize, kGroundMapSize, { GL_RG16F }, false);
    if (!mGroundMap.complete || !mFloorMap.complete) {
        return false;
    }
    if (mGroundVao != 0) {
        return true;
    }
    glGenVertexArrays(1, &mFloorVao);
    glGenBuffers(1, &mFloorVbo);
    mFloorsUploaded = 0;
    glBindVertexArray(mFloorVao);
    glBindBuffer(GL_ARRAY_BUFFER, mFloorVbo);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, kPostFxFloorVertexFloats, GL_FLOAT, GL_FALSE, kPostFxFloorVertexFloats * sizeof(float),
                          nullptr);

    glGenVertexArrays(1, &mGroundVao);
    glGenBuffers(1, &mGroundVbo);
    glBindVertexArray(mGroundVao);
    glBindBuffer(GL_ARRAY_BUFFER, mGroundVbo);
    const GLsizei stride = kPostFxGroundVertexFloats * sizeof(float);
    const int sizes[] = { 3, 2, 2, 3 };
    size_t offset = 0;
    for (int i = 0; i < 4; i++) {
        glEnableVertexAttribArray(i);
        glVertexAttribPointer(i, sizes[i], GL_FLOAT, GL_FALSE, stride, (void*)(offset * sizeof(float)));
        offset += sizes[i];
    }
    return true;
}

// The ground around the camera, drawn from straight above: the floors, then the solid ground lying on them, then the
// overlays laid over it
bool PostFxOGL::RenderGroundMap(const PostFxFrame& frame) {
    if (!EnsureGroundTargets()) {
        return false;
    }
    mGroundMapHalfSize = PostFxGroundMapHalfSize(frame.params->settings);
    SnapMapCenter(frame.eye, mGroundMapHalfSize, mGroundMapCenter);
    SetPassState();
    glViewport(0, 0, kGroundMapSize, kGroundMapSize);
    DrawFloors(*frame.params);
    DrawSolidGround(frame);
    DrawGroundOverlays(frame);
    return true;
}

// The floors' heights, the highest where they overlap. They are uploaded again only when they change.
void PostFxOGL::DrawFloors(const PostFxParams& params) {
    glBindFramebuffer(GL_FRAMEBUFFER, mFloorMap.fbo);
    const GLfloat noFloor[4] = { kNoGroundHeight, kNoGroundHeight, 0.0f, 0.0f };
    glClearBufferfv(GL_COLOR, 0, noFloor);
    glBindBuffer(GL_ARRAY_BUFFER, mFloorVbo);
    if (mFloorsUploaded != params.floorsVersion) {
        glBufferData(GL_ARRAY_BUFFER, (size_t)params.numFloorTris * 3 * kPostFxFloorVertexFloats * sizeof(float),
                     params.floorTris, GL_STATIC_DRAW);
        mFloorsUploaded = params.floorsVersion;
    }
    Program& p = mFloorProgram;
    glUseProgram(p.id);
    glUniform3fv(p.Loc("uMapCenter"), 1, mGroundMapCenter);
    glUniform1f(p.Loc("uMapHalfSize"), mGroundMapHalfSize);
    glUniform1f(p.Loc("uNoFloor"), kNoGroundHeight);
    SetWaterUniforms(p, params);
    glBindVertexArray(mFloorVao);
    glEnable(GL_BLEND);
    glBlendEquation(GL_MAX);
    glDrawArrays(GL_TRIANGLES, 0, params.numFloorTris * 3);
    glBlendEquation(GL_FUNC_ADD);
    glDisable(GL_BLEND);
}

// The ground lying on the floors, the highest where it overlaps
void PostFxOGL::DrawSolidGround(const PostFxFrame& frame) {
    glBindFramebuffer(GL_FRAMEBUFFER, mGroundMap.fbo);
    const GLfloat noColor[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    const GLfloat noGround[4] = { kNoGroundHeight, 0.0f, 0.0f, 0.0f };
    glClearBufferfv(GL_COLOR, 0, noColor);
    glClearBufferfv(GL_COLOR, 1, noGround);
    glClearBufferfv(GL_COLOR, 2, noColor);
    glDepthMask(GL_TRUE);
    glClear(GL_DEPTH_BUFFER_BIT);

    glBindBuffer(GL_ARRAY_BUFFER, mGroundVbo);
    glBufferData(GL_ARRAY_BUFFER, frame.groundVertCount * kPostFxGroundVertexFloats * sizeof(float), frame.groundVerts,
                 GL_STREAM_DRAW);
    Program& p = mGroundMapProgram;
    glUseProgram(p.id);
    glUniform3fv(p.Loc("uMapCenter"), 1, mGroundMapCenter);
    glUniform1f(p.Loc("uMapHalfSize"), mGroundMapHalfSize);
    glUniform1f(p.Loc("uMapDepthRange"), kGroundMapDepthRange);
    BindTexture(kUnitFloors, mFloorMap.Color().id);
    glBindVertexArray(mGroundVao);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    DrawGroundBatches(frame, false);
}

// Overlays cover the ground's color, grass, growth and kinds but leave its height and whether it has a growth map, and
// lie on the ground they cover. GLES has no per-target write masks, so each target takes them in a pass of its own.
void PostFxOGL::DrawGroundOverlays(const PostFxFrame& frame) {
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glDepthMask(GL_FALSE);
    glDepthFunc(GL_LEQUAL);
    glEnable(GL_POLYGON_OFFSET_FILL);
    glPolygonOffset(-1.0f, -8.0f);
    const GLenum colorOnly[3] = { GL_COLOR_ATTACHMENT0, GL_NONE, GL_NONE };
    glDrawBuffers(3, colorOnly);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE);
    DrawGroundBatches(frame, true);
    const GLenum dataOnly[3] = { GL_NONE, GL_COLOR_ATTACHMENT1, GL_NONE };
    glDrawBuffers(3, dataOnly);
    glColorMask(GL_FALSE, GL_TRUE, GL_TRUE, GL_FALSE);
    DrawGroundBatches(frame, true);
    const GLenum kindsOnly[3] = { GL_NONE, GL_NONE, GL_COLOR_ATTACHMENT2 };
    glDrawBuffers(3, kindsOnly);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE);
    DrawGroundBatches(frame, true);
    const GLenum all[3] = { GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1, GL_COLOR_ATTACHMENT2 };
    glDrawBuffers(3, all);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
}

// A material's growth maps, wrapping as its textures do, and how its textures mix and are tinted
void PostFxOGL::BindGrowthMaps(Program& p, const PostFxGroundMaterial& m) {
    for (int t = 0; t < 2; t++) {
        BindTexture(t == 0 ? kUnitGrowth0 : kUnitGrowth1, m.growth[t]);
        if (m.growth[t] != 0) {
            SetGrowthWrap(m.growth[t], m.wrap[t]);
        }
    }
    glUniform2f(p.Loc("uHasGrowth"), m.growth[0] != 0 ? 1.0f : 0.0f, m.growth[1] != 0 ? 1.0f : 0.0f);
    glUniform1f(p.Loc("uShare"), m.texture1Share);
    glUniform3fv(p.Loc("uTint"), 1, m.tint);
}

void PostFxOGL::DrawGroundBatches(const PostFxFrame& frame, bool overlays) {
    Program& p = mGroundMapProgram;
    for (size_t i = 0; i < frame.groundBatchCount; i++) {
        const PostFxGroundBatch& batch = frame.groundBatches[i];
        const PostFxGroundMaterial& m = batch.material;
        if (m.overlay != overlays || m.textures[0] == 0) {
            continue;
        }
        BindTexture(kUnitGroundTex0, m.textures[0]);
        BindTexture(kUnitGroundTex1, m.textures[1]);
        BindGrowthMaps(p, m);
        glUniform1f(p.Loc("uHasTex1"), m.textures[1] != 0 ? 1.0f : 0.0f);
        glUniform1f(p.Loc("uOverlay"), m.overlay ? 1.0f : 0.0f);
        glUniform1f(p.Loc("uUnmappedMoss"), frame.params->unmappedMoss ? 1.0f : 0.0f);
        glUniform1f(p.Loc("uUnmappedCups"), std::clamp(frame.params->settings.unmappedCups, 0.0f, 1.0f));
        glDrawArrays(GL_TRIANGLES, (GLint)batch.firstVert, (GLsizei)batch.vertCount);
    }
}

// The tiles of the map some ground triangle's footprint touches, marked by whether grass or moss may grow there, and
// the height range of the ground
void PostFxOGL::MarkGroundTiles(const PostFxFrame& frame) {
    GroundTiles& t = mGroundTiles;
    t.first[0] = (int)std::floor((mGroundMapCenter[0] - mGroundMapHalfSize) / kGrassTileSize);
    t.first[1] = (int)std::floor((mGroundMapCenter[2] - mGroundMapHalfSize) / kGrassTileSize);
    t.count = (int)std::ceil(2.0f * mGroundMapHalfSize / kGrassTileSize) + 1;
    t.hasGrass.assign((size_t)t.count * t.count, 0);
    t.hasMoss.assign((size_t)t.count * t.count, 0);
    t.anyMoss = false;
    t.minY = 1e30f;
    t.maxY = -1e30f;
    for (size_t i = 0; i < frame.groundBatchCount; i++) {
        const PostFxGroundBatch& batch = frame.groundBatches[i];
        const bool grass = MayGrowGrass(batch.material, *frame.params);
        const bool moss = MayGrowMoss(batch.material, *frame.params);
        t.anyMoss = t.anyMoss || moss;
        for (size_t v = batch.firstVert; v + 2 < batch.firstVert + batch.vertCount; v += 3) {
            MarkTriangleTiles(frame.groundVerts + v * kPostFxGroundVertexFloats, grass, moss);
        }
    }
}

void PostFxOGL::MarkTriangleTiles(const float* verts, bool grass, bool moss) {
    GroundTiles& t = mGroundTiles;
    const float* a = verts;
    const float* b = a + kPostFxGroundVertexFloats;
    const float* c = b + kPostFxGroundVertexFloats;
    t.minY = std::min({ t.minY, a[1], b[1], c[1] });
    t.maxY = std::max({ t.maxY, a[1], b[1], c[1] });
    int x0, x1, z0, z1;
    TileRange(std::min({ a[0], b[0], c[0] }), std::max({ a[0], b[0], c[0] }), t.first[0], t.count, x0, x1);
    TileRange(std::min({ a[2], b[2], c[2] }), std::max({ a[2], b[2], c[2] }), t.first[1], t.count, z0, z1);
    for (int z = z0; z <= z1; z++) {
        for (int x = x0; x <= x1; x++) {
            t.hasGrass[(size_t)z * t.count + x] |= grass ? 1 : 0;
            t.hasMoss[(size_t)z * t.count + x] |= moss ? 1 : 0;
        }
    }
}

// The tiles marked in the mask that lie within reach and show in the camera's view, with plants up to height on them,
// and their nearest point's distance
template <typename Visit>
void PostFxOGL::ForVisibleTiles(const PostFxFrame& frame, const std::vector<uint8_t>& mask, float reach, float height,
                                Visit visit) const {
    const GroundTiles& t = mGroundTiles;
    for (int z = 0; z < t.count; z++) {
        for (int x = 0; x < t.count; x++) {
            if (!mask[(size_t)z * t.count + x]) {
                continue;
            }
            float x0 = (t.first[0] + x) * kGrassTileSize, z0 = (t.first[1] + z) * kGrassTileSize;
            float x1 = x0 + kGrassTileSize, z1 = z0 + kGrassTileSize;
            const PostFxBounds bounds = { { x0, t.minY, z0 }, { x1, t.maxY + height, z1 } };
            const float distSq = PostFxDistanceSqXZ(x0, z0, x1, z1, frame.eye);
            if (distSq <= reach * reach && PostFxBoxVisible(&frame.viewProj[0][0], bounds, true)) {
                visit(x0, z0, std::sqrt(distSq));
            }
        }
    }
}

// The tiles grass may grow in that lie within its reach and show in the camera's view, each also grouped by the cells
// and blades its nearest point can show
void PostFxOGL::FindGrassTiles(const PostFxFrame& frame) {
    mGrassTiles.clear();
    ClearTileGroups(mGrassTileGroups);
    const PostFxSettings& s = frame.params->settings;
    if (!PostFxGrowsGrass(s)) {
        return;
    }
    ForVisibleTiles(
        frame, mGroundTiles.hasGrass, s.grassDistance, TallestClump(s), [&](float x0, float z0, float dist) {
            mGrassTiles.insert(mGrassTiles.end(), { x0, z0 });
            std::vector<float>& group = GroupFor(mGrassTileGroups, StrideAt(dist, s.grassDistance), BladesAt(dist, s));
            group.insert(group.end(), { x0, z0 });
        });
}

// The tiles moss may grow in within its reach, grouped by the cells their nearest point can show
void PostFxOGL::FindMossTiles(const PostFxFrame& frame) {
    ClearTileGroups(mMossTileGroups);
    if (!mGroundTiles.anyMoss || !frame.params->settings.moss) {
        return;
    }
    const float reach = MossReach(frame.params->settings);
    ForVisibleTiles(frame, mGroundTiles.hasMoss, reach, MossTallest(frame.params->settings),
                    [&](float x0, float z0, float dist) {
                        std::vector<float>& group = GroupFor(mMossTileGroups, StrideAt(dist, reach), kMossLeaves);
                        group.insert(group.end(), { x0, z0 });
                    });
}

// Clumps of blades and of moss over the visible tiles, into the game framebuffer and the G-buffer attached to it
void PostFxOGL::DrawGrass(const FramebufferOGL& target, const PostFxFrame& frame) {
    FindGrassTiles(frame);
    FindMossTiles(frame);
    const bool moss = AnyTiles(mMossTileGroups);
    if (mGrassTiles.empty() && !moss) {
        return;
    }
    BeginPlantPass(target, frame);
    BindTexture(kUnitGroundColor, mGroundMap.colors[0].id);
    BindTexture(kUnitGroundData, mGroundMap.colors[1].id);
    BindTexture(kUnitGroundKinds, mGroundMap.colors[2].id);
    glBindVertexArray(mVao);
    if (!mGrassTiles.empty()) {
        SetGrassUniforms(mGrassProgram, frame);
        DrawTileGroups(mGrassProgram, mGrassTileGroups, kGrassTileCells, kGrassCell);
        DrawLargeClumps(mGrassProgram, frame.params->settings);
    }
    if (moss && Ready(mGroundMossProgram)) {
        SetGroundMossUniforms(mGroundMossProgram, frame);
        DrawTileGroups(mGroundMossProgram, mMossTileGroups, kMossTileCells, kGrassTileSize / kMossTileCells);
    }
}

// Plants draw depth tested into the game framebuffer and its G-buffer
void PostFxOGL::BeginPlantPass(const FramebufferOGL& target, const PostFxFrame& frame) {
    glBindFramebuffer(GL_FRAMEBUFFER, target.fbo);
    glViewport(frame.viewport[0], frame.viewport[1], frame.viewport[2], frame.viewport[3]);
    SetPassState();
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glDepthMask(GL_TRUE);
    // The G-buffer's targets may have been left masked by the last surface the game drew
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
}

// What every plant reads
void PostFxOGL::SetPlantUniforms(Program& p, const PostFxFrame& frame, float reach) {
    SetViewUniforms(p, frame);
    glUniform1f(p.Loc("uFogOn"), frame.fogMul != 0.0f ? 1.0f : 0.0f);
    glUniform1f(p.Loc("uDensity"), std::clamp(frame.params->settings.grassDensity, 0.0f, 1.0f));
    glUniform1f(p.Loc("uReach"), reach);
}

// And every plant grown from the ground map
void PostFxOGL::SetGroundPlantUniforms(Program& p, const PostFxFrame& frame, float reach) {
    SetPlantUniforms(p, frame, reach);
    glUniform3fv(p.Loc("uMapCenter"), 1, mGroundMapCenter);
    glUniform1f(p.Loc("uMapHalfSize"), mGroundMapHalfSize);
}

// And every moss, grown from the ground map or on walls
void PostFxOGL::SetMossUniforms(Program& p, const PostFxFrame& frame) {
    const PostFxSettings& s = frame.params->settings;
    glUniform1f(p.Loc("uClumpSize"), s.mossClumpSize);
    glUniform1f(p.Loc("uClumpiness"), std::clamp(s.mossClumpiness, 0.0f, 1.0f));
    glUniform3f(p.Loc("uLobes"), std::clamp(s.lobeCoverage, 0.0f, 1.0f), s.lobeSize, s.lobeBrightness);
    glUniform3f(p.Loc("uCups"), std::clamp(s.cupCoverage, 0.0f, 1.0f), s.cupSize, s.cupBrightness);
}

void PostFxOGL::SetGroundMossUniforms(Program& p, const PostFxFrame& frame) {
    SetGroundPlantUniforms(p, frame, MossReach(frame.params->settings));
    SetMossUniforms(p, frame);
}

// Moss and vines on the walls within their reach that show in the camera's view
void PostFxOGL::DrawWallPlants(const FramebufferOGL& target, const PostFxFrame& frame) {
    const PostFxSettings& s = frame.params->settings;
    const WallPlant moss = { kPostFxWallMoss, kWallMossCellArea, MossReach(s), MossTallest(s), true };
    const WallPlant vines = VinePlant(s);
    for (WallInstances* instances : { &mWallMoss, &mWallVines }) {
        instances->clumps.clear();
        instances->draws.clear();
    }
    if (s.moss && Ready(mWallMossProgram)) {
        FindWallInstances(frame, moss.flag, mWallMoss, [&](int tri) { AddWallClumps(frame, tri, moss, mWallMoss); });
    }
    if (s.vines && Ready(mWallVinesProgram)) {
        UpdateVineSpots(frame);
        AddVineInstances(mVineSpots, mWallVines);
    }
    if (mWallMoss.clumps.empty() && mWallVines.clumps.empty()) {
        return;
    }
    EnsureWallBuffers();
    UploadWallTriangles(frame);
    BeginPlantPass(target, frame);
    BindTexture(kUnitWallTris, mWallTris.id);
    glBindVertexArray(mWallVao);
    glBindBuffer(GL_ARRAY_BUFFER, mWallClumpVbo);
    if (!mWallMoss.clumps.empty()) {
        SetPlantUniforms(mWallMossProgram, frame, moss.reach);
        SetMossUniforms(mWallMossProgram, frame);
        SetWallLightUniforms(mWallMossProgram, frame);
        DrawWallInstances(mWallMossProgram, frame, mWallMoss, kMossLeaves * kGrassBladeVerts, kGrassClumpsPerInstance);
    }
    if (!mWallVines.clumps.empty()) {
        SetPlantUniforms(mWallVinesProgram, frame, vines.reach);
        SetVineUniforms(mWallVinesProgram, frame);
        glUniform1f(mWallVinesProgram.Loc("uLeafRoom"), mLeafRoom);
        BindTexture(kUnitLeafClaims, mLeafClaims.Color().id);
        BindTexture(kUnitLeafKeep, mLeafKeep.Color().id);
        SetWallLightUniforms(mWallVinesProgram, frame);
        DrawWallInstances(mWallVinesProgram, frame, mWallVines, kVineVerts, 1);
    }
}

void PostFxOGL::SetVineUniforms(Program& p, const PostFxFrame& frame) {
    const PostFxSettings& s = frame.params->settings;
    glUniform4f(p.Loc("uVineStems"), s.vineWinding, std::clamp(s.vineWandering, 0.0f, 1.0f),
                std::clamp(s.vineSplits, 0.0f, 1.0f), s.vineStalkWidth);
    glUniform2f(p.Loc("uVineLeaves"), s.vineLeafSize, std::max(s.vineLeafSpacing, 0.5f));
    glUniform3f(p.Loc("uVineSway"), s.vineWind, std::clamp(s.vineStiffness, 0.0f, 1.0f),
                std::clamp(s.vineBounce, 0.0f, 1.0f));
}

// Plants on walls are lit as the grass is where the game lights their wall, and shadowed as their wall is
void PostFxOGL::SetWallLightUniforms(Program& p, const PostFxFrame& frame) {
    glUniform3fv(p.Loc("uAmbientColor"), 1, frame.params->ambientColor);
    glUniform3fv(p.Loc("uLightColor"), 1, frame.params->lightColor);
    glUniform3fv(p.Loc("uLightDir"), 1, frame.params->lightDir);
    glUniform1f(p.Loc("uOnWall"), 1.0f);
}

// The program's uniforms are set; its instances go to the bound buffer and draw a wall batch at a time
void PostFxOGL::DrawWallInstances(Program& p, const PostFxFrame& frame, const WallInstances& instances, int clumpVerts,
                                  int clumpsPerInstance) {
    glUniform1i(p.Loc("uClumpVerts"), clumpVerts);
    glBufferData(GL_ARRAY_BUFFER, instances.clumps.size() * sizeof(int32_t), instances.clumps.data(), GL_STREAM_DRAW);
    for (const WallDraw& draw : instances.draws) {
        const PostFxGroundMaterial& material = frame.wallBatches[draw.batch].material;
        BindGrowthMaps(p, material);
        glUniform1f(p.Loc("uWallLit"), material.lit ? 1.0f : 0.0f);
        // No base instance before GL 4.2 and in GLES, so the instance data is pointed at instead
        glVertexAttribIPointer(0, 4, GL_INT, 4 * sizeof(int32_t), (void*)(draw.firstInstance * 4 * sizeof(int32_t)));
        glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, clumpsPerInstance * clumpVerts, (GLsizei)draw.instances);
    }
}

// The instances that draw a plant on the wall batches whose growth maps grow it, each triangle's added by add
template <typename AddTriangle>
void PostFxOGL::FindWallInstances(const PostFxFrame& frame, uint8_t flag, WallInstances& out, AddTriangle add) {
    for (size_t b = 0; b < frame.wallBatchCount; b++) {
        const PostFxGroundBatch& batch = frame.wallBatches[b];
        if ((batch.material.wallPlants & flag) == 0) {
            continue;
        }
        const size_t firstInstance = out.clumps.size() / 4;
        for (size_t v = batch.firstVert; v + 2 < batch.firstVert + batch.vertCount; v += 3) {
            add((int)(v / 3));
        }
        const size_t instances = out.clumps.size() / 4 - firstInstance;
        if (instances > 0) {
            out.draws.push_back({ b, firstInstance, instances });
        }
    }
}

// A wall triangle's clumps within reach that show: every one, or for plants that thin out, every second or fourth
// further off
void PostFxOGL::AddWallClumps(const PostFxFrame& frame, int tri, const WallPlant& plant, WallInstances& out) {
    const WallTriangle t = WallTriangleOf(frame, tri);
    float distSq;
    if (!WallTriangleShows(frame, t, plant.reach, plant.pad, distSq)) {
        return;
    }
    const int clumps = (int)std::ceil(t.area / plant.cellArea);
    const int step = plant.thin ? StrideAt(std::sqrt(distSq), plant.reach) : 1;
    for (int first = 0; first < clumps; first += kGrassClumpsPerInstance * step) {
        out.clumps.insert(out.clumps.end(), { tri, first, clumps, step });
    }
}

// Where vines grow and how far off
PostFxOGL::WallPlant PostFxOGL::VinePlant(const PostFxSettings& s) {
    return { kPostFxWallVines, kVineCellArea, std::max(s.vineDistance, 1.0f), VinePad(s), false };
}

// A spot's plant as the vine shaders read it: its triangle, where on it, and the height it roots at
void PostFxOGL::AddVinePlant(const VineSpot& spot, std::vector<int32_t>& out) {
    out.insert(out.end(), { spot.tri, FloatBits(spot.at[0]), FloatBits(spot.at[1]), FloatBits(spot.root[1]) });
}

// The frame's vine spots, found again unless this world's plants found them on the same walls
void PostFxOGL::UpdateVineSpots(const PostFxFrame& frame) {
    if (mVineSpotsSeen.Matches(frame)) {
        return;
    }
    mFloorIndex.Update(*frame.params);
    FindVineSpots(frame, VinePlant(frame.params->settings), mVineSpots);
    mVineSpotsSeen = { frame.world, frame.wallVertCount, true };
}

// The spots on the wall batches whose growth maps grow vines that may grow a plant, in the batches' order
void PostFxOGL::FindVineSpots(const PostFxFrame& frame, const WallPlant& plant, std::vector<VineSpot>& out) const {
    out.clear();
    for (size_t b = 0; b < frame.wallBatchCount; b++) {
        const PostFxGroundBatch& batch = frame.wallBatches[b];
        if ((batch.material.wallPlants & plant.flag) == 0) {
            continue;
        }
        for (size_t v = batch.firstVert; v + 2 < batch.firstVert + batch.vertCount; v += 3) {
            AddVineSpots(frame, b, (int)(v / 3), plant, out);
        }
    }
}

// Ivy on a wall triangle within reach: of the spots spread over it, each is the top of a plant rooted on the floor
// below, or the water over it (at the triangle's foot with neither). It grows by a chance of the growth map's amount
// there that falls the higher above its root it is, so fewer stems climb higher, and only within reach. Triangles off
// screen add theirs too, so their leaves claim room, and which leaves grow doesn't change as the view turns.
void PostFxOGL::AddVineSpots(const PostFxFrame& frame, size_t batch, int tri, const WallPlant& plant,
                             std::vector<VineSpot>& out) const {
    const WallTriangle t = WallTriangleOf(frame, tri);
    PostFxBounds bounds;
    float distSq;
    const float outward = std::sqrt(t.normal[0] * t.normal[0] + t.normal[2] * t.normal[2]);
    // Ceilings have no way up
    if (outward < kVineSteepest || !WallTriangleNear(frame, t, plant.reach, plant.pad, bounds, distSq)) {
        return;
    }
    const bool shows = PostFxBoxVisible(&frame.viewProj[0][0], bounds, true);
    const PostFxGroundMaterial& material = frame.wallBatches[batch].material;
    const PostFxSettings& s = frame.params->settings;
    const float density = std::clamp(s.vineDensity, 0.0f, 1.0f);
    const float bottom = std::min({ t.corners[0][1], t.corners[1][1], t.corners[2][1] });
    const uint32_t seed = TriangleSeed(t);
    const int spots = (int)std::ceil(t.area / plant.cellArea);
    for (int k = 0; k < spots; k++) {
        // Rolled first, against the best chance a spot can have, so most spots stop before their lookups
        const float roll = HashUnit(seed + (uint32_t)k * 0x9E3779B9u, 2);
        if (roll >= density) {
            continue;
        }
        VineSpot spot = { batch, tri };
        spot.at[0] = Fract(HashUnit(seed, 0) + k * kR2Step[0]);
        spot.at[1] = Fract(HashUnit(seed, 1) + k * kR2Step[1]);
        if (spot.at[0] + spot.at[1] > 1.0f) {
            spot.at[0] = 1.0f - spot.at[0];
            spot.at[1] = 1.0f - spot.at[1];
        }
        float top[3];
        for (int j = 0; j < 3; j++) {
            top[j] = t.corners[0][j] * (1.0f - spot.at[0] - spot.at[1]) + t.corners[1][j] * spot.at[0] +
                     t.corners[2][j] * spot.at[1];
        }
        const float probe = kVineFloorProbe / outward;
        float rootY;
        if (!mFloorIndex.RootBelow(*frame.params, top[0] + t.normal[0] * probe, top[1], top[2] + t.normal[2] * probe,
                                   rootY)) {
            rootY = bottom;
        }
        spot.height = std::max(top[1] - rootY, 2.0f);
        const float chance = density * std::min(1.0f, kVineSureHeight / spot.height);
        if (spot.height > s.vineHeight || roll >= chance || roll >= chance * VineAmountAt(material, t, spot.at)) {
            continue;
        }
        const float dx = top[0] - frame.eye[0], dy = top[1] - frame.eye[1], dz = top[2] - frame.eye[2];
        if (dx * dx + dy * dy + dz * dz >= plant.reach * plant.reach) {
            continue;
        }
        spot.root[0] = top[0];
        spot.root[1] = rootY;
        spot.root[2] = top[2];
        spot.draws = shows;
        out.push_back(spot);
    }
}

// The plants of the spots that draw, in a draw for each batch
void PostFxOGL::AddVineInstances(const std::vector<VineSpot>& spots, WallInstances& out) {
    for (const VineSpot& spot : spots) {
        if (!spot.draws) {
            continue;
        }
        if (out.draws.empty() || out.draws.back().batch != spot.batch) {
            out.draws.push_back({ spot.batch, out.clumps.size() / 4, 0 });
        }
        out.draws.back().instances++;
        AddVinePlant(spot, out.clumps);
    }
}

// Leaves keep room from other stems' leaves: every leaf of the plants within reach, on screen or not, claims room in
// the claim map, then each cell's leaf is marked in the keep map where a stronger claim from another stem crowds it.
// The vines the next world draws read both. They are made again only when the plants or their settings change. False
// where there are none.
bool PostFxOGL::KeepLeavesApart(const PostFxFrame& frame) {
    if (!Ready(mLeafClaimsProgram) || !Ready(mLeafKeepProgram)) {
        return false;
    }
    UpdateVineSpots(frame);
    mVineClaims.clear();
    for (const VineSpot& spot : mVineSpots) {
        AddVinePlant(spot, mVineClaims);
    }
    if (mVineClaims.empty()) {
        return false;
    }
    const std::array<float, 6> settings = LeafRoomSettings(frame.params->settings);
    const bool kept = mLeafClaims.fbo != 0 && mLeafKeep.fbo != 0;
    EnsureTarget(mLeafClaims, kLeafClaimsSize, kLeafClaimsSize, { GL_RGBA32UI }, true);
    EnsureTarget(mLeafKeep, kLeafClaimsSize, kLeafClaimsSize, { GL_R8 }, false);
    if (!mLeafClaims.complete || !mLeafKeep.complete) {
        return false;
    }
    if (!kept || !LeafMapsCurrent(settings)) {
        MakeLeafMaps(frame);
        mClaimedVines = mVineClaims;
        mClaimedSettings = settings;
    }
    return true;
}

bool PostFxOGL::LeafMapsCurrent(const std::array<float, 6>& settings) const {
    return mClaimedSettings == settings && mClaimedVines == mVineClaims;
}

void PostFxOGL::MakeLeafMaps(const PostFxFrame& frame) {
    EnsureWallBuffers();
    UploadWallTriangles(frame);
    glBindVertexArray(mWallVao);
    glBindBuffer(GL_ARRAY_BUFFER, mWallClumpVbo);
    glBufferData(GL_ARRAY_BUFFER, mVineClaims.size() * sizeof(int32_t), mVineClaims.data(), GL_STREAM_DRAW);
    glVertexAttribIPointer(0, 4, GL_INT, 4 * sizeof(int32_t), nullptr);
    glViewport(0, 0, kLeafClaimsSize, kLeafClaimsSize);
    SetPassState();
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    // Neither map is read while drawn into
    BindTexture(kUnitLeafClaims, 0);
    BindTexture(kUnitLeafKeep, 0);
    ClaimLeafRoom(frame);
    MarkKeptLeaves(frame);
}

// The vine uniforms and the wall triangles both passes read
void PostFxOGL::SetLeafRoomUniforms(Program& p, const PostFxFrame& frame) {
    const PostFxSettings& s = frame.params->settings;
    glUseProgram(p.id);
    SetPlantUniforms(p, frame, VinePlant(s).reach);
    SetVineUniforms(p, frame);
    glUniform1f(p.Loc("uLeafRoom"), LeafRoom(s));
    BindTexture(kUnitWallTris, mWallTris.id);
}

// One point for each leaf, into the texel of its cell, the strongest claim nearest so the depth test keeps it
void PostFxOGL::ClaimLeafRoom(const PostFxFrame& frame) {
    glBindFramebuffer(GL_FRAMEBUFFER, mLeafClaims.fbo);
    const GLuint noClaim[4] = { 0, 0, 0, 0 };
    glClearBufferuiv(GL_COLOR, 0, noClaim);
    glDepthMask(GL_TRUE);
    glClearBufferfi(GL_DEPTH_STENCIL, 0, 1.0f, 0);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    SetLeafRoomUniforms(mLeafClaimsProgram, frame);
    glDrawArraysInstanced(GL_POINTS, 0, kVineLeaves, (GLsizei)(mVineClaims.size() / 4));
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
}

// One point for each leaf again, which only its cell's leaf draws: 0 in its texel where it gives way
void PostFxOGL::MarkKeptLeaves(const PostFxFrame& frame) {
    glBindFramebuffer(GL_FRAMEBUFFER, mLeafKeep.fbo);
    const GLfloat kept[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
    glClearBufferfv(GL_COLOR, 0, kept);
    SetLeafRoomUniforms(mLeafKeepProgram, frame);
    BindTexture(kUnitLeafClaims, mLeafClaims.Color().id);
    glDrawArraysInstanced(GL_POINTS, 0, kVineLeaves, (GLsizei)(mVineClaims.size() / 4));
}

void PostFxOGL::EnsureWallBuffers() {
    if (mWallVao != 0) {
        return;
    }
    glGenTextures(1, &mWallTris.id);
    glBindTexture(GL_TEXTURE_2D, mWallTris.id);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glGenVertexArrays(1, &mWallVao);
    glGenBuffers(1, &mWallClumpVbo);
    glBindVertexArray(mWallVao);
    glBindBuffer(GL_ARRAY_BUFFER, mWallClumpVbo);
    glEnableVertexAttribArray(0);
    glVertexAttribDivisor(0, 1);
}

// Each corner in three texels, as the shader reads them: x y z u0, v0 u1 v1 and the shade's red, its green and blue.
// Uploaded again unless this world's plants uploaded the same walls.
void PostFxOGL::UploadWallTriangles(const PostFxFrame& frame) {
    if (mWallTrisSeen.Matches(frame)) {
        return;
    }
    mWallTrisSeen = { frame.world, frame.wallVertCount, true };
    const size_t texels = frame.wallVertCount * kWallCornerTexels;
    const int rows = (int)((texels + kWallTrisWidth - 1) / kWallTrisWidth);
    mWallTexels.assign((size_t)rows * kWallTrisWidth * 4, 0.0f);
    for (size_t v = 0; v < frame.wallVertCount; v++) {
        const float* in = frame.wallVerts + v * kPostFxGroundVertexFloats;
        std::copy(in, in + kPostFxGroundVertexFloats, mWallTexels.begin() + v * kWallCornerTexels * 4);
    }
    glBindTexture(GL_TEXTURE_2D, mWallTris.id);
    if (mWallTris.height != rows) {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, kWallTrisWidth, rows, 0, GL_RGBA, GL_FLOAT, mWallTexels.data());
        mWallTris.width = kWallTrisWidth;
        mWallTris.height = rows;
    } else {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, kWallTrisWidth, rows, GL_RGBA, GL_FLOAT, mWallTexels.data());
    }
}

void PostFxOGL::SetGrassUniforms(Program& p, const PostFxFrame& frame) {
    const PostFxParams& params = *frame.params;
    const PostFxSettings& s = params.settings;
    SetGroundPlantUniforms(p, frame, s.grassDistance);
    glUniform1f(p.Loc("uHeight"), s.grassHeight);
    glUniform1f(p.Loc("uWidth"), s.grassWidth);
    glUniform1i(p.Loc("uBlades"), (int)std::lround(s.grassBlades));
    glUniform1f(p.Loc("uTaper"), std::max(s.grassTaper, 0.1f));
    glUniform1f(p.Loc("uSizeVariation"), std::clamp(s.grassSizeVariation, 0.0f, 1.0f));
    glUniform1f(p.Loc("uPatchSize"), std::max(s.grassPatchSize, 1.0f));
    glUniform1f(p.Loc("uLargeSize"), std::max(s.grassLargeSize, 1.0f));
    glUniform1f(p.Loc("uWind"), s.grassWind);
    glUniform3fv(p.Loc("uPlayerPos"), 1, params.playerPos);
}

// Each group draws only the cells and leaves its tiles can show
void PostFxOGL::DrawTileGroups(Program& p, const std::vector<GrassTileGroup>& groups, int tileCells, float cell) {
    glUniform1f(p.Loc("uCell"), cell);
    glUniform1f(p.Loc("uLargeKeep"), 0.0f);
    for (const GrassTileGroup& group : groups) {
        if (group.tiles.empty()) {
            continue;
        }
        glUniform1i(p.Loc("uCellStride"), group.stride);
        DrawGrassTiles(p, group.tiles, tileCells / group.stride, group.blades * kGrassBladeVerts);
    }
}

// Large clumps grow on a coarser grid of their own, a few cells to a tile, each kept by the chance that leaves as
// many as the setting's share of the fine grid's cells
void PostFxOGL::DrawLargeClumps(Program& p, const PostFxSettings& s) {
    const float chance = std::clamp(s.grassLargeClumps, 0.0f, 100.0f) / 100.0f;
    if (chance <= 0.0f) {
        return;
    }
    const int cells = std::clamp((int)std::ceil(kGrassTileCells * std::sqrt(chance)), 1, kGrassTileCells);
    glUniform1f(p.Loc("uCell"), kGrassTileSize / cells);
    glUniform1i(p.Loc("uCellStride"), 1);
    glUniform1f(p.Loc("uLargeKeep"), chance * kGrassTileCells * kGrassTileCells / (cells * cells));
    DrawGrassTiles(p, mGrassTiles, cells, kGrassClumpVerts);
}

// Each draw takes as many tiles as the shader holds, tileCells by tileCells clumps of them
void PostFxOGL::DrawGrassTiles(Program& p, const std::vector<float>& tiles, int tileCells, int clumpVerts) {
    const int tileCount = (int)tiles.size() / 2;
    const int clumpsPerTile = tileCells * tileCells;
    const int clumpsPerInstance = clumpsPerTile % kGrassClumpsPerInstance == 0 ? kGrassClumpsPerInstance : 1;
    glUniform1i(p.Loc("uTileCells"), tileCells);
    glUniform1i(p.Loc("uClumpVerts"), clumpVerts);
    glUniform1i(p.Loc("uInstanceClumps"), clumpsPerInstance);
    for (int first = 0; first < tileCount; first += kGrassTilesPerDraw) {
        int count = std::min(kGrassTilesPerDraw, tileCount - first);
        glUniform2fv(p.Loc("uTiles"), count, tiles.data() + first * 2);
        glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, clumpVerts * clumpsPerInstance,
                              count * clumpsPerTile / clumpsPerInstance);
    }
}

std::vector<float>& PostFxOGL::GroupFor(std::vector<GrassTileGroup>& groups, int stride, int blades) {
    for (GrassTileGroup& group : groups) {
        if (group.stride == stride && group.blades == blades) {
            return group.tiles;
        }
    }
    groups.push_back({ stride, blades, {} });
    return groups.back().tiles;
}

void PostFxOGL::ClearTileGroups(std::vector<GrassTileGroup>& groups) {
    for (GrassTileGroup& group : groups) {
        group.tiles.clear();
    }
}

bool PostFxOGL::AnyTiles(const std::vector<GrassTileGroup>& groups) {
    return std::any_of(groups.begin(), groups.end(), [](const GrassTileGroup& g) { return !g.tiles.empty(); });
}

} // namespace Fast
#endif
