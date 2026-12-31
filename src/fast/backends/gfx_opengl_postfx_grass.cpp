#ifdef ENABLE_OPENGL

#include "fast/backends/gfx_opengl_postfx.h"
#include "gfx_opengl_postfx_devtools.h"
#include "gfx_opengl_postfx_internal.h"
#include "gfx_opengl_postfx_plants.h"

#include <algorithm>
#include <cmath>
#include <string>

namespace Fast {

namespace {

// Texels along a side of the ground map, which covers PostFxGroundMapHalfSize around the camera
constexpr int kGroundMapSize = 1024;
// Its steps are of whole texels, so it doesn't shimmer as it moves
static_assert(kGroundMapSize % kPostFxGroundMapSteps == 0);
// Ground this far above or below the camera still lands on the map
constexpr float kGroundMapDepthRange = 4000.0f;
// What the map holds where no ground was drawn, and the height the grass shader takes anything under as none. Drawn
// ground always lies above it.
constexpr float kNoGroundHeight = -30000.0f;
constexpr float kNoGroundBelow = -2.0f * kGroundMapDepthRange;
static_assert(kNoGroundHeight < kNoGroundBelow);
// Tiles one draw takes
constexpr int kGrassTilesPerDraw = 128;
// How much larger the clumps left grow as each finer level shrinks away around them
constexpr float kGrassThinGrowth = 0.3f;
// Blades the furthest clumps keep at most, from the share of the reach where they start to drop them to where they
// get there
constexpr int kGrassFarBlades = 3;
constexpr float kGrassFewerBlades[2] = { 0.25f, 0.8f };
// Bare ground with a growth map weighs this much in the color of the grass on it, against 1 for green ground. Enough
// for 8 bits to keep its own color.
constexpr float kGrowthColorFloor = 0.15f;

// Whether two materials give the ground map the same heights, whatever their colors
bool SameGround(PostFxGroundMaterial a, const PostFxGroundMaterial& b) {
    std::copy(b.tint, b.tint + 3, a.tint);
    std::copy(b.texture1Less, b.texture1Less + 3, a.texture1Less);
    a.texture1Share = b.texture1Share;
    return a == b;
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

// Moss may grow on ground whose growth maps grow it, and on unmapped ground where it grows for grass
bool MayGrowMoss(const PostFxGroundMaterial& material, const PostFxParams& params) {
    return (material.placedPlants & kPostFxWallMoss) != 0 ||
           (!material.Grows() && params.settings.autoPlants && params.settings.mossForGrass);
}

// Grass may grow anywhere else, and on growth maps' other plants
bool MayGrowGrass(const PostFxGroundMaterial& material, const PostFxParams& params) {
    return material.Grows() || (params.settings.autoPlants && !params.settings.mossForGrass);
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

// Grass or moss may grow from the ground map
bool GroundPlantsMayGrow(const PostFxFrame& frame) {
    return frame.groundVertCount > 0 && (AnyGrassMayGrow(frame) || AnyMossMayGrow(frame));
}

bool AnyWallMossMayGrow(const PostFxFrame& frame) {
    return frame.params->settings.moss && AnyBatchGrows(frame.wallBatches, frame.wallBatchCount, kPostFxWallMoss);
}

// A growth map wraps as its texture does
void SetGrowthWrap(GLuint texture, const uint8_t wrap[2]) {
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, gfx_cm_to_opengl(wrap[0]));
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, gfx_cm_to_opengl(wrap[1]));
}

} // namespace

// The layout the grass shader is generated for, and the wind the plants sway in
const char* GrassShaderDefines() {
    static const std::string defines =
        std::string(WindShaderDefines()) + "#define BLADES " + std::to_string(kGrassBlades) + "\n#define BLADE_ROWS " +
        std::to_string(kGrassBladeRows) + "\n#define BLADE_VERTS " + std::to_string(kGrassBladeVerts) +
        "\n#define TILES_PER_DRAW " + std::to_string(kGrassTilesPerDraw) + "\n#define TILE_SIZE " +
        std::to_string(kGrassTileSize) + "\n#define NO_GROUND " + std::to_string(kNoGroundBelow) +
        "\n#define MOSS_CLUMP_SQUARES " + std::to_string(kMossClumpSquares) + "\n#define MOSS_CLUMP_GROUND " +
        std::to_string(kMossClumpGround) + "\n#define MOSS_CLUMP_WALL_X " + std::to_string(kMossClumpWallX) +
        "\n#define MOSS_CLUMP_WALL_Z " + std::to_string(kMossClumpWallZ) + "\n#define MOSS_CLUMP_WALL_Y " +
        std::to_string(kMossClumpWallY) + "\n#define GROWTH_COLOR_FLOOR " + std::to_string(kGrowthColorFloor) +
        "\n#define THIN_REACH vec3(" + std::to_string(kGrassThinReach[0]) + ", " + std::to_string(kGrassThinReach[1]) +
        ", " + std::to_string(kGrassThinReach[2]) + ")\n#define FAR_BLADES " + std::to_string(kGrassFarBlades) +
        ".0\n#define FEWER_BLADES vec2(" + std::to_string(kGrassFewerBlades[0]) + ", " +
        std::to_string(kGrassFewerBlades[1]) + ")\n#define THIN_GROWTH " + std::to_string(kGrassThinGrowth) +
        "\n#define MOSS_KIND " + std::to_string(kPostFxMossKind) + "\n";
    return defines.c_str();
}

// The ground map is drawn at the end of the world, where the post-fx passes already leave the game framebuffer.
// Drawing it just before the grass would have a tile-based GPU store and reload the whole game framebuffer and
// G-buffer, which costs more than the grass. It also holds the world's ground whole, overlays and all.
// The vines' leaves claim their room here too, and moss finds where its plants lie in their clumps, for the same
// reason.
void PostFxOGL::PreparePostFxGrass(const PostFxFrame& frame) {
    mGroundMapValid = false;
    mCornerMapValid = false;
    mLeafRoom = 0.0f;
    for (MossClumpMapKey::Square& square : mMossClumpMapKey.squares) {
        square.current = false;
    }
    if (frame.params == nullptr) {
        return;
    }
    UpdateTerrainMap(*frame.params);
    const bool ground = GroundPlantsMayGrow(frame);
    const bool leaves = WantsLeafRoom(frame);
    const bool wallMoss = AnyWallMossMayGrow(frame);
    if (!ground && !leaves && !wallMoss) {
        return;
    }
    SavedState saved = SaveState();
    mDevTools->BeginPass(PostFxDevTools::kGroundMapPass);
    EnsureQuad();
    if (ground && Ready(mGroundMapProgram) && Ready(mFloorProgram) && UpdateGroundMap(frame)) {
        mCornerMapValid = PostFxWantsWallGrass(frame.params->settings) && UpdateGrassCorners(frame);
        mGroundMapValid = true;
    }
    DrawMossClumpMaps(frame, mGroundMapValid && mGroundTiles.anyMoss, wallMoss);
    if (leaves) {
        KeepLeavesApart(frame);
    }
    mDevTools->EndPass(PostFxDevTools::kGroundMapPass);
    RestoreState(saved);
}

// Plants grown from the ground map, and plants on walls, flowers and ice crystals, which need none
void PostFxOGL::DrawPostFxGrass(int fbId, const PostFxFrame& frame) {
    FramebufferOGL* target = Framebuffer(fbId);
    if (target == nullptr || frame.params == nullptr) {
        return;
    }
    const bool ground = GroundMapCurrent(frame);
    const bool walls = frame.wallBatchCount > 0;
    const bool flowers = WantsFlowers(frame);
    const bool ice = WantsIceCrystals(frame);
    if (!ground && !walls && !flowers && !ice) {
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
    if (flowers) {
        DrawFlowers(*target, frame);
    }
    if (ice) {
        DrawIceCrystals(*target, frame);
    }
    mDevTools->EndPass(PostFxDevTools::kGrassPass);
    RestoreState(saved);
}

bool PostFxOGL::EnsureGroundTargets() {
    if (mGroundMap.fbo == 0) {
        mGroundMapKey = {}; // Freed while idle, with the ground it held
    }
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

// Draws the ground map and marks its tiles where the ones it holds are out of date
bool PostFxOGL::UpdateGroundMap(const PostFxFrame& frame) {
    if (!EnsureGroundTargets()) {
        return false;
    }
    const PostFxSettings& s = frame.params->settings;
    GroundMapKey key;
    key.halfSize = PostFxGroundMapHalfSize(s);
    key.center = PostFxGroundMapCenter(frame.eye, key.halfSize);
    key.floorsVersion = frame.params->floorsVersion;
    key.autoPlants = s.autoPlants;
    key.mossForGrass = s.mossForGrass;
    key.mossSurfaceColor = s.mossSurfaceColor;
    const bool samePlace = key == mGroundMapKey;
    if (samePlace && HoldsGround(frame)) {
        return true;
    }
    if (!samePlace || !HoldsGroundShape(frame)) {
        mCornerMapRadius = -1.0f;
    }
    mGroundMapKey = key;
    mMappedVerts.assign(frame.groundVerts, frame.groundVerts + frame.groundVertCount * kPostFxGroundVertexFloats);
    mMappedBatches.assign(frame.groundBatches, frame.groundBatches + frame.groundBatchCount);
    RenderGroundMap(frame);
    MarkGroundTiles(frame);
    return true;
}

// Whether the ground map was drawn from this ground, colors and all. Textures that scroll don't count: they are water,
// which nothing grows on.
bool PostFxOGL::HoldsGround(const PostFxFrame& frame) const {
    return HoldsBatches(frame, [](const PostFxGroundMaterial& a, const PostFxGroundMaterial& b) { return a == b; }) &&
           HoldsVertexFloats(frame, 0, 3) && HoldsVertexFloats(frame, 7, 3);
}

// Whether it was drawn from ground of this shape, though its light or colors may have changed
bool PostFxOGL::HoldsGroundShape(const PostFxFrame& frame) const {
    return HoldsBatches(frame, SameGround) && HoldsVertexFloats(frame, 0, 3);
}

template <typename Same> bool PostFxOGL::HoldsBatches(const PostFxFrame& frame, Same same) const {
    return std::equal(
        mMappedBatches.begin(), mMappedBatches.end(), frame.groundBatches, frame.groundBatches + frame.groundBatchCount,
        [&](const PostFxGroundBatch& a, const PostFxGroundBatch& b) {
            return a.firstVert == b.firstVert && a.vertCount == b.vertCount && same(a.material, b.material);
        });
}

// Whether count of each vertex's floats from first on are those it was drawn with
bool PostFxOGL::HoldsVertexFloats(const PostFxFrame& frame, size_t first, size_t count) const {
    if (mMappedVerts.size() != frame.groundVertCount * kPostFxGroundVertexFloats) {
        return false;
    }
    for (size_t v = first; v < mMappedVerts.size(); v += kPostFxGroundVertexFloats) {
        if (!std::equal(frame.groundVerts + v, frame.groundVerts + v + count, mMappedVerts.data() + v)) {
            return false;
        }
    }
    return true;
}

// The ground around the camera, drawn from straight above: the floors, then the solid ground lying on them, then the
// overlays laid over it
void PostFxOGL::RenderGroundMap(const PostFxFrame& frame) {
    SetPassState();
    glViewport(0, 0, kGroundMapSize, kGroundMapSize);
    DrawFloors(*frame.params);
    DrawSolidGround(frame);
    DrawGroundOverlays(frame);
}

// The search takes longer than drawing the ground map does, so it is kept until the ground's shape changes
bool PostFxOGL::UpdateGrassCorners(const PostFxFrame& frame) {
    if (mCornerMap.fbo == 0) {
        mCornerMapRadius = -1.0f; // Freed while idle
    }
    // Every frame, so it isn't freed while it is read
    EnsureTarget(mCornerMap, kGroundMapSize, kGroundMapSize, { GL_RG16F }, false);
    if (!mCornerMap.complete || !Ready(mGrassCornerProgram)) {
        return false;
    }
    const float radius = GrassCornerRadius(frame.params->settings);
    if (mCornerMapRadius != radius) {
        DrawGrassCorners(frame);
        mCornerMapRadius = radius;
    }
    return true;
}

// Where the ground drops away around the ground map's texels, within the grass's corner radius, looked for in at most
// kGrassCornerMaxSteps steps however far that is
void PostFxOGL::DrawGrassCorners(const PostFxFrame& frame) {
    const float texelWorld = 2.0f * mGroundMapKey.halfSize / kGroundMapSize;
    const float radius = GrassCornerRadius(frame.params->settings);
    const float reachTexels = radius / texelWorld;
    const int stride = std::max((int)std::ceil(reachTexels / kGrassCornerMaxSteps), 1);
    Program& p = mGrassCornerProgram;
    glUseProgram(p.id);
    glUniform1f(p.Loc("uTexelWorld"), texelWorld);
    glUniform1f(p.Loc("uCornerRadius"), radius);
    glUniform1i(p.Loc("uCornerStride"), stride);
    glUniform1i(p.Loc("uCornerSteps"), std::clamp((int)std::ceil(reachTexels / stride) + 1, 1, kGrassCornerMaxSteps));
    BindTexture(kUnitGroundData, mGroundMap.colors[1].id);
    // The ground map's overlays may have left channels masked
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    DrawFullscreen(mCornerMap.fbo, kGroundMapSize, kGroundMapSize);
}

// Whether the next world may draw any plants from what this one captured: the ground's, the walls' or flowers. Ice
// crystals don't count, as they never move with the air.
bool PostFxOGL::PlantsMayGrow(const PostFxFrame& frame) const {
    return PostFxWantsPlants(*frame.params) &&
           (GroundPlantsMayGrow(frame) || WantsFlowers(frame) ||
            AnyBatchGrows(frame.wallBatches, frame.wallBatchCount, kPostFxWallPlants & ~kPostFxIceCrystals));
}

bool PostFxOGL::GroundMapCurrent(const PostFxFrame& frame) const {
    return mGroundMapValid && mGroundMapKey.floorsVersion == frame.params->floorsVersion;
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
    glUniform3fv(p.Loc("uMapCenter"), 1, mGroundMapKey.center.data());
    glUniform1f(p.Loc("uMapHalfSize"), mGroundMapKey.halfSize);
    glUniform1f(p.Loc("uNoFloor"), kNoGroundHeight);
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
    glUniform3fv(p.Loc("uMapCenter"), 1, mGroundMapKey.center.data());
    glUniform1f(p.Loc("uMapHalfSize"), mGroundMapKey.halfSize);
    glUniform1f(p.Loc("uMapDepthRange"), kGroundMapDepthRange);
    BindTexture(kUnitFloors, mFloorMap.Color().id);
    SetTerrainUniforms(p);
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
    glUniform1f(p.Loc("uMultiplied"), m.multiplied ? 1.0f : 0.0f);
    glUniform1f(p.Loc("uTexture0Alpha"), m.texture0Alpha ? 1.0f : 0.0f);
    glUniform3fv(p.Loc("uTexture1Less"), 1, m.texture1Less);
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
        glUniform1f(p.Loc("uUnmappedPlants"), frame.params->settings.autoPlants ? 1.0f : 0.0f);
        glUniform1f(p.Loc("uUnmappedMoss"), frame.params->settings.mossForGrass ? 1.0f : 0.0f);
        glUniform1f(p.Loc("uMossSurfaceColor"), frame.params->settings.mossSurfaceColor ? 1.0f : 0.0f);
        glDrawArrays(GL_TRIANGLES, (GLint)batch.firstVert, (GLsizei)batch.vertCount);
    }
}

// The tiles of the map some ground triangle's footprint touches, marked by whether grass or moss may grow there, and
// the height range of the ground
void PostFxOGL::MarkGroundTiles(const PostFxFrame& frame) {
    GroundTiles& t = mGroundTiles;
    t.first[0] = (int)std::floor((mGroundMapKey.center[0] - mGroundMapKey.halfSize) / kGrassTileSize);
    t.first[1] = (int)std::floor((mGroundMapKey.center[2] - mGroundMapKey.halfSize) / kGrassTileSize);
    t.count = (int)std::ceil(2.0f * mGroundMapKey.halfSize / kGrassTileSize) + 1;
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
    const PostFxSettings& s = frame.params->settings;
    const bool moss = AnyTiles(mMossTileGroups) && MossClumpsCurrent(false, s);
    if (mGrassTiles.empty() && !moss) {
        return;
    }
    BeginPlantPass(target, frame);
    BindTexture(kUnitGroundColor, mGroundMap.colors[0].id);
    BindTexture(kUnitGroundData, mGroundMap.colors[1].id);
    BindTexture(kUnitGroundKinds, mGroundMap.colors[2].id);
    BindTexture(kUnitCorners, mCornerMapValid ? mCornerMap.Color().id : 0);
    glBindVertexArray(mVao);
    if (!mGrassTiles.empty()) {
        SetGrassUniforms(mGrassProgram, frame);
        DrawTileGroups(mGrassProgram, mGrassTileGroups, kGrassCell);
        DrawLargeClumps(mGrassProgram, frame.params->settings);
    }
    if (moss && Ready(mGroundMossProgram)) {
        SetGroundMossUniforms(mGroundMossProgram, frame);
        BindMossClumps(mGroundMossProgram);
        DrawTileGroups(mGroundMossProgram, mMossTileGroups, MossSpacing(s));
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
    SetAirUniforms(p);
    glUniform1f(p.Loc("uFogOn"), frame.fogMul != 0.0f ? 1.0f : 0.0f);
    glUniform1f(p.Loc("uDensity"), std::clamp(frame.params->settings.grassDensity, 0.0f, 1.0f));
    glUniform1f(p.Loc("uReach"), reach);
}

// And every plant grown from the ground map
void PostFxOGL::SetGroundPlantUniforms(Program& p, const PostFxFrame& frame, float reach) {
    SetPlantUniforms(p, frame, reach);
    glUniform3fv(p.Loc("uMapCenter"), 1, mGroundMapKey.center.data());
    glUniform1f(p.Loc("uMapHalfSize"), mGroundMapKey.halfSize);
}

// And every moss, grown from the ground map or on walls
void PostFxOGL::SetMossUniforms(Program& p, const PostFxFrame& frame) {
    const PostFxSettings& s = frame.params->settings;
    glUniform2f(p.Loc("uMoss"), std::clamp(s.mossCoverage, 0.0f, 1.0f), s.mossSize);
    glUniform1f(p.Loc("uMossWind"), s.mossWind);
    glUniform1f(p.Loc("uMossSurfaceColor"), s.mossSurfaceColor ? 1.0f : 0.0f);
}

void PostFxOGL::SetGroundMossUniforms(Program& p, const PostFxFrame& frame) {
    SetGroundPlantUniforms(p, frame, MossReach(frame.params->settings));
    SetMossUniforms(p, frame);
}

void PostFxOGL::SetGrassUniforms(Program& p, const PostFxFrame& frame) {
    const PostFxParams& params = *frame.params;
    const PostFxSettings& s = params.settings;
    SetGroundPlantUniforms(p, frame, s.grassDistance);
    SetGrassBladeUniforms(p, s);
    glUniform1f(p.Loc("uLargeSize"), std::max(s.grassLargeSize, 1.0f));
    SetWaterUniforms(p, params);
    glUniform1f(p.Loc("uUnderWaterDensity"), std::clamp(s.grassUnderWater, 0.0f, 1.0f));
    glUniform3fv(p.Loc("uPlayerPos"), 1, params.playerPos);
    glUniform1f(p.Loc("uHasCorners"), mCornerMapValid ? 1.0f : 0.0f);
}

// The blades every grass shares, on the ground and on walls
void PostFxOGL::SetGrassBladeUniforms(Program& p, const PostFxSettings& s) {
    glUniform1f(p.Loc("uHeight"), s.grassHeight);
    glUniform1f(p.Loc("uWidth"), s.grassWidth);
    glUniform1i(p.Loc("uBlades"), (int)std::lround(s.grassBlades));
    glUniform1f(p.Loc("uTaper"), std::max(s.grassTaper, 0.1f));
    glUniform1f(p.Loc("uSizeVariation"), std::clamp(s.grassSizeVariation, 0.0f, 1.0f));
    glUniform1f(p.Loc("uPatchSize"), std::max(s.grassPatchSize, 1.0f));
    glUniform1f(p.Loc("uWind"), s.grassWind);
    glUniform1f(p.Loc("uDroop"), std::clamp(s.grassDroop, 0.0f, 1.0f));
    glUniform1f(p.Loc("uCornerRadius"), GrassCornerRadius(s));
}

// Each group draws only the cells and leaves its tiles can show, on a grid of cells this many world units apart
void PostFxOGL::DrawTileGroups(Program& p, const std::vector<GrassTileGroup>& groups, float cell) {
    glUniform1f(p.Loc("uCell"), cell);
    glUniform1f(p.Loc("uLargeKeep"), 0.0f);
    for (const GrassTileGroup& group : groups) {
        if (group.tiles.empty()) {
            continue;
        }
        glUniform1i(p.Loc("uCellStride"), group.stride);
        DrawGrassTiles(p, group.tiles, TileCellsAt(cell, group.stride), group.blades * kGrassBladeVerts);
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
