#ifdef ENABLE_OPENGL
#pragma once

#include <array>
#include <chrono>
#include <future>
#include <iterator>
#include <memory>
#include <unordered_map>
#include <vector>

#include "gfx_opengl.h"
#include "../postfx_backend.h"
#include "fast/postfx_lava.h"
#include "fast/postfx_running_water.h"
#include "fast/postfx_floors.h"

namespace Fast {

struct PostFxOpaquePlan;
struct PostFxWorldPlan;
class PostFxDevTools;

// The windows whose light is drawn this frame, laid out as the shaders read them
struct PostFxLitWindows {
    static constexpr int kMax = 4;
    int count = 0;
    float viewProj[kMax][16] = {}; // Along each one's light, from its opening into the room
    float plane[kMax][4] = {};     // Of its opening, the normal turned into the room
    float size[kMax][4] = {};      // Half the opening's width and height as the light sees it, then the view's
    float dir[kMax][3] = {};       // Toward the light
    float color[kMax][3] = {};
    float reach[kMax] = {};
    float pane[kMax] = {}; // How brightly what lies in the opening glows
};

// A depth view to draw shadow casters into
struct PostFxCasterView {
    const float* viewProj;
    bool pointLight = false;          // Only solid front faces, and no camera-facing billboards
    bool depthClamped = false;        // What lies past its depth range is flattened onto it, so it isn't culled
    const float* keepPlane = nullptr; // Only what lies on the positive side of this plane (xyz, w) casts
};

// Experimental deferred-style effects applied to the game framebuffer at G_POSTFX markers.
// Owns all of its GL objects and restores any GL state it touches, so the backend's state caches stay valid.
class PostFxOGL final : public PostFxBackend {
  public:
    static constexpr int kSnowWays = 8; // Ways snow comes down (SnowWay), which its shader counts too

    // The GL backend's framebuffers, which the interface names by index
    explicit PostFxOGL(std::vector<FramebufferOGL>& framebuffers);
    ~PostFxOGL() override;
    PostFxOGL(const PostFxOGL&) = delete;
    PostFxOGL& operator=(const PostFxOGL&) = delete;

    PostFxCaps GetPostFxCaps() override;
    void ApplyPostFx(int fbId, const PostFxFrame& frame) override;
    // The wind as the air map was drawn with it, stepped once a world (StepAir)
    const PostFxWindState& PostFxCurrentWind() override {
        return mWind;
    }
    void PreparePostFxGrass(const PostFxFrame& frame) override;
    void DrawPostFxGrass(int fbId, const PostFxFrame& frame) override;
    void DrawPostFxWater(int fbId, const PostFxFrame& frame, const PostFxWaterRun& run) override;
    bool CanDrawPostFxWater() override;
    void DrawPostFxFalls(int fbId, const PostFxFrame& frame, const PostFxFallRun& run) override;
    bool CanDrawPostFxFalls() override;
    void DrawPostFxFlames(int fbId, const PostFxFrame& frame, const PostFxFlameRun& run) override;
    bool CanDrawPostFxFlames() override;
    void DrawPostFxBlast(int fbId, const PostFxFrame& frame, const PostFxBlast& blast) override;
    // Where the waterfalls nearest the eye land, nearest first
    struct FallImpacts {
        const PostFxFallImpact* nearest[kPostFxMaxFallImpacts];
        int count;
    };
    // ...of those that churn a run of water, raise mist, and wet what lies around them
    static FallImpacts ChurningImpacts(const PostFxFrame& frame, const PostFxWaterRun& run, bool rapids);
    static FallImpacts MistyImpacts(const PostFxFrame& frame);
    static FallImpacts DampingImpacts(const PostFxFrame& frame);
    bool BeginPostFxGBuffer(int fbId, float parallaxDepth, bool materialMaps, bool motion) override;
    void EndPostFxGBuffer(int fbId) override;
    void SetPostFxGBufferWrite(bool enable) override;
    bool BeginPostFxTranslucentDepth(int fbId, const PostFxFrame& frame) override;
    void EndPostFxTranslucentDepth(int fbId) override;
    void SetPostFxTranslucentDepthWrite(bool enable) override;
    bool WantsFloatGameFramebuffer() override;
    void SetFramebufferFloat(int fbId, bool enable) override;
    void UploadMaterialMap(const TextureMipLevel* levels, size_t count) override;
    void UploadGrowthMap(const TextureMipLevel& level) override;
    void SetMaterialMapWrap(int slot, uint8_t cms, uint8_t cmt) override;
    void SetNormalMapHeights(int tex, const NormalMapHeights& heights) override;
    bool KeepSplitOff(int fbId) override;
    void DrawSplitOff(int fbId, int splitX) override;

    // The GL backend's hooks
    // It turned blending on, which the G-buffer's targets must not do
    void OnBlendEnabled();
    // ...or off, which the translucent depth target keeps on for itself
    void OnBlendDisabled();
    // A game shader is about to draw
    void SetDrawUniforms(const ShaderProgram& prg);
    // Frees the render targets no effect has drawn into for a while, including after post-fx is turned off
    void ReleaseIdleTargets();

  private:
    friend class PostFxDevTools;

    // Shared GLSL a program's fragment shader starts with
    enum Prelude : uint32_t {
        kCore = 1 << 0,
        kShadows = 1 << 1,
        kLights = 1 << 2,
        kGBuffer = 1 << 3,
        kClouds = 1 << 4,   // Needs kCore
        kBeams = 1 << 5,    // Needs kCore
        kWindows = 1 << 6,  // Needs kCore
        kWater = 1 << 7,    // Needs kCore
        kTemporal = 1 << 8, // Needs kCore
        kCover = 1 << 9,    // Needs kFloors and kAir
        kAir = 1 << 10,
        kFloors = 1 << 11, // Needs kCore, kWater and kTerrain
        kTerrain = 1 << 12,
        kTrace = 1 << 13,        // Needs kCore
        kOutput = 1 << 14,       // Needs kCore
        kCloudLight = 1 << 15,   // Needs kCore
        kPointShadows = 1 << 16, // Needs kCore and kLights
    };

    struct Program {
        const char* name;
        const char* vsBody;
        const char* fsBody;
        uint32_t preludes;
        const char* defines = ""; // Prepended to both stages
        GLuint id = 0;
        bool compiled = false; // Tried, whether or not it worked
        int64_t overrideMtime = -1;
        // Keyed by the address of the name's string literal
        std::unordered_map<const char*, GLint> uniforms;

        GLint Loc(const char* uniform);
    };

    struct Texture {
        GLuint id = 0;
        int width = 0, height = 0;
        GLenum format = 0;
    };

    static constexpr int kMaxColorTargets = 4;

    struct Target {
        GLuint fbo = 0;
        std::array<Texture, kMaxColorTargets> colors;
        Texture depth; // Optional depth attachment
        bool complete = false;
        float lastUsed = 0.0f; // Seconds, as Seconds() gives them

        const Texture& Color() const {
            return colors[0];
        }
    };

    // A depth-only render target holding several shadow views side by side
    struct DepthAtlas {
        GLuint fbo = 0;
        Texture map;
        bool complete = false;
        float lastUsed = 0.0f;
    };

    // Last frame's camera, which temporal passes follow pixels back through
    struct TemporalView {
        float viewProj[4][4] = {}; // Without its jitter
        int viewport[4] = {};
        uint32_t frame = 0;
        bool valid = false;
    };

    // Two targets taking turns: each frame writes one, reading the other as what the last frame wrote
    struct History {
        std::array<Target, 2> targets;
        uint32_t written = 0; // Frame it was last written in
        bool any = false;
    };

    // A history's targets this frame
    struct HistoryTargets {
        Target* write;      // Null if it could not be made
        const Target* read; // Last frame's, at this size, in these formats and from the same view; null if not

        GLuint ReadColor(int i) const {
            return read != nullptr ? read->colors[i].id : 0;
        }
    };

    // The lighting terms the composite reads besides the sun's
    struct LightingTermsUsed {
        bool bounce;       // Bounce light and AO
        bool pointShadows; // Local light shadows
        bool windows;      // Window light
    };

    struct SavedState {
        GLint readFbo, drawFbo, program, vao, arrayBuffer, activeTexture, depthFunc;
        GLfloat polygonOffsetFactor, polygonOffsetUnits;
        GLint viewport[4], scissorBox[4];
        GLint boundTextures[27];
        GLboolean blend, depthTest, scissorTest, cullFace, polygonOffset, depthMask, depthClamp;
    };

    // A game framebuffer by id, or null
    FramebufferOGL* Framebuffer(int fbId);
    void Apply(const FramebufferOGL& target, const PostFxFrame& frame);
    // Attaches the G-buffer to the game framebuffer for the opaque world, then resolves and detaches it
    bool BeginGBuffer(const FramebufferOGL& target, bool blending, bool materialMaps, bool motion);
    void EndGBuffer(const FramebufferOGL& target);

    // The write masks of the color, and of the translucent world's view depth the game shader writes while it draws
    // (see gfx_opengl_postfx_front_depth.cpp), which the water and the falls leave alone
    struct ColorMasks {
        GLboolean color[4];
        GLboolean translucentDepth[4];
    };
    static ColorMasks SaveColorMasks();
    static void RestoreColorMasks(const ColorMasks& m);
    static ColorMasks BeginBlendedDraw(const FramebufferOGL& target, const PostFxFrame& frame, GLenum sourceFactor,
                                       bool writesShown);

    static SavedState SaveState();
    static void RestoreState(const SavedState& s);
    static void SetPassState();
    SavedState BeginStage(const PostFxFrame& frame);
    void EndStage(const FramebufferOGL& target, const PostFxFrame& frame, const SavedState& saved);
    float Seconds() const;

    bool Ready(Program& p);
    void CompileProgram(Program& p);
    void EnsureQuad();
    void CreateNoiseTexture();
    // Sky, in gfx_opengl_postfx_sky.cpp
    void CreateCloudTexture();
    static const char* SkyShaderDefines();
    static const char* CloudSeaShaderDefines();
    void AdvanceClouds(const PostFxFrame& frame);
    void AdvanceWaves(const PostFxFrame& frame);
    void AdvanceCloudLayer(const PostFxFrame& frame, float step);
    void AdvanceCloudRings(const PostFxFrame& frame, float step);
    void AdvanceCloudSea(const PostFxFrame& frame, float step);
    void SetCloudUniforms(Program& p, const PostFxFrame& frame);
    void SetCloudLightUniforms(Program& p, const PostFxFrame& frame);
    void SetCloudDomeUniforms(Program& p, const PostFxFrame& frame);
    void SetBeamUniforms(Program& p, const PostFxFrame& frame);
    void SetStarUniforms(Program& p, const PostFxFrame& frame);
    void SetCloudSeaUniforms(Program& p, const PostFxFrame& frame);
    void RunCloudSeaPass(const FramebufferOGL& target, const PostFxFrame& frame);
    void RunSkyPass(const FramebufferOGL& target, const PostFxFrame& frame);
    // Windows, in gfx_opengl_postfx_windows.cpp
    void SelectWindows(const PostFxFrame& frame);
    void RenderWindowMaps(const PostFxFrame& frame);
    int LitWindowCount(float strength) const;
    void SetWindowUniforms(Program& p, float strength);
    void EnsureCasterBuffers();
    static bool HasFormats(const Target& t, std::initializer_list<GLenum> colorFormats);
    void EnsureTarget(Target& t, int width, int height, std::initializer_list<GLenum> colorFormats, bool withDepth);
    void EnsureDepthAtlas(DepthAtlas& atlas, int width, int height, const char* what);
    bool EnsureGBuffer(int width, int height, uint32_t samples);
    void AttachGBuffer(bool attach);
    void ResolveGBuffer(const FramebufferOGL& target);
    void DisableGBufferBlend();
    void DestroyGBuffer();
    // The translucent world's depth and the front depth, in gfx_opengl_postfx_front_depth.cpp
    bool EnsureTranslucentDepth(int width, int height, uint32_t samples, bool withShown);
    void AttachTranslucentDepth(bool attach);
    void KeepTranslucentDepthBlend();
    // Explosions, in gfx_opengl_postfx_blasts.cpp
    void SetBlastUniforms(Program& p, const PostFxFrame& frame, const PostFxBlast& blast);
    bool DrawBlastHalf(const PostFxFrame& frame, const PostFxBlast& blast);
    void DestroyTranslucentDepth();
    void MergeFrontDepth(const PostFxFrame& frame);
    GLuint FrontDepth() const;
    bool WorldStageReadsFrontDepth(const PostFxFrame& frame) const;
    static void DestroyTexture(Texture& tex);
    static void DestroyTarget(Target& t);
    static void DestroyDepthAtlas(DepthAtlas& atlas);

    void CaptureScene(const FramebufferOGL& source, Target& dest, bool color, bool depth);
    void BeginDepthPass(const DepthAtlas& atlas, bool clampDepth);
    void BeginDepthView(int x, int y, int size);
    void EndDepthPass();
    void UploadCasters(const PostFxFrame& frame);
    void WarmCasters(const PostFxFrame& frame);
    void DrawCasters(const PostFxFrame& frame, const PostFxCasterView& view);
    void RenderShadowMap(const PostFxFrame& frame);
    void RenderPointShadowMaps(const PostFxFrame& frame);
    void RenderSkyMaps(const PostFxFrame& frame, bool rain, bool lightning);
    void ResetShadowInputs();
    void RenderShadowInputs(const PostFxFrame& frame, const PostFxOpaquePlan& plan);

    void SetViewUniforms(Program& p, const PostFxFrame& frame);
    void SetShadowUniforms(Program& p, const PostFxFrame& frame);
    void SetGBufferUniforms(Program& p, const PostFxFrame& frame);
    void SetPointLightUniforms(Program& p, const PostFxFrame& frame);
    void SetPointShadowUniforms(Program& p);
    void SetRoomLightUniforms(Program& p, const PostFxParams& params);
    void SetPlannedPointLights(Program& p, const PostFxFrame& frame, const PostFxOpaquePlan& plan);
    void SetPlannedWindows(Program& p, const PostFxFrame& frame, const PostFxOpaquePlan& plan);
    Program& OpaqueCompositeProgram(const PostFxSettings& s);
    void SetWaterUniforms(Program& p, const PostFxParams& params);
    void SetWaterUniforms(Program& p, const PostFxFrame& frame); // With the water the eye is in
    void SetUnderwaterUniforms(Program& p, const PostFxFrame& frame);
    void BindTexture(int unit, GLuint texture);
    void BindFullscreen(GLuint fbo, int width, int height);
    void DrawFullscreen(GLuint fbo, int width, int height);
    void BlendFullscreen(GLuint fbo, int width, int height, GLenum srcFactor, GLenum dstFactor);

    void RunOpaqueStage(const FramebufferOGL& target, const PostFxFrame& frame, const PostFxOpaquePlan& plan);
    void ShadeOpaqueWorld(const FramebufferOGL& target, const PostFxFrame& frame, const PostFxOpaquePlan& plan);
    void LightOpaqueWorld(const FramebufferOGL& target, const PostFxFrame& frame, const PostFxOpaquePlan& plan);
    void RunLightingPass(const PostFxFrame& frame, const PostFxOpaquePlan& plan);
    void DrawLitWorld(const FramebufferOGL& target, const PostFxFrame& frame, const PostFxOpaquePlan& plan,
                      const Target& terms);
    void RunOpaqueComposite(GLuint fbo, int width, int height, const PostFxFrame& frame, const PostFxOpaquePlan& plan,
                            const Target& terms, bool floatTarget);
    void RunCopy(const FramebufferOGL& target, GLuint source);
    LightingTermsUsed UsedLightingTerms(const PostFxFrame& frame, const PostFxOpaquePlan& plan) const;
    // Anti-aliasing and the temporal passes, in gfx_opengl_postfx_aa.cpp
    void RememberView(const PostFxFrame& frame);
    bool PrevViewMatches(const PostFxFrame& frame) const;
    HistoryTargets BeginHistory(History& h, int width, int height, std::initializer_list<GLenum> formats,
                                const PostFxFrame& frame);
    void SetTemporalUniforms(Program& p, const PostFxFrame& frame, const Target* history, float blend);
    const Target& SmoothLighting(const PostFxFrame& frame, LightingTermsUsed used);
    GLuint SmoothFog(const PostFxFrame& frame);
    void KeepOpaqueImage(const FramebufferOGL& target);
    GLuint RunTaa(const PostFxFrame& frame, GLuint source);
    void SetOutputUniforms(Program& p, const FramebufferOGL& target, GLuint fbo);
    void RunFxaa(const FramebufferOGL& target, const PostFxFrame& frame, GLuint source, GLuint fbo);
    void RunSharpen(const FramebufferOGL& target, const PostFxFrame& frame, GLuint source, GLuint fbo);
    bool FloatWritesRoundDown(GLenum format);
    bool MeasureFloatRounding(GLenum format);
    bool EnsureWorldTargets(const FramebufferOGL& target, const PostFxWorldPlan& plan);
    void RunWorldStage(const FramebufferOGL& target, const PostFxFrame& frame, const PostFxWorldPlan& plan);
    void FinishImage(const FramebufferOGL& target, const PostFxFrame& frame, const PostFxWorldPlan& plan, GLuint source,
                     GLuint bloom);
    void RunFog(const PostFxFrame& frame, const PostFxWorldPlan& plan);
    // The map of the scene's ground the mist lies on, in gfx_opengl_postfx_fog.cpp
    void UpdateTerrainMap(const PostFxParams& params);
    void BuildTerrainMap(const PostFxParams& params);
    void SetTerrainUniforms(Program& p);
    void SetFloorUniforms(Program& p, const PostFxFrame& frame);
    void SetCoverUniforms(Program& p, const PostFxFrame& frame);
    void RunMistMap(const PostFxFrame& frame);
    // The air the plants bend with and the ground cover drifts in, in gfx_opengl_postfx_air.cpp
    void StepAir(const PostFxFrame& frame, bool wanted);
    void StepFogMotion(const PostFxSettings& s, float dt);
    void DrawAirMap(const PostFxFrame& frame);
    void SetAirUniforms(Program& p);
    void SetWindUniforms(Program& p);
    // Link stirring the air around him, in gfx_opengl_postfx_stir.cpp
    void StepStir(const PostFxFrame& frame, bool wanted);
    bool EnsureStirTargets();
    void AdvectStir(const PostFxFrame& frame, float dt, const float prevRect[4]);
    void SolveStirPressure(const float prevRect[4]);
    void ProjectStir();
    void SetStirUniforms(Program& p);
    // Water surfaces, in gfx_opengl_postfx_water.cpp
    bool EnsureWaterBuffers();
    bool CopyWaterBehind(const FramebufferOGL& target);
    void UploadWaterRun(const PostFxWaterRun& run);
    void SetWaterSurfaceUniforms(Program& p, const PostFxFrame& frame);
    void DrawWaterBatch(Program& p, const PostFxParams& params, const PostFxWaterBatch& batch);
    void DrawWaterSide(Program& p, const PostFxFrame& frame, const PostFxWaterRun& run, bool aboveEye);
    void DrawSpecks(const PostFxFrame& frame, float amount, const Target& dest);
    void SnowSpeed(const PostFxSettings& s, float speed[3]) const;
    void StepSnow(const PostFxSettings& s);
    void SnowWay(const PostFxSettings& s, int way, float speed[3]) const;
    void RenderSnowWays(const PostFxFrame& frame);
    void SetSnowWayUniforms(Program& p);
    GLuint DrawSnow(const PostFxFrame& frame, float amount, GLuint image, GLuint fog);
    // Dust indoors, in gfx_opengl_postfx_dust.cpp
    GLuint DrawDust(const PostFxFrame& frame, GLuint image, GLuint fog);
    // Lava, in gfx_opengl_postfx_lava.cpp
    void UpdateLavaMap(const PostFxFrame& frame);
    void UploadLavaMap(PostFxLavaMap map, const PostFxLavaPattern& pattern);
    void UploadLavaPattern(const PostFxLavaPattern& pattern);
    void SetLavaLightUniforms(Program& p, const PostFxFrame& frame, float gain);
    void SetLavaShoreUniforms(Program& p, const PostFxFrame& frame);
    void DrawLava(GLuint fbo, int width, int height, const PostFxFrame& frame, const Target& terms);
    GLuint DrawEmbers(const PostFxFrame& frame, GLuint image, GLuint fog);
    void SetShimmerUniforms(Program& p, const PostFxFrame& frame);
    void CopyToPing(GLuint image);
    // Flames, in gfx_opengl_postfx_flames.cpp
    void EnsureFlameBuffers();
    static bool FlamesHeatAir(const PostFxFrame& frame);
    void SetFlameHeatUniforms(Program& p, const PostFxFrame& frame);
    // Footprints, in gfx_opengl_postfx_footprints.cpp
    void SelectFootprints(const PostFxFrame& frame);
    void EnsureFootprintBuffers();
    void DrawFootprints(const PostFxFrame& frame);
    void SetFootprintUniforms(Program& p);
    // Waterfalls, in gfx_opengl_postfx_falls.cpp
    void SetFallDampUniforms(Program& p, const PostFxFrame& frame);
    void SetWetnessUniforms(Program& p, const PostFxFrame& frame, bool on);
    void SetImpactUniforms(Program& p, const FallImpacts& impacts);
    void EnsureFallBuffers();
    void DrawFallBatches(const PostFxFrame& frame, const PostFxFallRun& run);
    bool BindBehindFalls(const FramebufferOGL& target, const PostFxFallRun& run);
    void DrawFallMist(const PostFxFrame& frame, const FallImpacts& impacts, GLuint fog);
    // Grass and moss grown from the ground map, in gfx_opengl_postfx_grass.cpp
    bool EnsureGroundTargets();
    void DrawGrassCorners(const PostFxFrame& frame);
    bool UpdateGroundMap(const PostFxFrame& frame);
    bool HoldsGround(const PostFxFrame& frame) const;
    bool HoldsGroundShape(const PostFxFrame& frame) const;
    template <typename Same> bool HoldsBatches(const PostFxFrame& frame, Same same) const;
    bool HoldsVertexFloats(const PostFxFrame& frame, size_t first, size_t count) const;
    void RenderGroundMap(const PostFxFrame& frame);
    bool UpdateGrassCorners(const PostFxFrame& frame);
    bool PlantsMayGrow(const PostFxFrame& frame) const;
    bool GroundMapCurrent(const PostFxFrame& frame) const;
    void DrawFloors(const PostFxParams& params);
    void DrawSolidGround(const PostFxFrame& frame);
    void DrawGroundOverlays(const PostFxFrame& frame);
    void DrawGroundBatches(const PostFxFrame& frame, bool overlays);
    void BindGrowthMaps(Program& p, const PostFxGroundMaterial& m);
    void MarkGroundTiles(const PostFxFrame& frame);
    void MarkTriangleTiles(const float* verts, bool grass, bool moss);
    template <typename Visit>
    void ForVisibleTiles(const PostFxFrame& frame, const std::vector<uint8_t>& mask, float reach, float height,
                         Visit visit) const;
    void FindGrassTiles(const PostFxFrame& frame);
    void FindMossTiles(const PostFxFrame& frame);
    void DrawGrass(const FramebufferOGL& target, const PostFxFrame& frame);
    void BeginPlantPass(const FramebufferOGL& target, const PostFxFrame& frame);
    void SetPlantUniforms(Program& p, const PostFxFrame& frame, float reach);
    void SetGroundPlantUniforms(Program& p, const PostFxFrame& frame, float reach);
    void SetMossUniforms(Program& p, const PostFxFrame& frame);
    void SetGroundMossUniforms(Program& p, const PostFxFrame& frame);
    void SetGrassUniforms(Program& p, const PostFxFrame& frame);
    static void SetGrassBladeUniforms(Program& p, const PostFxSettings& s);
    struct GrassTileGroup;
    void DrawTileGroups(Program& p, const std::vector<GrassTileGroup>& groups, float cell);
    void DrawLargeClumps(Program& p, const PostFxSettings& s);
    void DrawGrassTiles(Program& p, const std::vector<float>& tiles, int tileCells, int clumpVerts);
    // Where moss's plants lie in their clumps, in gfx_opengl_postfx_moss.cpp
    void DrawMossClumpMaps(const PostFxFrame& frame, bool ground, bool walls);
    void DrawMossClumpSquare(int square, const float eye[3]);
    void DrawMossClumpCells(int square, int axis, float from, float to);
    bool MossClumpsCurrent(bool walls, const PostFxSettings& s) const;
    void BindMossClumps(Program& p);
    static std::vector<float>& GroupFor(std::vector<GrassTileGroup>& groups, int stride, int blades);
    static void ClearTileGroups(std::vector<GrassTileGroup>& groups);
    static bool AnyTiles(const std::vector<GrassTileGroup>& groups);
    // Plants on walls, in gfx_opengl_postfx_walls.cpp
    struct PlacedPlant;
    struct PlantInstances;
    // A place a vine grows on a wall or ceiling triangle, as shares of the way along its second and third sides, and
    // the height its stem ends at below: the root of a plant climbing to the spot, or the tip of one hanging from it
    struct VineSpot {
        size_t batch;
        int tri;
        float at[2];
        float endY;
        bool hangs;
        bool draws; // On screen (every spot is within reach)
    };
    // A spot on a wall or ceiling triangle that grows a plant wherever the camera is: where on the triangle, the point
    // there, and where its stem ends below
    struct VineCandidate {
        float at[2];
        float top[3];
        float endY;
        bool hangs;
    };
    void DrawWallPlants(const FramebufferOGL& target, const PostFxFrame& frame);
    void DrawPlantInstances(Program& p, const PostFxGroundBatch* batches, const PlantInstances& instances,
                            int clumpVerts, int clumpsPerInstance, bool surfaceColors,
                            GLenum primitive = GL_TRIANGLE_STRIP);
    template <typename AddTriangle>
    static void FindPlantInstances(const PostFxGroundBatch* batches, size_t count, uint8_t flag, PlantInstances& out,
                                   AddTriangle add);
    static void AddClumps(const PostFxFrame& frame, const float* verts, int tri, const PlacedPlant& plant,
                          PlantInstances& out);
    void UpdateVineSpots(const PostFxFrame& frame);
    void FindVineSpots(const PostFxFrame& frame, const PlacedPlant& plant, std::vector<VineSpot>& out);
    void AddVineSpots(const PostFxFrame& frame, size_t batch, int tri, const PlacedPlant& plant,
                      std::vector<VineSpot>& out);
    void ValidateVineCandidates(const PostFxFrame& frame);
    const std::vector<VineCandidate>& VineCandidatesOf(const PostFxFrame& frame, size_t batch, int tri, uint64_t key);
    void FindVineCandidates(const PostFxFrame& frame, size_t batch, int tri, std::vector<VineCandidate>& out) const;
    static float PlaceVine(const PostFxSettings& s, bool ceiling, bool floorFound, float floorY, float pick,
                           VineCandidate& c);
    static PlacedPlant VinePlant(const PostFxSettings& s);
    static PlacedPlant WallGrassPlant(const PostFxSettings& s);
    void SetWallGrassUniforms(Program& p, const PostFxFrame& frame);
    static void AddVinePlant(const VineSpot& spot, std::vector<int32_t>& out);
    static void AddVineInstances(const std::vector<VineSpot>& spots, PlantInstances& out);
    static bool WantsLeafRoom(const PostFxFrame& frame);
    void KeepLeavesApart(const PostFxFrame& frame);
    bool MakeLeafMapsIfChanged(const PostFxFrame& frame);
    bool LeafMapsCurrent(const std::array<float, 6>& settings) const;
    void MakeLeafMaps(const PostFxFrame& frame);
    void ClaimLeafRoom(const PostFxFrame& frame);
    void MarkKeptLeaves(const PostFxFrame& frame);
    void SetLeafRoomUniforms(Program& p, const PostFxFrame& frame);
    void SetVineUniforms(Program& p, const PostFxFrame& frame);
    static void SetSurfaceLightUniforms(Program& p, const PostFxFrame& frame);
    void EnsurePlantBuffers();
    void UploadWallTriangles(const PostFxFrame& frame);
    struct TriangleTexture;
    void UploadTriangles(TriangleTexture& tris, const float* verts, size_t vertCount);
    // Flowers on the ground, in gfx_opengl_postfx_flowers.cpp
    bool WantsFlowers(const PostFxFrame& frame) const;
    void DrawFlowers(const FramebufferOGL& target, const PostFxFrame& frame);
    static PlacedPlant FlowerPlant(const PostFxSettings& s);
    void SetFlowerUniforms(Program& p, const PostFxFrame& frame);
    void UpdateFlowerAtlas(const PostFxFlowerAtlas& atlas);
    // Ice crystals on the ground and walls, in gfx_opengl_postfx_ice.cpp
    static bool WantsIceCrystals(const PostFxFrame& frame);
    void DrawIceCrystals(const FramebufferOGL& target, const PostFxFrame& frame);
    void BindPlantHeights(Program& p, const PostFxGroundMaterial& m);
    void FindIceInstances(const PostFxFrame& frame);

    GLuint RunWorldPass(const PostFxFrame& frame, const PostFxWorldPlan& plan, GLuint source, GLuint fog, Target& dest);
    GLuint RunDof(const PostFxFrame& frame, GLuint source, Target& dest);
    GLuint RunBloom(GLuint source, float threshold);
    void RunFinal(const FramebufferOGL& target, GLuint fbo, const PostFxFrame& frame, const PostFxWorldPlan& plan,
                  GLuint source, GLuint bloom);

    std::vector<FramebufferOGL>& mFrameBuffers;
    float mParallaxDepth = 0.0f;           // How deep the G-buffer's normal map heights cut, in texture widths
    NormalMapHeights mNormalMapHeights[2]; // Of texture 0 and 1's selected normal maps
    bool mNormalMapMirror[2][2] = {};      // Their samplers mirror every other repeat, in s and t
    Program mShadowProgram;
    Program mShadowCutoutProgram;
    Program mShadowKeepProgram; // Both shadow programs, dropping casters behind a plane
    Program mShadowCutoutKeepProgram;
    Program mGBufferResolveProgram;
    Program mFrontDepthProgram;
    Program mFrontDepthMsProgram;
    Program mLightingProgram;
    Program mOpaqueCompositeProgram;
    Program mLightSourcesProgram; // The opaque composite with the Light Sources debug view
    Program mFogProgram;
    Program mMistMapProgram;
    Program mAirMapProgram;
    Program mStirAdvectProgram;
    Program mStirPressureProgram;
    Program mStirProjectProgram;
    Program mWorldProgram;
    Program mDofProgram;
    Program mBloomPrefilterProgram;
    Program mBloomDownProgram;
    Program mBloomUpProgram;
    Program mFinalProgram;
    Program mCopyProgram;
    Program mGroundMapProgram;
    Program mGrassProgram;
    Program mGroundMossProgram;
    Program mWallMossProgram;
    Program mWallVinesProgram;
    Program mWallGrassProgram;
    Program mFlowerProgram;
    Program mIceProgram;
    Program mLeafClaimsProgram;
    Program mLeafKeepProgram;
    Program mFloorProgram;
    Program mMossClumpMapProgram;
    Program mGrassCornerProgram;
    Program mSkyProgram;
    Program mCloudSeaProgram;
    Program mSmoothLightingProgram;
    Program mSmoothFogProgram;
    Program mTaaProgram;
    Program mFxaaProgram;
    Program mSharpenProgram;
    Program mWaterProgram;
    Program mWaterBelowProgram; // The water's surface seen from the water beneath it
    Program mSpecksProgram;
    Program mSnowProgram;
    Program mDustProgram;
    Program mWaterChurnProgram; // The water's surface where waterfalls land in it
    Program mFallProgram;
    Program mFallMistProgram;
    Program mFootprintProgram;
    Program mLavaProgram;
    Program mShimmerFinalProgram;
    Program mLavaEmbersProgram;
    Program mFlameProgram;
    Program mBlastProgram;
    Program mBlastHalfProgram; // Its fire alone, into mBlastHalf
    std::array<Program*, 58> mPrograms;

    GLuint mVao = 0;
    Texture mNoise;
    Texture mCloudTex; // The cloud layer's shapes and billows, repeating
    // How far the cloud layer's shapes and billows have drifted, and when they were last moved
    float mCloudOffset[2] = {};
    float mCloudDetailOffset[2] = {};
    float mCloudMovedAt = -1.0f;
    // How far the waves have moved, in seconds at their natural pace, and when they were last moved
    float mWaveClock = 0.0f;
    float mWavesMovedAt = -1.0f;
    float mFallClock = 0.0f; // ...and the falls, lava and flames
    float mLavaClock = 0.0f;
    float mFlameClock = 0.0f;
    // How far off each of the Sky Dome's rings pretends to be, far to near, in world units: a ring's elevation and how
    // fast the wind turns it around the sky both follow from it
    static constexpr float kCloudRingDistance[] = { 12900.0f, 3820.0f, 1850.0f };
    static constexpr int kCloudRings = (int)std::size(kCloudRingDistance);
    // How far each ring's shapes, then its billows, have turned around the sky, as the shader reads them
    float mCloudRingTurn[kCloudRings][2] = {};
    // The same for the banks of a cloud sea, far to near
    static constexpr int kCloudSeaBanks = 4;
    float mCloudSeaTurn[kCloudSeaBanks][2] = {};
    GLuint mMipSampler = 0;      // Reads the scene copy's blurred mip levels for glossy reflections
    GLuint mRawDepthSampler = 0; // Reads a shadow map's depths, without the compare, for its debug view
    GLuint mCasterVao = 0;
    GLuint mCasterVbo = 0;
    GLuint mCutoutVao = 0;
    GLuint mCutoutVbo = 0;
    GLuint mFootprintVao = 0;
    GLuint mFootprintVbo = 0;
    GLint mMaxTextureSize = 0;

    int mWidth = 0, mHeight = 0;
    Target mOpaqueScene; // color + depth copy at the opaque stage
    Target mWorldScene;  // color + depth copy at the world stage
    // Half resolution MRT: lightning, sun and depth, bounce and AO, point light shadows, and window light while any
    Target mLighting;
    // The lit opaque world, the share of its light that reflections leave on top, and how wet it is while any of it is
    Target mLit;
    bool mKeptValid = false; // mLit's share is from this frame
    bool mWetValid = false;  // ...and how wet its surfaces are
    // The opaque composite drew this frame into mLit, which holds the caustics seen through the water from above
    bool mCausticsHanded = false;
    bool mFloatLight = false;                 // The game framebuffer holds this frame's lit world, unclipped
    Target mFallMist;                         // Half resolution: the mist where waterfalls land, premultiplied
    Target mBlastHalf;                        // Half resolution: a large explosion's fire, premultiplied, and its depth
    Target mPressed;                          // How this frame's footprints tilt and shade the ground (kFootprintFs)
    std::vector<PostFxFootprint> mFootprints; // Those in view
    bool mFootprintsValid = false;            // mPressed holds them
    Target mFog;                              // Half resolution: rgb = light scattered by the air, a = transmittance
    Target mMistMap;            // The mist around the camera from above (kMistMapFs), drawn before the fog
    float mMistMapRect[4] = {}; // World x and z of its corner, world units a texel, 1 / its size in world units
    Target mAirMap;             // The air around the camera from above (kAirMapFs), drawn at each world's end
    float mAirMapRect[4] = {};  // As mMistMapRect
    float mAirTime = 0.0f;      // Seconds, as Seconds() gives them, that the air map was drawn for
    PostFxWindState mWind;      // As the air map was drawn with it
    float mFogDrifted[2] = {};  // How far the steady wind has carried the fog along x and z (StepFogMotion)
    float mFogBoiled = 0.0f;    // ...and seconds its shapes have changed for, at the rate Fog Sway sets
    float mSnowMoved[3] = {};   // How far the snow has fallen and blown, world units (StepSnow)
    float mSnowSpeed[3] = {};   // ...how fast it does, a second
    float mSnowTime = 0.0f;     // ...and when it last moved on
    // The stir map around Link (kStirAdvectFs): its state and churn, taking turns frame to frame, mStir[mStirCurrent]
    // holding the latest; the step's own targets, the pressure ending in mStirPressure[0]; where it lies, when it
    // stepped, when Link last stirred it and the scene it was stirred in; whether it holds anything
    std::array<Target, 2> mStir;
    int mStirCurrent = 0;
    Target mStirWork;
    std::array<Target, 2> mStirPressure;
    float mStirRect[4] = {};
    float mStirTime = 0.0f;
    float mStirredAt = -1e9f;
    uint32_t mStirFloorsVersion = 0;
    bool mStirValid = false;
    Target mPingA, mPingB;
    // The lighting terms and the fog, each blended with its last frames'; the image TAA gathered over the last frames
    History mLightingHistory;
    History mFogHistory;
    History mTaaHistory;
    TemporalView mView;     // This frame's camera
    TemporalView mPrevView; // Last frame's
    // The lit opaque world before anything was drawn over it, for TAA to tell what was: the lighting's own image or
    // mOpaqueCopy, 0 if not kept this frame
    GLuint mOpaqueImage = 0;
    Target mOpaqueCopy;
    // The water surface: the world it's drawn over, copied as the game was about to draw its own water
    Target mWaterBehind;
    GLuint mWaterVao = 0;
    GLuint mWaterVbo = 0;
    GLuint mFlameVao = 0;
    GLuint mFlameVbo = 0;
    bool mFlamesHeatAir = false; // The last world drawn held flames whose air wavers
    GLuint mFallVao = 0;
    GLuint mFallVbo = 0;
    GLuint mFallIbo = 0;                            // Of the mesh each of the game's triangles is split into
    GLuint mRunningWater = 0;                       // PostFxRunningWater
    std::future<PostFxRunningWater> mRunningTexels; // ...while it is made
    // Smooth and repeating: the game's textures are set to its own filtering, done in its shader
    GLuint mWaterSampler = 0;
    Target mGraded;      // The final pass's image, before FXAA and sharpening
    Target mAntiAliased; // After FXAA, before sharpening
    static constexpr int kBloomLevels = 5;
    std::array<Target, kBloomLevels> mBloomChain;

    // Both sun shadow cascades side by side: [0] near and detailed, [1] far and coarse
    static constexpr int kCascades = 2;
    DepthAtlas mShadowAtlas;
    bool mShadowsValid = false;
    float mLightViewProj[kCascades][16] = {};
    float mShadowTexelWorld[kCascades] = { 1.0f, 1.0f };

    // Cube faces of up to POSTFX_MAX_POINT_SHADOWS lights in one atlas: a column per face, a row per light
    DepthAtlas mPointShadowAtlas;
    float mPointFaceViewProj[POSTFX_MAX_POINT_SHADOWS * 6][16] = {};
    int mPointShadowSlot[POSTFX_MAX_POINT_LIGHTS] = {};     // Atlas row per light, -1 without a shadow
    float mPointShadowShown[POSTFX_MAX_POINT_SHADOWS] = {}; // PostFxPointLight::shadowShown per atlas row
    float mPointShadowBias[POSTFX_MAX_POINT_SHADOWS] = {};  // Depth bias per atlas row, for its near and far planes

    // Two orthographic depth views side by side: [0] straight down, for where rain and snow reach, and [1] from the
    // current lightning strike
    DepthAtlas mSkyAtlas;
    DepthAtlas mWarmAtlas; // A single texel (WarmCasters)
    float mSkyViewProj[2][16] = {};
    bool mRainMapValid = false;
    // More such views, back up along each of the ways wind and gusts blow snow down, and how many are drawn so far
    DepthAtlas mSnowWayAtlas;
    float mSnowWayViewProj[kSnowWays][16] = {};
    int mSnowWaysDrawn = 0;
    bool mLightningMapValid = false;

    // The windows lit this frame, and what stands in each one's light, a column per window
    PostFxLitWindows mWindows;
    DepthAtlas mWindowAtlas;
    bool mWindowMapsValid = false;

    // The opaque world's G-buffer: [0] normal map tilt and AO, [1] material and [3] relief, from texture packs' LabPBR
    // maps, and [2] lit models' own normals. Multisampled textures stand in while drawing when the game framebuffer
    // uses MSAA.
    static constexpr int kGBufferTargets = 5;
    std::array<Texture, kGBufferTargets> mGBuffer;
    std::array<GLuint, kGBufferTargets> mGBufferMsaa{};
    uint32_t mGBufferSamples = 0;
    GLuint mGBufferResolveFbo = 0;
    GLuint mGBufferCheckedFbo = 0; // Game framebuffer the current G-buffer was last checked against
    bool mGBufferAttaches = false; // Whether it attaches to that framebuffer
    bool mGBufferActive = false;   // Attached to the game framebuffer
    bool mGBufferValid = false;
    bool mGBufferMaps = false;         // Its material map targets were drawn
    bool mGBufferMotion = false;       // ...and its motion target
    bool mMapsValid = false;           // This frame's material maps can be shaded with
    bool mSurfaceNormalsValid = false; // Likewise lit models' normals
    bool mMotionValid = false;         // ...and actors' motion, which TAA follows them back by
    float mGBufferLastUsed = 0.0f;

    // The view depth of the nearest mostly opaque surface the translucent world drew, which may not write depth
    // (multisampled while drawing when the game framebuffer is), and the depth the fog and depth of field measure to:
    // the nearer of it and the scene's
    Texture mTranslucentDepth;
    GLuint mTranslucentDepthMsaa = 0;
    uint32_t mTranslucentDepthSamples = 0;
    GLuint mTranslucentCheckedFbo = 0;    // Game framebuffer the target was last checked against
    bool mTranslucentAttaches = false;    // Whether it attaches to that framebuffer
    bool mTranslucentDepthActive = false; // Attached to the game framebuffer
    bool mTranslucentDepthDrawn = false;  // Holds this world's translucent surfaces
    float mTranslucentDepthLastUsed = 0.0f;
    Target mFrontDepth;
    bool mFrontDepthValid = false;
    bool mShownThroughFallsValid = false; // ...and holds the share of what lies behind waterfalls that shows
    uint32_t mFallsSeenVersion = 0;       // The floorsVersion of the scene falls were last seen in
    Target mSplitOff;                     // The frame drawn with the effects off, for the Shaders Off | On debug view

    float mLightingLastRun = -1.0f; // Seconds; keeps the game framebuffer float a while after the lighting stops
    int mFloatRoundsDown = -1;      // Whether float writes round down: 1 or 0, -1 until measured

    uint32_t mFrame = 0;
    std::chrono::steady_clock::time_point mStartTime;
    float mTime = 0.0f; // Seconds, for animated effects

    // The ground around the camera from straight above, which grass grows from: [0] its grassy color and [1] its
    // height, grassiness and coverage
    Target mGroundMap;
    // The scene's grass floors from straight above: their height, under the ground map's center
    Target mFloorMap;
    // Where the ground drops away near each of the ground map's texels, which grass leans out over (kGrassCornerFs)
    Target mCornerMap;
    // Where moss's plants within reach lie in their clumps, worked out once for each instead of by each of its
    // vertices: a square of texels for the ground's plants, one at each one's root, then one for each world plane
    // walls' plants lie nearest, which read the texel they lie in. Each square's cells wrap around it, each at its cell
    // modulo its size, so as the camera moves only the cells coming into reach are drawn.
    Target mMossClumpMap;
    struct MossClumpMapKey {
        float cell = 0.0f; // On a grid of cells this many world units apart
        float span = 0.0f; // With clumps this many world units across
        int size = 0;      // Texels along a square's side
        struct Square {
            bool held = false;    // Holds the cells from origin on
            bool current = false; // Drawn for this frame's camera
            float origin[2] = {}; // The first cell it holds along each side
        };
        std::array<Square, 4> squares; // As MossClumpSquare orders them
    } mMossClumpMapKey;
    Target mLeafClaims;     // Where the leaves near enough to grow claim room, the strongest in each cell
    Target mLeafKeep;       // Whether the leaf holding each claim map texel keeps its room
    float mLeafRoom = 0.0f; // The room the maps were made for, 0 where there are none
    bool mGroundMapValid = false;
    bool mCornerMapValid = false; // mCornerMap was drawn with the ground map, for grass rounding the tops of walls
    // Where the ground map lies and what it was last drawn from. It is kept until any of it changes.
    struct GroundMapKey {
        std::array<float, 3> center = {};
        float halfSize = 0.0f;
        uint32_t floorsVersion = 0; // Of the grass floors
        bool autoPlants = false;
        bool mossForGrass = false;
        bool mossSurfaceColor = false;
        bool operator==(const GroundMapKey&) const = default;
    } mGroundMapKey;
    std::vector<float> mMappedVerts;
    std::vector<PostFxGroundBatch> mMappedBatches;
    float mCornerMapRadius = -1.0f; // The corner radius mCornerMap holds for the ground map's ground, -1 for none
    // The map's grid of tiles, marking those where grass and moss may grow, and the ground's height range
    struct GroundTiles {
        int first[2] = {};
        int count = 0;
        std::vector<uint8_t> hasGrass;
        std::vector<uint8_t> hasMoss;
        bool anyMoss = false;
        float minY = 0.0f, maxY = 0.0f;
    } mGroundTiles;
    GLuint mGroundVao = 0;
    GLuint mGroundVbo = 0;
    GLuint mFloorVao = 0;
    GLuint mFloorVbo = 0;
    uint32_t mFloorsUploaded = 0; // Version of the floors in mFloorVbo, 0 for none
    // The tiles of cells grass may grow in this frame, as world x and z: all of them, which large clumps grow in, and
    // grouped by how many of their cells and blades can show. Moss groups its own.
    std::vector<float> mGrassTiles;
    struct GrassTileGroup {
        int stride; // Every stride'th cell along each side
        int blades;
        std::vector<float> tiles;
    };
    std::vector<GrassTileGroup> mGrassTileGroups;
    // The tiles moss may grow in this frame, grouped by how many of their cells can show
    std::vector<GrassTileGroup> mMossTileGroups;
    // Triangles as the placed plants' shaders read them, with the texels last uploaded, so the same ones aren't sent
    // again
    struct TriangleTexture {
        Texture texture;
        std::vector<float> texels;
    };
    // Plants on walls: the wall triangles' corners as the shader reads them, and the instances that draw them a wall
    // batch at a time. Moss instances draw a triangle's clumps (the triangle, its first clump, how many it has and
    // every how many are drawn); vine instances one plant each (the triangle, where on it the plant's top is, and the
    // height it roots at below, as float bits), chosen here from the floors under them.
    TriangleTexture mWallTris;
    std::vector<float> mTriangleTexels;
    struct PlacedPlant {
        uint8_t flag;   // Its kPostFxWallMoss, ... flag
        float cellArea; // A clump to about every this much of a triangle's area
        float reach;
        float pad; // How far its clumps reach out of their triangle's bounds
        bool thin; // Whether clumps further off draw only every second or fourth
    };
    struct PlantDraw {
        size_t batch;
        size_t firstInstance;
        size_t instances;
    };
    struct PlantInstances {
        std::vector<int32_t> clumps;
        std::vector<PlantDraw> draws;
    };
    PlantInstances mWallMoss;
    PlantInstances mWallVines;
    PlantInstances mWallGrass;
    std::vector<VineSpot> mVineSpots;
    // Each wall triangle's vine candidates, which only change with the floors, the water and the settings that place
    // them: their floor lookups and growth map reads are made once, and each frame only checks their reach
    struct VineCandidateCache {
        std::unordered_map<uint64_t, std::vector<VineCandidate>> triangles;
        uint32_t floorsVersion = 0;
        uint64_t water = 0;
        float density = 0.0f;
        float height = 0.0f;
        float hangDensity = 0.0f;
        float hangLength = 0.0f;
        float leafSize = 0.0f;
        bool valid = false;
    } mVineCandidates;
    std::vector<int32_t> mVineClaims; // Every plant within reach, on screen or not, whose leaves claim room
    // What the leaf maps were last made from, so they are made again only when it changes
    std::vector<int32_t> mClaimedVines;
    std::array<float, 6> mClaimedSettings = {};
    // The world and walls the vine spots were found for, and the wall triangles uploaded from. The world's end reuses
    // them when no walls were captured after its plants drew.
    struct WallsSeen {
        uint32_t world = 0;
        size_t verts = 0;
        bool valid = false;

        bool Matches(const PostFxFrame& frame) const {
            return valid && world == frame.world && verts == frame.wallVertCount;
        }
    };
    WallsSeen mVineSpotsSeen;
    WallsSeen mWallTrisSeen;
    // The batches that grow a plant with their triangles alone, gathered so that the rest aren't uploaded for it, and
    // those triangles as uploaded
    struct PlantSurfaces {
        std::vector<PostFxGroundBatch> batches;
        std::vector<float> verts;
        TriangleTexture tris;

        void Clear();
        void Gather(const float* from, const PostFxGroundBatch* fromBatches, size_t count, uint8_t flag);
        size_t VertCount() const;
    };
    // Ice crystals: the ground and walls that grow them, and the instances that draw them, each some of the crystals on
    // a patch of a triangle (the triangle, the patch's code, the first crystal, and how many the patch has)
    PlantSurfaces mIceSurfaces;
    PlantInstances mIce;
    // Flowers: the ground that grows them, the instances that draw them, and their images
    PlantSurfaces mFlowerGround;
    PlantInstances mFlowers;
    Texture mFlowerAtlas;
    uint32_t mFlowerAtlasVersion = 0;
    PostFxFloorIndex mFloorIndex;
    // The scene's ground from above (PostFxTerrainMap), heights relative to mTerrainBaseY, built from the floors once:
    // the mist's heights, the layers of floors and their edges
    Texture mTerrain;
    Texture mTerrainLayers;
    Texture mTerrainEdges;
    float mTerrainRect[4] = {}; // World x and z of its corner, then 1 / its size along each
    float mTerrainBaseY = 0.0f;
    uint32_t mTerrainVersion = 0;
    bool mTerrainBuilt = false;
    // The lava of the rooms loaded: how far from a shore each point lies, and the light it throws, a 3D texture
    GLuint mLavaShore = 0;
    GLuint mLavaLight = 0;
    PostFxLavaMap mLavaMap; // Its texels are on the GPU and dropped
    // The pattern of its crust (PostFxLavaPattern), made with the first map
    GLuint mLavaCells = 0;
    GLuint mLavaChips = 0;
    struct LavaMade {
        PostFxLavaMap map;
        PostFxLavaPattern pattern; // Empty but the first time
    };
    std::future<LavaMade> mLavaMaking;
    bool mLavaMade = false; // Once, for the version and range that follow
    uint32_t mLavaVersion = 0;
    float mLavaRange = 0.0f;
    uint32_t mLavaMapVersion = 0; // Of the map in the textures
    bool mLavaShown = false;      // Its light may show in this view
    bool mLavaAirShown = false;   // ...and so may the air over it
    GLuint mPlantVao = 0;
    GLuint mPlantClumpVbo = 0;

    std::unique_ptr<PostFxDevTools> mDevTools;
};

// The instances that draw a plant on the batches whose growth maps grow it, each of a batch's triangles added by add
template <typename AddTriangle>
void PostFxOGL::FindPlantInstances(const PostFxGroundBatch* batches, size_t count, uint8_t flag, PlantInstances& out,
                                   AddTriangle add) {
    for (size_t b = 0; b < count; b++) {
        const PostFxGroundBatch& batch = batches[b];
        if ((batch.material.placedPlants & flag) == 0) {
            continue;
        }
        const size_t firstInstance = out.clumps.size() / 4;
        for (size_t v = batch.firstVert; v + 2 < batch.firstVert + batch.vertCount; v += 3) {
            add(b, (int)(v / 3));
        }
        const size_t instances = out.clumps.size() / 4 - firstInstance;
        if (instances > 0) {
            out.draws.push_back({ b, firstInstance, instances });
        }
    }
}

} // namespace Fast
#endif
