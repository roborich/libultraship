#ifdef ENABLE_OPENGL

#include "fast/backends/gfx_opengl_postfx.h"
#include "fast/material_maps.h"
#include "gfx_opengl_postfx_devtools.h"
#include "gfx_opengl_postfx_internal.h"
#include "gfx_opengl_postfx_plants.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>

namespace Fast {

namespace {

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
// A wall corner's floats that place vines: its position and both textures' coordinates, before its shade
constexpr int kWallKeyFloats = 7;
// Wall triangles whose vine candidates are kept at most, before they are found again
constexpr size_t kVineCacheTriangles = 8192;
// Grass on walls: blades in a tuft, and the furthest above or below its spot the floor a blade roots on may lie
constexpr int kWallGrassBlades = 3;
constexpr float kWallGrassFurthest = 80.0f;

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

// How far a triangle faces out from the vertical, 0 for floors and ceilings
float Outward(const WallTriangle& t) {
    return std::sqrt(t.normal[0] * t.normal[0] + t.normal[2] * t.normal[2]);
}

// A 64-bit hash of a run of words
class KeyHash {
  public:
    void Add(uint32_t x) {
        mA = HashBits(mA ^ x);
        mB = HashBits(mB + x * 0x9E3779B9u);
    }
    void Add(const void* p) {
        const uint64_t bits = (uint64_t)(uintptr_t)p;
        Add((uint32_t)bits);
        Add((uint32_t)(bits >> 32));
    }
    uint64_t Value() const {
        return ((uint64_t)mA << 32) | mB;
    }

  private:
    uint32_t mA = 0x811C9DC5u;
    uint32_t mB = 0x2545F491u;
};

// What a wall triangle's vine candidates depend on: its corners' places and texture coordinates (not their shade, which
// lit walls change as lights flicker), and its growth maps and how they wrap and mix
uint64_t TriangleKey(const WallTriangle& t, const PostFxGroundMaterial& m) {
    KeyHash h;
    for (int k = 0; k < 3; k++) {
        for (int j = 0; j < kWallKeyFloats; j++) {
            h.Add((uint32_t)FloatBits(t.corners[k][j]));
        }
    }
    for (int i = 0; i < 2; i++) {
        h.Add(m.growthMaps[i]);
        h.Add((uint32_t)m.wrap[i][0] | (uint32_t)m.wrap[i][1] << 8);
    }
    h.Add((uint32_t)FloatBits(m.texture1Share));
    return h.Value();
}

// The water planes, which plants may root on and whose levels can change
uint64_t WaterKey(const PostFxParams& params) {
    KeyHash h;
    const int water = std::clamp(params.numWaterPlanes, 0, POSTFX_MAX_WATER_PLANES);
    h.Add((uint32_t)water);
    for (int i = 0; i < water; i++) {
        const PostFxWaterPlane& w = params.waterPlanes[i];
        for (float f : { w.minX, w.minZ, w.maxX, w.maxZ, w.y }) {
            h.Add((uint32_t)FloatBits(f));
        }
    }
    return h.Value();
}

// World units apart the middles of different stems' leaves keep, 0 where they may overlap
float LeafRoom(const PostFxSettings& s) {
    return std::max(s.vineLeafRoom, 0.0f) * s.vineLeafSize;
}

// The vine settings where leaves grow at rest, which the leaf maps are made with
std::array<float, 6> LeafRoomSettings(const PostFxSettings& s) {
    return { s.vineWinding, s.vineWandering, s.vineSplits, s.vineLeafSize, s.vineLeafSpacing, LeafRoom(s) };
}

} // namespace

// The vines' and wall grass's layout, with the plants' shared one
const char* WallShaderDefines() {
    static const std::string defines =
        std::string(GrassShaderDefines()) + "#define VINE_ROWS " + std::to_string(kVineRows) + "\n#define VINE_STEMS " +
        std::to_string(kVineStems) + "\n#define VINE_MAIN_LEAVES " + std::to_string(kVineMainLeaves) +
        "\n#define VINE_BRANCH_LEAVES " + std::to_string(kVineBranchLeaves) + "\n#define IVY_LEAF_VERTS " +
        std::to_string(kIvyLeafVerts) + "\n#define LEAF_CLAIMS_SIZE " + std::to_string(kLeafClaimsSize) +
        "\n#define WALL_TRIS_WIDTH " + std::to_string(kWallTrisWidth) + "\n#define WALL_GRASS_BLADES " +
        std::to_string(kWallGrassBlades) + "\n#define WALL_GRASS_FURTHEST " + std::to_string(kWallGrassFurthest) + "\n";
    return defines.c_str();
}

// Whether vines grow on the frame's walls with their leaves kept apart
bool PostFxOGL::WantsLeafRoom(const PostFxFrame& frame) {
    return frame.params->settings.vines && LeafRoom(frame.params->settings) > 0.0f && frame.wallBatchCount > 0;
}

// Moss, vines and grass on the walls within their reach that show in the camera's view
void PostFxOGL::DrawWallPlants(const FramebufferOGL& target, const PostFxFrame& frame) {
    const PostFxSettings& s = frame.params->settings;
    // Moss: a plant to about every cell's area of a triangle, scattered evenly over it
    const float mossCellArea = MossSpacing(s) * MossSpacing(s);
    const WallPlant moss = { kPostFxWallMoss, mossCellArea, MossReach(s), MossTallest(s), true };
    const WallPlant vines = VinePlant(s);
    const WallPlant grass = WallGrassPlant(s);
    for (WallInstances* instances : { &mWallMoss, &mWallVines, &mWallGrass }) {
        instances->clumps.clear();
        instances->draws.clear();
    }
    if (s.moss && Ready(mWallMossProgram) && MossClumpsCurrent(true, s)) {
        FindWallInstances(frame, moss.flag, mWallMoss, [&](int tri) { AddWallClumps(frame, tri, moss, mWallMoss); });
    }
    if (s.vines && Ready(mWallVinesProgram)) {
        UpdateVineSpots(frame);
        AddVineInstances(mVineSpots, mWallVines);
    }
    if (PostFxWantsWallGrass(s) && Ready(mWallGrassProgram) && FloorMapCurrent(frame)) {
        FindWallInstances(frame, grass.flag, mWallGrass,
                          [&](int tri) { AddWallClumps(frame, tri, grass, mWallGrass); });
    }
    if (mWallMoss.clumps.empty() && mWallVines.clumps.empty() && mWallGrass.clumps.empty()) {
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
        BindMossClumps(mWallMossProgram);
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
    if (!mWallGrass.clumps.empty()) {
        SetPlantUniforms(mWallGrassProgram, frame, grass.reach);
        SetWallGrassUniforms(mWallGrassProgram, frame);
        SetWallLightUniforms(mWallGrassProgram, frame);
        DrawWallInstances(mWallGrassProgram, frame, mWallGrass, kWallGrassBlades * kGrassBladeVerts,
                          kGrassClumpsPerInstance);
    }
}

// Tufts to about every spacing's square of a triangle, as far off as the grass reaches. Blades reach from their spots
// to floors up to kWallGrassFurthest away, and hanging ones arc out over their wall's edge.
PostFxOGL::WallPlant PostFxOGL::WallGrassPlant(const PostFxSettings& s) {
    const float spacing = std::max(s.wallGrassSpacing, 1.0f);
    const float pad = kWallGrassFurthest + std::max(s.wallGrassOverhang, 0.0f) + s.grassHeight;
    return { kPostFxWallGrass, spacing * spacing, s.grassDistance, pad, true };
}

// Grass on walls is the grass's own, rooted on the floors' map
void PostFxOGL::SetWallGrassUniforms(Program& p, const PostFxFrame& frame) {
    const PostFxSettings& s = frame.params->settings;
    glUniform3fv(p.Loc("uMapCenter"), 1, mGroundMapCenter);
    glUniform1f(p.Loc("uMapHalfSize"), mGroundMapHalfSize);
    BindTexture(kUnitFloors, mFloorMap.Color().id);
    glUniform1f(p.Loc("uHeight"), s.grassHeight);
    glUniform1f(p.Loc("uWidth"), s.grassWidth);
    glUniform1f(p.Loc("uWind"), s.grassWind);
    glUniform1f(p.Loc("uOverhang"), std::max(s.wallGrassOverhang, 0.0f));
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
        // Grass on walls takes its wall's colors
        BindTexture(kUnitGroundTex0, material.textures[0]);
        BindTexture(kUnitGroundTex1, material.textures[1]);
        glUniform1f(p.Loc("uHasTex1"), material.textures[1] != 0 ? 1.0f : 0.0f);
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
    ValidateVineCandidates(frame);
    FindVineSpots(frame, VinePlant(frame.params->settings), mVineSpots);
    mVineSpotsSeen = { frame.world, frame.wallVertCount, true };
}

// The spots on the wall batches whose growth maps grow vines that may grow a plant, in the batches' order
void PostFxOGL::FindVineSpots(const PostFxFrame& frame, const WallPlant& plant, std::vector<VineSpot>& out) {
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

// Ivy on a wall triangle within reach: its candidates within reach, each the top of a plant. Triangles off screen add
// theirs too, so their leaves claim room, and which leaves grow doesn't change as the view turns.
void PostFxOGL::AddVineSpots(const PostFxFrame& frame, size_t batch, int tri, const WallPlant& plant,
                             std::vector<VineSpot>& out) {
    const WallTriangle t = WallTriangleOf(frame, tri);
    PostFxBounds bounds;
    float distSq;
    // Ceilings have no way up
    if (Outward(t) < kVineSteepest || !WallTriangleNear(frame, t, plant.reach, plant.pad, bounds, distSq)) {
        return;
    }
    const bool shows = PostFxBoxVisible(&frame.viewProj[0][0], bounds, true);
    const uint64_t key = TriangleKey(t, frame.wallBatches[batch].material);
    for (const VineCandidate& c : VineCandidatesOf(frame, batch, tri, key)) {
        const float dx = c.top[0] - frame.eye[0], dy = c.top[1] - frame.eye[1], dz = c.top[2] - frame.eye[2];
        if (dx * dx + dy * dy + dz * dz < plant.reach * plant.reach) {
            out.push_back({ batch, tri, { c.at[0], c.at[1] }, { c.top[0], c.rootY, c.top[2] }, c.height, shows });
        }
    }
}

// Emptied whenever what places the candidates changes, or too many triangles have gathered
void PostFxOGL::ValidateVineCandidates(const PostFxFrame& frame) {
    VineCandidateCache& c = mVineCandidates;
    const PostFxSettings& s = frame.params->settings;
    const uint64_t water = WaterKey(*frame.params);
    if (c.valid && c.floorsVersion == frame.params->floorsVersion && c.water == water && c.density == s.vineDensity &&
        c.height == s.vineHeight && c.triangles.size() <= kVineCacheTriangles) {
        return;
    }
    c.triangles.clear();
    c.floorsVersion = frame.params->floorsVersion;
    c.water = water;
    c.density = s.vineDensity;
    c.height = s.vineHeight;
    c.valid = true;
}

const std::vector<PostFxOGL::VineCandidate>& PostFxOGL::VineCandidatesOf(const PostFxFrame& frame, size_t batch,
                                                                         int tri, uint64_t key) {
    auto [it, added] = mVineCandidates.triangles.try_emplace(key);
    if (added) {
        FindVineCandidates(frame, batch, tri, it->second);
    }
    return it->second;
}

// Of the spots spread over a wall triangle, each is the top of a plant rooted on the floor below, or the water over it
// (at the triangle's foot with neither). It grows by a chance of the growth map's amount there that falls the higher
// above its root it is, so fewer stems climb higher.
void PostFxOGL::FindVineCandidates(const PostFxFrame& frame, size_t batch, int tri,
                                   std::vector<VineCandidate>& out) const {
    const WallTriangle t = WallTriangleOf(frame, tri);
    const float outward = Outward(t);
    const PostFxGroundMaterial& material = frame.wallBatches[batch].material;
    const PostFxSettings& s = frame.params->settings;
    const float density = std::clamp(s.vineDensity, 0.0f, 1.0f);
    const float bottom = std::min({ t.corners[0][1], t.corners[1][1], t.corners[2][1] });
    const uint32_t seed = TriangleSeed(t);
    const int spots = (int)std::ceil(t.area / kVineCellArea);
    for (int k = 0; k < spots; k++) {
        // Rolled first, against the best chance a spot can have, so most spots stop before their lookups
        const float roll = HashUnit(seed + (uint32_t)k * 0x9E3779B9u, 2);
        if (roll >= density) {
            continue;
        }
        VineCandidate c;
        c.at[0] = Fract(HashUnit(seed, 0) + k * kR2Step[0]);
        c.at[1] = Fract(HashUnit(seed, 1) + k * kR2Step[1]);
        if (c.at[0] + c.at[1] > 1.0f) {
            c.at[0] = 1.0f - c.at[0];
            c.at[1] = 1.0f - c.at[1];
        }
        for (int j = 0; j < 3; j++) {
            c.top[j] =
                t.corners[0][j] * (1.0f - c.at[0] - c.at[1]) + t.corners[1][j] * c.at[0] + t.corners[2][j] * c.at[1];
        }
        const float probe = kVineFloorProbe / outward;
        if (!mFloorIndex.RootBelow(*frame.params, c.top[0] + t.normal[0] * probe, c.top[1],
                                   c.top[2] + t.normal[2] * probe, c.rootY)) {
            c.rootY = bottom;
        }
        c.height = std::max(c.top[1] - c.rootY, 2.0f);
        const float chance = density * std::min(1.0f, kVineSureHeight / c.height);
        if (c.height <= s.vineHeight && roll < chance && roll < chance * VineAmountAt(material, t, c.at)) {
            out.push_back(c);
        }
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
// The vines the next world draws read both, by mLeafRoom, which stays 0 where there are none. They are made again only
// when the plants or their settings change.
void PostFxOGL::KeepLeavesApart(const PostFxFrame& frame) {
    if (Ready(mLeafClaimsProgram) && Ready(mLeafKeepProgram) && MakeLeafMapsIfChanged(frame)) {
        mLeafRoom = LeafRoom(frame.params->settings);
    }
}

// False where no plant within reach grows leaves, or the maps can't be made
bool PostFxOGL::MakeLeafMapsIfChanged(const PostFxFrame& frame) {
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

} // namespace Fast
#endif
