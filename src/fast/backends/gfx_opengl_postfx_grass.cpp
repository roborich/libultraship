#ifdef ENABLE_OPENGL

#include "fast/backends/gfx_opengl_postfx.h"
#include "gfx_opengl_postfx_devtools.h"
#include "gfx_opengl_postfx_internal.h"

#include <algorithm>
#include <cmath>

namespace Fast {

namespace {

// The ground map covers the grass's reach around the camera at this many texels a side, with a margin for the camera
// to move by before the next frame's grass reads it
constexpr int kGroundMapSize = 1024;
constexpr float kGroundMapMargin = 1.15f;
// Ground this far above or below the camera still lands on the map
constexpr float kGroundMapDepthRange = 4000.0f;
// What the map holds where no ground was drawn; under kNoGround in the grass shader
constexpr float kNoGroundHeight = -30000.0f;
// World units between clumps on the grid they grow on, and cells along a side of the tiles the grid is culled in
constexpr float kGrassCell = 7.0f;
constexpr int kGrassTileCells = 16;
// Tiles one draw takes; the size of uTiles in the grass shader
constexpr int kGrassTilesPerDraw = 128;
// Strip vertices of a clump: 8 blades of 9 (CLUMP_VERTS in the grass shader), and clumps an instance draws
// (CLUMPS_PER_INSTANCE). A tile's clumps divide evenly among its instances.
constexpr int kGrassClumpVerts = 8 * 9;
constexpr int kGrassClumpsPerInstance = 16;
static_assert(kGrassTileCells * kGrassTileCells % kGrassClumpsPerInstance == 0);
constexpr float kGrassTileSize = kGrassCell * kGrassTileCells;

} // namespace

// The ground map is drawn at the end of the world, where the post-fx passes already leave the game framebuffer.
// Drawing it just before the grass would have a tile-based GPU store and reload the whole game framebuffer and
// G-buffer, which costs more than the grass. It also holds the world's ground whole, overlays and all.
void PostFxOGL::PreparePostFxGrass(const PostFxFrame& frame) {
    mGroundMapValid = false;
    if (frame.params == nullptr || frame.groundVertCount == 0) {
        return;
    }
    SavedState saved = SaveState();
    EnsureQuad();
    if (Ready(mGroundMapProgram) && Ready(mGrassFloorProgram) && RenderGroundMap(frame)) {
        MarkGroundTiles(frame);
        mGroundMapValid = true;
    }
    RestoreState(saved);
}

void PostFxOGL::DrawPostFxGrass(int fbId, const PostFxFrame& frame) {
    FramebufferOGL* target = Framebuffer(fbId);
    if (target == nullptr || frame.params == nullptr || !mGroundMapValid) {
        return;
    }
    mTime = Seconds();
    SavedState saved = SaveState();
    mDevTools->BeginGrass();
    EnsureQuad();
    if (Ready(mGrassProgram)) {
        DrawGrass(*target, frame);
    }
    mDevTools->EndGrass();
    RestoreState(saved);
}

void PostFxOGL::EnsureGroundBuffers() {
    if (mGroundVao != 0) {
        return;
    }
    glGenVertexArrays(1, &mGrassFloorVao);
    glGenBuffers(1, &mGrassFloorVbo);
    glBindVertexArray(mGrassFloorVao);
    glBindBuffer(GL_ARRAY_BUFFER, mGrassFloorVbo);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float), nullptr);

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
}

// The ground around the camera, drawn from straight above: solid ground first, then the overlays laid over it
bool PostFxOGL::RenderGroundMap(const PostFxFrame& frame) {
    EnsureTarget(mGroundMap, kGroundMapSize, kGroundMapSize, { GL_RGBA8, GL_RGBA16F }, true);
    EnsureTarget(mGrassFloorMap, kGroundMapSize, kGroundMapSize, { GL_R16F }, false);
    if (!mGroundMap.complete || !mGrassFloorMap.complete) {
        return false;
    }
    // Centered on the camera, snapped to whole texels so the map doesn't shimmer as it moves
    mGroundMapHalfSize = std::max(frame.params->settings.grassDistance, 100.0f) * kGroundMapMargin;
    float texel = 2.0f * mGroundMapHalfSize / kGroundMapSize;
    mGroundMapCenter[0] = std::floor(frame.eye[0] / texel) * texel;
    mGroundMapCenter[1] = frame.eye[1];
    mGroundMapCenter[2] = std::floor(frame.eye[2] / texel) * texel;

    EnsureGroundBuffers();
    glViewport(0, 0, kGroundMapSize, kGroundMapSize);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_CULL_FACE);
    DrawGrassFloors(*frame.params);

    glBindBuffer(GL_ARRAY_BUFFER, mGroundVbo);
    glBufferData(GL_ARRAY_BUFFER, frame.groundVertCount * kPostFxGroundVertexFloats * sizeof(float), frame.groundVerts,
                 GL_STREAM_DRAW);

    glBindFramebuffer(GL_FRAMEBUFFER, mGroundMap.fbo);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glDepthMask(GL_TRUE);
    const GLfloat noColor[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    const GLfloat noGround[4] = { kNoGroundHeight, 0.0f, 0.0f, 0.0f };
    glClearBufferfv(GL_COLOR, 0, noColor);
    glClearBufferfv(GL_COLOR, 1, noGround);
    glClear(GL_DEPTH_BUFFER_BIT);

    glUseProgram(mGroundMapProgram.id);
    glUniform3fv(mGroundMapProgram.Loc("uMapCenter"), 1, mGroundMapCenter);
    glUniform1f(mGroundMapProgram.Loc("uMapHalfSize"), mGroundMapHalfSize);
    glUniform1f(mGroundMapProgram.Loc("uMapDepthRange"), kGroundMapDepthRange);
    BindTexture(kUnitGrassFloor, mGrassFloorMap.Color().id);
    glBindVertexArray(mGroundVao);
    DrawGroundBatches(frame, false);

    // Overlays cover the ground's color and grass but leave its height, and lie on the ground they cover
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glColorMaski(0, GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE);
    glColorMaski(1, GL_FALSE, GL_TRUE, GL_FALSE, GL_FALSE);
    glDepthMask(GL_FALSE);
    glDepthFunc(GL_LEQUAL);
    glEnable(GL_POLYGON_OFFSET_FILL);
    glPolygonOffset(-1.0f, -8.0f);
    DrawGroundBatches(frame, true);
    glDisable(GL_POLYGON_OFFSET_FILL);
    glColorMaski(0, GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glColorMaski(1, GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDisable(GL_BLEND);
    glDepthFunc(GL_LESS);
    return true;
}

// The grass floors' heights, the highest where they overlap
void PostFxOGL::DrawGrassFloors(const PostFxParams& params) {
    glBindFramebuffer(GL_FRAMEBUFFER, mGrassFloorMap.fbo);
    const GLfloat noFloor[4] = { kNoGroundHeight, 0.0f, 0.0f, 0.0f };
    glClearBufferfv(GL_COLOR, 0, noFloor);
    glBindBuffer(GL_ARRAY_BUFFER, mGrassFloorVbo);
    glBufferData(GL_ARRAY_BUFFER, (size_t)params.numGrassFloorTris * 9 * sizeof(float), params.grassFloorTris,
                 GL_STREAM_DRAW);
    glUseProgram(mGrassFloorProgram.id);
    glUniform3fv(mGrassFloorProgram.Loc("uMapCenter"), 1, mGroundMapCenter);
    glUniform1f(mGrassFloorProgram.Loc("uMapHalfSize"), mGroundMapHalfSize);
    SetWaterUniforms(mGrassFloorProgram, params);
    glBindVertexArray(mGrassFloorVao);
    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendEquation(GL_MAX);
    glDrawArrays(GL_TRIANGLES, 0, params.numGrassFloorTris * 3);
    glBlendEquation(GL_FUNC_ADD);
    glDisable(GL_BLEND);
}

void PostFxOGL::DrawGroundBatches(const PostFxFrame& frame, bool overlays) {
    Program& p = mGroundMapProgram;
    for (size_t i = 0; i < frame.groundBatchCount; i++) {
        const PostFxGroundBatch& batch = frame.groundBatches[i];
        const PostFxGroundMaterial& m = batch.material;
        if (m.overlay != overlays || m.textures[0] == 0) {
            continue;
        }
        BindTexture(kUnitScene, m.textures[0]);
        BindTexture(kUnitDepth, m.textures[1]);
        glUniform1f(p.Loc("uHasTex1"), m.textures[1] != 0 ? 1.0f : 0.0f);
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
        int x0 = (int)std::floor(std::min({ a[0], b[0], c[0] }) / kGrassTileSize) - t.first[0];
        int x1 = (int)std::floor(std::max({ a[0], b[0], c[0] }) / kGrassTileSize) - t.first[0];
        int z0 = (int)std::floor(std::min({ a[2], b[2], c[2] }) / kGrassTileSize) - t.first[1];
        int z1 = (int)std::floor(std::max({ a[2], b[2], c[2] }) / kGrassTileSize) - t.first[1];
        for (int z = std::max(z0, 0); z <= std::min(z1, t.count - 1); z++) {
            for (int x = std::max(x0, 0); x <= std::min(x1, t.count - 1); x++) {
                t.hasGround[(size_t)z * t.count + x] = 1;
            }
        }
    }
}

// The tiles holding ground that lie within the grass's reach and show in the camera's view
void PostFxOGL::FindGrassTiles(const PostFxFrame& frame) {
    mGrassTiles.clear();
    const GroundTiles& t = mGroundTiles;
    const float reach = frame.params->settings.grassDistance;
    const float maxY = t.maxY + frame.params->settings.grassHeight * 2.0f;
    for (int z = 0; z < t.count; z++) {
        for (int x = 0; x < t.count; x++) {
            if (!t.hasGround[(size_t)z * t.count + x]) {
                continue;
            }
            float x0 = (t.first[0] + x) * kGrassTileSize, z0 = (t.first[1] + z) * kGrassTileSize;
            // Nearest point of the tile to the camera, across the ground
            float dx = std::max({ x0 - frame.eye[0], 0.0f, frame.eye[0] - (x0 + kGrassTileSize) });
            float dz = std::max({ z0 - frame.eye[2], 0.0f, frame.eye[2] - (z0 + kGrassTileSize) });
            const PostFxBounds bounds = { { x0, t.minY, z0 }, { x0 + kGrassTileSize, maxY, z0 + kGrassTileSize } };
            if (dx * dx + dz * dz > reach * reach || !PostFxBoxVisible(&frame.viewProj[0][0], bounds, true)) {
                continue;
            }
            mGrassTiles.push_back(x0);
            mGrassTiles.push_back(z0);
        }
    }
}

// Clumps of blades over the visible tiles, into the game framebuffer and the G-buffer attached to it
void PostFxOGL::DrawGrass(const FramebufferOGL& target, const PostFxFrame& frame) {
    FindGrassTiles(frame);
    if (mGrassTiles.empty()) {
        return;
    }
    const PostFxParams& params = *frame.params;
    const PostFxSettings& s = params.settings;
    Program& p = mGrassProgram;
    glBindFramebuffer(GL_FRAMEBUFFER, target.fbo);
    glViewport(frame.viewport[0], frame.viewport[1], frame.viewport[2], frame.viewport[3]);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glDepthMask(GL_TRUE);
    // The G-buffer's targets may have been left masked by the last surface the game drew
    for (int i = 0; i <= kGBufferTargets; i++) {
        glColorMaski(i, GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    }

    glUseProgram(p.id);
    BindTexture(kUnitScene, mGroundMap.colors[0].id);
    BindTexture(kUnitDepth, mGroundMap.colors[1].id);
    glUniformMatrix4fv(p.Loc("uViewProj"), 1, GL_FALSE, &frame.viewProj[0][0]);
    glUniform3fv(p.Loc("uEye"), 1, frame.eye);
    glUniform1f(p.Loc("uTime"), mTime);
    glUniform1f(p.Loc("uFogMul"), frame.fogMul);
    glUniform1f(p.Loc("uFogOffset"), frame.fogOffset);
    glUniform3fv(p.Loc("uFogColor"), 1, frame.fogColor);
    glUniform1f(p.Loc("uFogOn"), frame.fogMul != 0.0f ? 1.0f : 0.0f);
    glUniform3fv(p.Loc("uMapCenter"), 1, mGroundMapCenter);
    glUniform1f(p.Loc("uMapHalfSize"), mGroundMapHalfSize);
    glUniform1f(p.Loc("uCell"), kGrassCell);
    glUniform1i(p.Loc("uTileCells"), kGrassTileCells);
    glUniform1f(p.Loc("uDensity"), std::clamp(s.grassDensity, 0.0f, 1.0f));
    glUniform1f(p.Loc("uHeight"), s.grassHeight);
    glUniform1f(p.Loc("uWidth"), s.grassWidth);
    glUniform1i(p.Loc("uBlades"), (int)std::lround(s.grassBlades));
    glUniform1f(p.Loc("uTaper"), std::max(s.grassTaper, 0.1f));
    glUniform1f(p.Loc("uWind"), s.grassWind);
    glUniform1f(p.Loc("uReach"), s.grassDistance);
    glUniform3fv(p.Loc("uPlayerPos"), 1, params.playerPos);
    glBindVertexArray(mVao);

    const int tileCount = (int)mGrassTiles.size() / 2;
    const int clumpsPerTile = kGrassTileCells * kGrassTileCells;
    for (int first = 0; first < tileCount; first += kGrassTilesPerDraw) {
        int tiles = std::min(kGrassTilesPerDraw, tileCount - first);
        glUniform2fv(p.Loc("uTiles"), tiles, mGrassTiles.data() + first * 2);
        glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, kGrassClumpVerts * kGrassClumpsPerInstance,
                              tiles * clumpsPerTile / kGrassClumpsPerInstance);
    }
}

} // namespace Fast
#endif
