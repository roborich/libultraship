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
// least this far out of level for them to climb, as a share of their facing. Triangles facing down further than this
// share (45 degrees off level) are ceilings, which plants hang from in the air (the vine shader's CEILING_FACING).
constexpr float kVineFloorProbe = 6.0f;
constexpr float kVineSureHeight = 15.0f;
constexpr float kVineSteepest = 0.3f;
constexpr float kCeilingFacing = 0.7f;
// Hanging plants reach down from this share of the hanging length to all of it, stopping this far above the floor (and
// a leaf's size more, for the leaves below their tips), and don't grow shorter than the least
constexpr float kHangShortest = 0.35f;
constexpr float kHangClearance = 8.0f;
constexpr float kHangLeast = 6.0f;
// Plants spread over a triangle as evenly as an R2 sequence lays points, as the shader spreads moss
constexpr float kR2Step[2] = { 0.7548776662f, 0.5698402910f };
// An ivy leaf: two halves, each a strip from its middle to its edge over its stem's two rows and its blade's five
constexpr int kIvyLeafVerts = 2 * (2 * (2 + 5) + 2);
constexpr int kVineLeaves = kVineMainLeaves + (kVineStems - 1) * kVineBranchLeaves;
constexpr int kVineVerts = kVineStems * kVineStalkVerts + kVineLeaves * kIvyLeafVerts;
// The leaf claim map's texels a side, a power of two
constexpr int kLeafClaimsSize = 512;
// Placed plants' triangles' corners go to the shader in a float texture this many texels wide, three texels a corner
constexpr int kPlantTrisWidth = 1024;
constexpr int kPlantCornerTexels = 3;
static_assert(kPostFxGroundVertexFloats <= kPlantCornerTexels * 4);
// A wall corner's floats that place vines: its position and both textures' coordinates, before its shade
constexpr int kWallKeyFloats = 7;
// Wall triangles whose vine candidates are kept at most, before they are found again
constexpr size_t kVineCacheTriangles = 8192;

// How far vines reach out of their triangle's bounds: down to the floor they root on or as far as they hang, wandering
// off to the side, and their leaves
float VinePad(const PostFxSettings& s) {
    return std::max(s.vineHeight, s.vineHangLength) + s.vineLeafSize * 1.5f;
}

// A wall or ground triangle as captured: its corners, its area and which way it faces
struct PlantTriangle {
    const float* corners[3];
    float area;
    float normal[3];
};

PlantTriangle TriangleOf(const float* verts, int tri) {
    PlantTriangle t;
    for (int k = 0; k < 3; k++) {
        t.corners[k] = verts + ((size_t)tri * 3 + k) * kPostFxGroundVertexFloats;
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

PlantTriangle WallTriangleOf(const PostFxFrame& frame, int tri) {
    return TriangleOf(frame.wallVerts, tri);
}

// Whether the triangle, its bounds widened by pad, lies within reach of the eye, and how far off squared
bool TriangleNear(const PostFxFrame& frame, const PlantTriangle& t, float reach, float pad, PostFxBounds& bounds,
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
bool TriangleShows(const PostFxFrame& frame, const PlantTriangle& t, float reach, float pad, float& distSq) {
    PostFxBounds bounds;
    return TriangleNear(frame, t, reach, pad, bounds, distSq) && PostFxBoxVisible(&frame.viewProj[0][0], bounds, true);
}

// How much the growth maps grow vines at a point of a wall triangle, as shares of the way along its second and third
// sides, mixed as its textures are
float VineAmountAt(const PostFxGroundMaterial& m, const PlantTriangle& t, const float at[2]) {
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
uint32_t TriangleSeed(const PlantTriangle& t) {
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
float Outward(const PlantTriangle& t) {
    return std::sqrt(t.normal[0] * t.normal[0] + t.normal[2] * t.normal[2]);
}

// Facing down too far for plants to lie along it
bool IsCeiling(const PlantTriangle& t) {
    return t.normal[1] < -kCeilingFacing;
}

// Whether vines grow on the triangle: walls they climb or hang on, and ceilings they hang from; level ones facing up
// are floors
bool GrowsVines(const PlantTriangle& t) {
    return Outward(t) >= kVineSteepest || IsCeiling(t);
}

// The k'th of the spots spread over a triangle: where on it and the point there
void VineSpotOn(const PlantTriangle& t, uint32_t seed, int k, float at[2], float point[3]) {
    at[0] = Fract(HashUnit(seed, 0) + k * kR2Step[0]);
    at[1] = Fract(HashUnit(seed, 1) + k * kR2Step[1]);
    if (at[0] + at[1] > 1.0f) {
        at[0] = 1.0f - at[0];
        at[1] = 1.0f - at[1];
    }
    for (int j = 0; j < 3; j++) {
        point[j] = t.corners[0][j] * (1.0f - at[0] - at[1]) + t.corners[1][j] * at[0] + t.corners[2][j] * at[1];
    }
}

// The floor under a spot, or the water over it: looked for a little out from a wall, or straight under a ceiling
bool FloorUnder(const PostFxFloorIndex& floors, const PostFxParams& params, const PlantTriangle& t,
                const float point[3], float& floorY) {
    const float probe = IsCeiling(t) ? 0.0f : kVineFloorProbe / Outward(t);
    return floors.RootBelow(params, point[0] + t.normal[0] * probe, point[1], point[2] + t.normal[2] * probe, floorY);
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
uint64_t TriangleKey(const PlantTriangle& t, const PostFxGroundMaterial& m) {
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
        "\n#define PLANT_TRIS_WIDTH " + std::to_string(kPlantTrisWidth) + "\n#define CEILING_FACING " +
        std::to_string(kCeilingFacing) + "\n";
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
    const PlacedPlant moss = { kPostFxWallMoss, mossCellArea, MossReach(s), MossTallest(s), true };
    const PlacedPlant vines = VinePlant(s);
    const PlacedPlant grass = WallGrassPlant(s);
    for (PlantInstances* instances : { &mWallMoss, &mWallVines, &mWallGrass }) {
        instances->clumps.clear();
        instances->draws.clear();
    }
    if (s.moss && Ready(mWallMossProgram) && MossClumpsCurrent(true, s)) {
        FindPlantInstances(frame.wallBatches, frame.wallBatchCount, moss.flag, mWallMoss,
                           [&](int tri) { AddClumps(frame, frame.wallVerts, tri, moss, mWallMoss); });
    }
    if (s.vines && Ready(mWallVinesProgram)) {
        UpdateVineSpots(frame);
        AddVineInstances(mVineSpots, mWallVines);
    }
    if (PostFxWantsWallGrass(s) && Ready(mWallGrassProgram)) {
        FindPlantInstances(frame.wallBatches, frame.wallBatchCount, grass.flag, mWallGrass,
                           [&](int tri) { AddClumps(frame, frame.wallVerts, tri, grass, mWallGrass); });
    }
    if (mWallMoss.clumps.empty() && mWallVines.clumps.empty() && mWallGrass.clumps.empty()) {
        return;
    }
    EnsurePlantBuffers();
    UploadWallTriangles(frame);
    BeginPlantPass(target, frame);
    BindTexture(kUnitPlantTris, mWallTris.texture.id);
    glBindVertexArray(mPlantVao);
    glBindBuffer(GL_ARRAY_BUFFER, mPlantClumpVbo);
    if (!mWallMoss.clumps.empty()) {
        SetPlantUniforms(mWallMossProgram, frame, moss.reach);
        SetMossUniforms(mWallMossProgram, frame);
        SetSurfaceLightUniforms(mWallMossProgram, frame);
        BindMossClumps(mWallMossProgram);
        DrawPlantInstances(mWallMossProgram, frame.wallBatches, mWallMoss, kMossLeaves * kGrassBladeVerts,
                           kGrassClumpsPerInstance, s.mossSurfaceColor != 0);
    }
    if (!mWallVines.clumps.empty()) {
        SetPlantUniforms(mWallVinesProgram, frame, vines.reach);
        SetVineUniforms(mWallVinesProgram, frame);
        glUniform1f(mWallVinesProgram.Loc("uLeafRoom"), mLeafRoom);
        BindTexture(kUnitLeafClaims, mLeafClaims.Color().id);
        BindTexture(kUnitLeafKeep, mLeafKeep.Color().id);
        SetSurfaceLightUniforms(mWallVinesProgram, frame);
        DrawPlantInstances(mWallVinesProgram, frame.wallBatches, mWallVines, kVineVerts, 1, false);
    }
    if (!mWallGrass.clumps.empty()) {
        SetPlantUniforms(mWallGrassProgram, frame, grass.reach);
        SetWallGrassUniforms(mWallGrassProgram, frame);
        SetSurfaceLightUniforms(mWallGrassProgram, frame);
        DrawPlantInstances(mWallGrassProgram, frame.wallBatches, mWallGrass, kGrassClumpVerts, kGrassClumpsPerInstance,
                           true);
    }
}

// Clumps as far apart as the ground's grass grows them, as far off as it reaches, their blades reaching out of their
// triangles by up to their length
PostFxOGL::PlacedPlant PostFxOGL::WallGrassPlant(const PostFxSettings& s) {
    return { kPostFxWallGrass, kGrassCell * kGrassCell, s.grassDistance, s.grassHeight * 1.5f, true };
}

// Grass on walls is the grass's own. Near a wall's top it finds the ground behind it on the ground map, where that is
// current.
void PostFxOGL::SetWallGrassUniforms(Program& p, const PostFxFrame& frame) {
    const bool ground = GroundMapCurrent(frame);
    glUniform3fv(p.Loc("uMapCenter"), 1, mGroundMapKey.center.data());
    glUniform1f(p.Loc("uMapHalfSize"), mGroundMapKey.halfSize);
    glUniform1f(p.Loc("uHasGroundMap"), ground ? 1.0f : 0.0f);
    BindTexture(kUnitGroundData, ground ? mGroundMap.colors[1].id : 0);
    SetGrassBladeUniforms(p, frame.params->settings);
}

void PostFxOGL::SetVineUniforms(Program& p, const PostFxFrame& frame) {
    const PostFxSettings& s = frame.params->settings;
    glUniform4f(p.Loc("uVineStems"), s.vineWinding, std::clamp(s.vineWandering, 0.0f, 1.0f),
                std::clamp(s.vineSplits, 0.0f, 1.0f), s.vineStalkWidth);
    glUniform2f(p.Loc("uVineLeaves"), s.vineLeafSize, std::max(s.vineLeafSpacing, 0.5f));
    glUniform3f(p.Loc("uVineSway"), s.vineWind, std::clamp(s.vineStiffness, 0.0f, 1.0f),
                std::clamp(s.vineBounce, 0.0f, 1.0f));
    glUniform1f(p.Loc("uVineHangSway"), std::max(s.vineHangSway, 0.0f));
}

// Plants on walls are lit as the grass is where the game lights their wall, and shadowed as their wall is
void PostFxOGL::SetSurfaceLightUniforms(Program& p, const PostFxFrame& frame) {
    glUniform3fv(p.Loc("uAmbientColor"), 1, frame.params->ambientColor);
    glUniform3fv(p.Loc("uLightColor"), 1, frame.params->lightColor);
    glUniform3fv(p.Loc("uLightDir"), 1, frame.params->lightDir);
    glUniform1f(p.Loc("uOnWall"), 1.0f);
}

// The program's uniforms are set; its instances go to the bound buffer and draw a batch at a time. Plants that take
// their surface's colors (grass on walls, and moss set to) read its textures.
void PostFxOGL::DrawPlantInstances(Program& p, const PostFxGroundBatch* batches, const PlantInstances& instances,
                                   int clumpVerts, int clumpsPerInstance, bool surfaceColors) {
    glUniform1i(p.Loc("uClumpVerts"), clumpVerts);
    glBufferData(GL_ARRAY_BUFFER, instances.clumps.size() * sizeof(int32_t), instances.clumps.data(), GL_STREAM_DRAW);
    for (const PlantDraw& draw : instances.draws) {
        const PostFxGroundMaterial& material = batches[draw.batch].material;
        BindGrowthMaps(p, material);
        if (surfaceColors) {
            BindTexture(kUnitGroundTex0, material.textures[0]);
            BindTexture(kUnitGroundTex1, material.textures[1]);
            glUniform1f(p.Loc("uHasTex1"), material.textures[1] != 0 ? 1.0f : 0.0f);
        }
        glUniform1f(p.Loc("uSurfaceLit"), material.lit ? 1.0f : 0.0f);
        // No base instance before GL 4.2 and in GLES, so the instance data is pointed at instead
        glVertexAttribIPointer(0, 4, GL_INT, 4 * sizeof(int32_t), (void*)(draw.firstInstance * 4 * sizeof(int32_t)));
        glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, clumpsPerInstance * clumpVerts, (GLsizei)draw.instances);
    }
}

// A triangle's clumps within reach that show: every one, or for plants that thin out, every second or fourth further
// off
void PostFxOGL::AddClumps(const PostFxFrame& frame, const float* verts, int tri, const PlacedPlant& plant,
                          PlantInstances& out) {
    const PlantTriangle t = TriangleOf(verts, tri);
    float distSq;
    if (!TriangleShows(frame, t, plant.reach, plant.pad, distSq)) {
        return;
    }
    const int clumps = (int)std::ceil(t.area / plant.cellArea);
    const int step = plant.thin ? StrideAt(std::sqrt(distSq), plant.reach) : 1;
    for (int first = 0; first < clumps; first += kGrassClumpsPerInstance * step) {
        out.clumps.insert(out.clumps.end(), { tri, first, clumps, step });
    }
}

// Where vines grow and how far off
PostFxOGL::PlacedPlant PostFxOGL::VinePlant(const PostFxSettings& s) {
    return { kPostFxWallVines, kVineCellArea, std::max(s.vineDistance, 1.0f), VinePad(s), false };
}

// A spot's plant as the vine shaders read it: its triangle (-1 - it for one hanging), where on it, and the height its
// stem ends at
void PostFxOGL::AddVinePlant(const VineSpot& spot, std::vector<int32_t>& out) {
    const int32_t tri = spot.hangs ? -1 - spot.tri : spot.tri;
    out.insert(out.end(), { tri, FloatBits(spot.at[0]), FloatBits(spot.at[1]), FloatBits(spot.endY) });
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
void PostFxOGL::FindVineSpots(const PostFxFrame& frame, const PlacedPlant& plant, std::vector<VineSpot>& out) {
    out.clear();
    for (size_t b = 0; b < frame.wallBatchCount; b++) {
        const PostFxGroundBatch& batch = frame.wallBatches[b];
        if ((batch.material.placedPlants & plant.flag) == 0) {
            continue;
        }
        for (size_t v = batch.firstVert; v + 2 < batch.firstVert + batch.vertCount; v += 3) {
            AddVineSpots(frame, b, (int)(v / 3), plant, out);
        }
    }
}

// Ivy on a wall or ceiling triangle within reach: its candidates within reach, each the top of a plant. Triangles off
// screen add theirs too, so their leaves claim room, and which leaves grow doesn't change as the view turns.
void PostFxOGL::AddVineSpots(const PostFxFrame& frame, size_t batch, int tri, const PlacedPlant& plant,
                             std::vector<VineSpot>& out) {
    const PlantTriangle t = WallTriangleOf(frame, tri);
    PostFxBounds bounds;
    float distSq;
    if (!GrowsVines(t) || !TriangleNear(frame, t, plant.reach, plant.pad, bounds, distSq)) {
        return;
    }
    const bool shows = PostFxBoxVisible(&frame.viewProj[0][0], bounds, true);
    const uint64_t key = TriangleKey(t, frame.wallBatches[batch].material);
    for (const VineCandidate& c : VineCandidatesOf(frame, batch, tri, key)) {
        const float dx = c.top[0] - frame.eye[0], dy = c.top[1] - frame.eye[1], dz = c.top[2] - frame.eye[2];
        if (dx * dx + dy * dy + dz * dz < plant.reach * plant.reach) {
            out.push_back({ batch, tri, { c.at[0], c.at[1] }, c.endY, c.hangs, shows });
        }
    }
}

// Emptied whenever what places the candidates changes, or too many triangles have gathered
void PostFxOGL::ValidateVineCandidates(const PostFxFrame& frame) {
    VineCandidateCache& c = mVineCandidates;
    const PostFxSettings& s = frame.params->settings;
    const uint64_t water = WaterKey(*frame.params);
    if (c.valid && c.floorsVersion == frame.params->floorsVersion && c.water == water && c.density == s.vineDensity &&
        c.height == s.vineHeight && c.hangDensity == s.vineHangDensity && c.hangLength == s.vineHangLength &&
        c.leafSize == s.vineLeafSize && c.triangles.size() <= kVineCacheTriangles) {
        return;
    }
    c.triangles.clear();
    c.floorsVersion = frame.params->floorsVersion;
    c.water = water;
    c.density = s.vineDensity;
    c.height = s.vineHeight;
    c.hangDensity = s.vineHangDensity;
    c.hangLength = s.vineHangLength;
    c.leafSize = s.vineLeafSize;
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

// Of the spots spread over a wall or ceiling triangle, each grows a plant by a chance of the growth map's amount there
void PostFxOGL::FindVineCandidates(const PostFxFrame& frame, size_t batch, int tri,
                                   std::vector<VineCandidate>& out) const {
    const PlantTriangle t = WallTriangleOf(frame, tri);
    const bool ceiling = IsCeiling(t);
    const PostFxGroundMaterial& material = frame.wallBatches[batch].material;
    const PostFxSettings& s = frame.params->settings;
    const float best = std::clamp(ceiling ? s.vineHangDensity : std::max(s.vineDensity, s.vineHangDensity), 0.0f, 1.0f);
    const uint32_t seed = TriangleSeed(t);
    const int spots = (int)std::ceil(t.area / kVineCellArea);
    for (int k = 0; k < spots; k++) {
        // Rolled first, against the best chance a spot can have, so most spots stop before their lookups
        const uint32_t spotSeed = seed + (uint32_t)k * 0x9E3779B9u;
        const float roll = HashUnit(spotSeed, 2);
        if (roll >= best) {
            continue;
        }
        VineCandidate c;
        VineSpotOn(t, seed, k, c.at, c.top);
        float floorY;
        const bool floorFound = FloorUnder(mFloorIndex, *frame.params, t, c.top, floorY);
        const float chance = PlaceVine(s, ceiling, floorFound, floorY, HashUnit(spotSeed, 3), c);
        if (roll < chance && roll < chance * VineAmountAt(material, t, c.at)) {
            out.push_back(c);
        }
    }
}

// A spot on a wall within Vine Height of the floor below tops a plant climbing from that floor, by a chance that falls
// the higher above it the spot is, so fewer stems climb higher. Higher up, where no floor lies below, and on ceilings,
// a plant hangs from the spot instead, as far as a share (pick) of the hanging length, stopping short of any floor.
// Returns the chance it grows, 0 where there's no room to hang.
float PostFxOGL::PlaceVine(const PostFxSettings& s, bool ceiling, bool floorFound, float floorY, float pick,
                           VineCandidate& c) {
    const float height = floorFound ? std::max(c.top[1] - floorY, 2.0f) : INFINITY;
    if (!ceiling && height <= s.vineHeight) {
        c.hangs = false;
        c.endY = c.top[1] - height;
        return std::clamp(s.vineDensity, 0.0f, 1.0f) * std::min(1.0f, kVineSureHeight / height);
    }
    const float clearance = kHangClearance + std::max(s.vineLeafSize, 0.0f);
    const float length =
        std::min(s.vineHangLength * (kHangShortest + (1.0f - kHangShortest) * pick), height - clearance);
    c.hangs = true;
    c.endY = c.top[1] - length;
    return length >= kHangLeast ? std::clamp(s.vineHangDensity, 0.0f, 1.0f) : 0.0f;
}

// The plants of the spots that draw, in a draw for each batch
void PostFxOGL::AddVineInstances(const std::vector<VineSpot>& spots, PlantInstances& out) {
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
    EnsurePlantBuffers();
    UploadWallTriangles(frame);
    glBindVertexArray(mPlantVao);
    glBindBuffer(GL_ARRAY_BUFFER, mPlantClumpVbo);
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
    BindTexture(kUnitPlantTris, mWallTris.texture.id);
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

void PostFxOGL::EnsurePlantBuffers() {
    if (mPlantVao != 0) {
        return;
    }
    glGenVertexArrays(1, &mPlantVao);
    glGenBuffers(1, &mPlantClumpVbo);
    glBindVertexArray(mPlantVao);
    glBindBuffer(GL_ARRAY_BUFFER, mPlantClumpVbo);
    glEnableVertexAttribArray(0);
    glVertexAttribDivisor(0, 1);
}

// Uploaded again unless this world's plants uploaded the same walls
void PostFxOGL::UploadWallTriangles(const PostFxFrame& frame) {
    if (mWallTrisSeen.Matches(frame)) {
        return;
    }
    mWallTrisSeen = { frame.world, frame.wallVertCount, true };
    UploadTriangles(mWallTris, frame.wallVerts, frame.wallVertCount);
}

// Each corner in three texels, as the plants' shaders read them: x y z u0, v0 u1 v1 and the shade's red, its green and
// blue. Not sent again when they're the ones last sent.
void PostFxOGL::UploadTriangles(TriangleTexture& tris, const float* verts, size_t vertCount) {
    const size_t texels = vertCount * kPlantCornerTexels;
    const int rows = std::max((int)((texels + kPlantTrisWidth - 1) / kPlantTrisWidth), 1);
    mTriangleTexels.assign((size_t)rows * kPlantTrisWidth * 4, 0.0f);
    for (size_t v = 0; v < vertCount; v++) {
        const float* in = verts + v * kPostFxGroundVertexFloats;
        std::copy(in, in + kPostFxGroundVertexFloats, mTriangleTexels.begin() + v * kPlantCornerTexels * 4);
    }
    Texture& tex = tris.texture;
    if (tex.id != 0 && mTriangleTexels == tris.texels) {
        return;
    }
    if (tex.id == 0) {
        glGenTextures(1, &tex.id);
        glBindTexture(GL_TEXTURE_2D, tex.id);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    }
    glBindTexture(GL_TEXTURE_2D, tex.id);
    if (tex.height != rows) {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, kPlantTrisWidth, rows, 0, GL_RGBA, GL_FLOAT, mTriangleTexels.data());
        tex.width = kPlantTrisWidth;
        tex.height = rows;
    } else {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, kPlantTrisWidth, rows, GL_RGBA, GL_FLOAT, mTriangleTexels.data());
    }
    tris.texels.swap(mTriangleTexels);
}

} // namespace Fast
#endif
