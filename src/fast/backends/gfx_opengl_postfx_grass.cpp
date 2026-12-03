#ifdef ENABLE_OPENGL

#include "fast/backends/gfx_opengl_postfx.h"
#include "gfx_opengl_postfx_devtools.h"
#include "gfx_opengl_postfx_internal.h"

#include <algorithm>
#include <cmath>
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
constexpr float kGrassCell = 7.0f;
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
// Floats per floor corner: x, y, z, and whether the floor is grass
constexpr int kFloorVertexFloats = 4;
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

bool AnyGroundGrows(const PostFxFrame& frame) {
    return std::any_of(frame.groundBatches, frame.groundBatches + frame.groundBatchCount,
                       [](const PostFxGroundBatch& batch) { return batch.material.Grows(); });
}

// Grass grows on grass floors, and on any floor where a growth map says so
bool AnyGrassMayGrow(const PostFxFrame& frame) {
    return frame.params->numGrassFloorTris > 0 || AnyGroundGrows(frame);
}

// A growth map wraps as its texture does
void SetGrowthWrap(GLuint texture, const uint8_t wrap[2]) {
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, gfx_cm_to_opengl(wrap[0]));
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, gfx_cm_to_opengl(wrap[1]));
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
        std::to_string(kGrassFewerBlades[1]) + ")\n#define THIN_GROWTH " + std::to_string(kGrassThinGrowth) + "\n";
    return defines.c_str();
}

// The ground map is drawn at the end of the world, where the post-fx passes already leave the game framebuffer.
// Drawing it just before the grass would have a tile-based GPU store and reload the whole game framebuffer and
// G-buffer, which costs more than the grass. It also holds the world's ground whole, overlays and all.
void PostFxOGL::PreparePostFxGrass(const PostFxFrame& frame) {
    mGroundMapValid = false;
    if (frame.params == nullptr || frame.groundVertCount == 0 || !AnyGrassMayGrow(frame)) {
        return;
    }
    SavedState saved = SaveState();
    mDevTools->BeginPass(PostFxDevTools::kGroundMapPass);
    EnsureQuad();
    if (Ready(mGroundMapProgram) && Ready(mFloorProgram) && RenderGroundMap(frame)) {
        MarkGroundTiles(frame);
        mGroundMapValid = true;
        mGroundMapFloorsVersion = frame.params->floorsVersion;
    }
    mDevTools->EndPass(PostFxDevTools::kGroundMapPass);
    RestoreState(saved);
}

void PostFxOGL::DrawPostFxGrass(int fbId, const PostFxFrame& frame) {
    FramebufferOGL* target = Framebuffer(fbId);
    if (target == nullptr || frame.params == nullptr || !mGroundMapValid ||
        mGroundMapFloorsVersion != frame.params->floorsVersion) {
        return;
    }
    mTime = Seconds();
    SavedState saved = SaveState();
    mDevTools->BeginPass(PostFxDevTools::kGrassPass);
    EnsureQuad();
    if (Ready(mGrassProgram)) {
        DrawGrass(*target, frame);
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
    glVertexAttribPointer(0, kFloorVertexFloats, GL_FLOAT, GL_FALSE, kFloorVertexFloats * sizeof(float), nullptr);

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
        glBufferData(GL_ARRAY_BUFFER, (size_t)params.numFloorTris * 3 * kFloorVertexFloats * sizeof(float),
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
        for (int t = 0; t < 2; t++) {
            BindTexture(t == 0 ? kUnitGrowth0 : kUnitGrowth1, m.growth[t]);
            if (m.growth[t] != 0) {
                SetGrowthWrap(m.growth[t], m.wrap[t]);
            }
        }
        glUniform1f(p.Loc("uHasTex1"), m.textures[1] != 0 ? 1.0f : 0.0f);
        glUniform2f(p.Loc("uHasGrowth"), m.growth[0] != 0 ? 1.0f : 0.0f, m.growth[1] != 0 ? 1.0f : 0.0f);
        glUniform1f(p.Loc("uShare"), m.texture1Share);
        glUniform3fv(p.Loc("uTint"), 1, m.tint);
        glUniform1f(p.Loc("uOverlay"), m.overlay ? 1.0f : 0.0f);
        glDrawArrays(GL_TRIANGLES, (GLint)batch.firstVert, (GLsizei)batch.vertCount);
    }
}

// The tiles of the map some ground triangle's footprint touches, and the height range of the ground
void PostFxOGL::MarkGroundTiles(const PostFxFrame& frame) {
    GroundTiles& t = mGroundTiles;
    t.first[0] = (int)std::floor((mGroundMapCenter[0] - mGroundMapHalfSize) / kGrassTileSize);
    t.first[1] = (int)std::floor((mGroundMapCenter[2] - mGroundMapHalfSize) / kGrassTileSize);
    t.count = (int)std::ceil(2.0f * mGroundMapHalfSize / kGrassTileSize) + 1;
    t.hasGround.assign((size_t)t.count * t.count, 0);
    t.minY = 1e30f;
    t.maxY = -1e30f;
    for (size_t v = 0; v + 2 < frame.groundVertCount; v += 3) {
        const float* a = frame.groundVerts + v * kPostFxGroundVertexFloats;
        const float* b = a + kPostFxGroundVertexFloats;
        const float* c = b + kPostFxGroundVertexFloats;
        t.minY = std::min({ t.minY, a[1], b[1], c[1] });
        t.maxY = std::max({ t.maxY, a[1], b[1], c[1] });
        int x0, x1, z0, z1;
        TileRange(std::min({ a[0], b[0], c[0] }), std::max({ a[0], b[0], c[0] }), t.first[0], t.count, x0, x1);
        TileRange(std::min({ a[2], b[2], c[2] }), std::max({ a[2], b[2], c[2] }), t.first[1], t.count, z0, z1);
        for (int z = z0; z <= z1; z++) {
            for (int x = x0; x <= x1; x++) {
                t.hasGround[(size_t)z * t.count + x] = 1;
            }
        }
    }
}

// The tiles holding ground that lie within the grass's reach and show in the camera's view, each also grouped by the
// cells and blades its nearest point can show
void PostFxOGL::FindGrassTiles(const PostFxFrame& frame) {
    mGrassTiles.clear();
    for (GrassTileGroup& group : mGrassTileGroups) {
        group.tiles.clear();
    }
    const GroundTiles& t = mGroundTiles;
    const float reach = frame.params->settings.grassDistance;
    const float maxY = t.maxY + TallestClump(frame.params->settings);
    for (int z = 0; z < t.count; z++) {
        for (int x = 0; x < t.count; x++) {
            if (!t.hasGround[(size_t)z * t.count + x]) {
                continue;
            }
            float x0 = (t.first[0] + x) * kGrassTileSize, z0 = (t.first[1] + z) * kGrassTileSize;
            float x1 = x0 + kGrassTileSize, z1 = z0 + kGrassTileSize;
            const PostFxBounds bounds = { { x0, t.minY, z0 }, { x1, maxY, z1 } };
            const float distSq = PostFxDistanceSqXZ(x0, z0, x1, z1, frame.eye);
            if (distSq > reach * reach || !PostFxBoxVisible(&frame.viewProj[0][0], bounds, true)) {
                continue;
            }
            mGrassTiles.insert(mGrassTiles.end(), { x0, z0 });
            const float dist = std::sqrt(distSq);
            std::vector<float>& group = GroupFor(StrideAt(dist, reach), BladesAt(dist, frame.params->settings));
            group.insert(group.end(), { x0, z0 });
        }
    }
}

// Clumps of blades over the visible tiles, into the game framebuffer and the G-buffer attached to it
void PostFxOGL::DrawGrass(const FramebufferOGL& target, const PostFxFrame& frame) {
    FindGrassTiles(frame);
    if (mGrassTiles.empty()) {
        return;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, target.fbo);
    glViewport(frame.viewport[0], frame.viewport[1], frame.viewport[2], frame.viewport[3]);
    SetPassState();
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glDepthMask(GL_TRUE);
    // The G-buffer's targets may have been left masked by the last surface the game drew
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    SetGrassUniforms(mGrassProgram, frame);
    BindTexture(kUnitGroundColor, mGroundMap.colors[0].id);
    BindTexture(kUnitGroundData, mGroundMap.colors[1].id);
    BindTexture(kUnitGroundKinds, mGroundMap.colors[2].id);
    glBindVertexArray(mVao);
    DrawGrassGroups(mGrassProgram);
    DrawLargeClumps(mGrassProgram, frame.params->settings);
}

void PostFxOGL::SetGrassUniforms(Program& p, const PostFxFrame& frame) {
    const PostFxParams& params = *frame.params;
    const PostFxSettings& s = params.settings;
    SetViewUniforms(p, frame);
    glUniform1f(p.Loc("uFogOn"), frame.fogMul != 0.0f ? 1.0f : 0.0f);
    glUniform3fv(p.Loc("uMapCenter"), 1, mGroundMapCenter);
    glUniform1f(p.Loc("uMapHalfSize"), mGroundMapHalfSize);
    glUniform1f(p.Loc("uDensity"), std::clamp(s.grassDensity, 0.0f, 1.0f));
    glUniform1f(p.Loc("uHeight"), s.grassHeight);
    glUniform1f(p.Loc("uWidth"), s.grassWidth);
    glUniform1i(p.Loc("uBlades"), (int)std::lround(s.grassBlades));
    glUniform1f(p.Loc("uTaper"), std::max(s.grassTaper, 0.1f));
    glUniform1f(p.Loc("uSizeVariation"), std::clamp(s.grassSizeVariation, 0.0f, 1.0f));
    glUniform1f(p.Loc("uPatchSize"), std::max(s.grassPatchSize, 1.0f));
    glUniform1f(p.Loc("uLargeSize"), std::max(s.grassLargeSize, 1.0f));
    glUniform1f(p.Loc("uWind"), s.grassWind);
    glUniform1f(p.Loc("uReach"), s.grassDistance);
    glUniform3fv(p.Loc("uPlayerPos"), 1, params.playerPos);
}

// Each group draws only the cells and blades its tiles can show
void PostFxOGL::DrawGrassGroups(Program& p) {
    glUniform1f(p.Loc("uCell"), kGrassCell);
    glUniform1f(p.Loc("uLargeKeep"), 0.0f);
    for (const GrassTileGroup& group : mGrassTileGroups) {
        if (group.tiles.empty()) {
            continue;
        }
        glUniform1i(p.Loc("uCellStride"), group.stride);
        DrawGrassTiles(p, group.tiles, kGrassTileCells / group.stride, group.blades * kGrassBladeVerts);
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

std::vector<float>& PostFxOGL::GroupFor(int stride, int blades) {
    for (GrassTileGroup& group : mGrassTileGroups) {
        if (group.stride == stride && group.blades == blades) {
            return group.tiles;
        }
    }
    mGrassTileGroups.push_back({ stride, blades, {} });
    return mGrassTileGroups.back().tiles;
}

} // namespace Fast
#endif
