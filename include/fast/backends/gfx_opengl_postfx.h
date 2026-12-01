#ifdef ENABLE_OPENGL
#pragma once

#include <array>
#include <chrono>
#include <memory>
#include <unordered_map>
#include <vector>

#include "gfx_opengl.h"
#include "../postfx_backend.h"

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
    // The GL backend's framebuffers, which the interface names by index
    explicit PostFxOGL(std::vector<FramebufferOGL>& framebuffers);
    ~PostFxOGL() override;
    PostFxOGL(const PostFxOGL&) = delete;
    PostFxOGL& operator=(const PostFxOGL&) = delete;

    PostFxCaps GetPostFxCaps() override;
    void ApplyPostFx(int fbId, const PostFxFrame& frame) override;
    void PreparePostFxGrass(const PostFxFrame& frame) override;
    void DrawPostFxGrass(int fbId, const PostFxFrame& frame) override;
    bool BeginPostFxGBuffer(int fbId, float parallaxDepth, bool materialMaps) override;
    void EndPostFxGBuffer(int fbId) override;
    void SetPostFxGBufferWrite(bool enable) override;
    bool WantsFloatGameFramebuffer() override;
    void SetFramebufferFloat(int fbId, bool enable) override;
    void UploadMaterialMap(const TextureMipLevel* levels, size_t count) override;
    void SetMaterialMapWrap(int slot, uint8_t cms, uint8_t cmt) override;
    void SetNormalMapHeights(int tex, const NormalMapHeights& heights) override;

    // The GL backend's hooks
    // It turned blending on, which the G-buffer's targets must not do
    void OnBlendEnabled();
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
        kClouds = 1 << 4,  // Needs kCore
        kBeams = 1 << 5,   // Needs kCore
        kWindows = 1 << 6, // Needs kCore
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

    struct SavedState {
        GLint readFbo, drawFbo, program, vao, arrayBuffer, activeTexture, depthFunc;
        GLfloat polygonOffsetFactor, polygonOffsetUnits;
        GLint viewport[4], scissorBox[4];
        GLint boundTextures[24];
        GLboolean blend, depthTest, scissorTest, cullFace, polygonOffset, depthMask, depthClamp;
    };

    // A game framebuffer by id, or null
    FramebufferOGL* Framebuffer(int fbId);
    void Apply(const FramebufferOGL& target, const PostFxFrame& frame);
    // Attaches the G-buffer to the game framebuffer for the opaque world, then resolves and detaches it
    bool BeginGBuffer(const FramebufferOGL& target, bool blending, bool materialMaps);
    void EndGBuffer(const FramebufferOGL& target);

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
    void AdvanceClouds(const PostFxFrame& frame);
    void DriftCloudRings(const PostFxFrame& frame, const float windMoved[2]);
    void SetCloudUniforms(Program& p, const PostFxFrame& frame);
    void SetCloudRingUniforms(Program& p, const PostFxFrame& frame);
    void SetBeamUniforms(Program& p, const PostFxFrame& frame);
    void SetStarUniforms(Program& p, const PostFxFrame& frame);
    void RunSkyPass(const FramebufferOGL& target, const PostFxFrame& frame);
    // Windows, in gfx_opengl_postfx_windows.cpp
    void SelectWindows(const PostFxFrame& frame);
    void RenderWindowMaps(const PostFxFrame& frame);
    void SetWindowUniforms(Program& p, float strength);
    void EnsureCasterBuffers();
    void EnsureTarget(Target& t, int width, int height, std::initializer_list<GLenum> colorFormats, bool withDepth);
    void EnsureDepthAtlas(DepthAtlas& atlas, int width, int height, const char* what);
    bool EnsureGBuffer(int width, int height, uint32_t samples);
    void AttachGBuffer(bool attach);
    void ResolveGBuffer(const FramebufferOGL& target);
    void DisableGBufferBlend();
    void DestroyGBuffer();
    static void DestroyTexture(Texture& tex);
    static void DestroyTarget(Target& t);
    static void DestroyDepthAtlas(DepthAtlas& atlas);

    void CaptureScene(const FramebufferOGL& source, Target& dest, bool color, bool depth);
    void BeginDepthPass(const DepthAtlas& atlas, bool clampDepth);
    void BeginDepthView(int x, int y, int size);
    void EndDepthPass();
    void UploadCasters(const PostFxFrame& frame);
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
    void SetPlannedPointLights(Program& p, const PostFxFrame& frame, const PostFxOpaquePlan& plan);
    void SetPlannedWindows(Program& p, const PostFxFrame& frame, const PostFxOpaquePlan& plan);
    Program& OpaqueCompositeProgram(const PostFxSettings& s);
    void SetWaterUniforms(Program& p, const PostFxParams& params);
    void BindTexture(int unit, GLuint texture);
    void DrawFullscreen(GLuint fbo, int width, int height);

    void RunOpaqueStage(const FramebufferOGL& target, const PostFxFrame& frame, const PostFxOpaquePlan& plan);
    void LightOpaqueWorld(const FramebufferOGL& target, const PostFxFrame& frame, const PostFxOpaquePlan& plan);
    void RunLightingPass(const PostFxFrame& frame, const PostFxOpaquePlan& plan);
    void DrawLitWorld(const FramebufferOGL& target, const PostFxFrame& frame, const PostFxOpaquePlan& plan);
    void RunOpaqueComposite(GLuint fbo, int width, int height, const PostFxFrame& frame, const PostFxOpaquePlan& plan,
                            bool floatTarget);
    void RunCopy(const FramebufferOGL& target, GLuint source);
    bool FloatWritesRoundDown(GLenum format);
    bool MeasureFloatRounding(GLenum format);
    bool EnsureWorldTargets(const FramebufferOGL& target, const PostFxWorldPlan& plan);
    void RunWorldStage(const FramebufferOGL& target, const PostFxFrame& frame, const PostFxWorldPlan& plan);
    void RunFog(const PostFxFrame& frame, const PostFxWorldPlan& plan);
    // Grass, in gfx_opengl_postfx_grass.cpp
    bool EnsureGroundTargets();
    bool RenderGroundMap(const PostFxFrame& frame);
    void DrawGrassFloors(const PostFxParams& params);
    void DrawSolidGround(const PostFxFrame& frame);
    void DrawGroundOverlays(const PostFxFrame& frame);
    void DrawGroundBatches(const PostFxFrame& frame, bool overlays);
    void MarkGroundTiles(const PostFxFrame& frame);
    void FindGrassTiles(const PostFxFrame& frame);
    void DrawGrass(const FramebufferOGL& target, const PostFxFrame& frame);
    void SetGrassUniforms(Program& p, const PostFxFrame& frame);
    void DrawGrassTiles(Program& p);

    GLuint RunWorldPass(const PostFxFrame& frame, const PostFxWorldPlan& plan, GLuint source, Target& dest);
    GLuint RunDof(const PostFxFrame& frame, GLuint source, Target& dest);
    GLuint RunBloom(GLuint source, float threshold);
    void RunFinal(const FramebufferOGL& target, const PostFxFrame& frame, const PostFxWorldPlan& plan, GLuint source,
                  GLuint bloom);

    std::vector<FramebufferOGL>& mFrameBuffers;
    float mParallaxDepth = 0.0f;           // How deep the G-buffer's normal map heights cut, in texture widths
    NormalMapHeights mNormalMapHeights[2]; // Of texture 0 and 1's selected normal maps
    bool mNormalMapMirror[2][2] = {};      // Their samplers mirror every other repeat, in s and t
    Program mShadowProgram;
    Program mShadowCutoutProgram;
    Program mShadowKeepProgram; // Both shadow programs, dropping casters behind a plane
    Program mShadowCutoutKeepProgram;
    Program mGBufferResolveProgram;
    Program mLightingProgram;
    Program mOpaqueCompositeProgram;
    Program mLightSourcesProgram; // The opaque composite with the Light Sources debug view
    Program mFogProgram;
    Program mWorldProgram;
    Program mDofProgram;
    Program mBloomPrefilterProgram;
    Program mBloomDownProgram;
    Program mBloomUpProgram;
    Program mFinalProgram;
    Program mCopyProgram;
    Program mGroundMapProgram;
    Program mGrassProgram;
    Program mGrassFloorProgram;
    Program mSkyProgram;
    std::array<Program*, 20> mPrograms;

    GLuint mVao = 0;
    Texture mNoise;
    Texture mCloudTex; // The cloud layer's shapes and billows, repeating
    // How far the cloud layer's shapes and billows have drifted, and when they were last moved
    float mCloudOffset[2] = {};
    float mCloudDetailOffset[2] = {};
    float mCloudMovedAt = -1.0f;
    // The Sky Dome's rings of clouds each drift in two copies taking turns: each is carried along for a while, then
    // fades out as the other fades in, and starts over elsewhere. Carried far, a copy would pile its clouds up on one
    // side of the eye and stretch them out on the other.
    struct CloudRingDrift {
        float carried[2][2] = {}; // World x and z each copy's clouds have moved, against the eye, since it started
        float start[2] = { 0.0f, 0.5f }; // Where along the ring's shapes each copy started
        float age = 0.0f;                // Through the cycle, 0 to 1
    };
    static constexpr int kCloudRings = 3;
    std::array<CloudRingDrift, kCloudRings> mCloudRings;
    float mCloudEye[3] = {};     // Where the eye was when the clouds last moved
    GLuint mMipSampler = 0;      // Reads the scene copy's blurred mip levels for glossy reflections
    GLuint mRawDepthSampler = 0; // Reads a shadow map's depths, without the compare, for its debug view
    GLuint mCasterVao = 0;
    GLuint mCasterVbo = 0;
    GLuint mCutoutVao = 0;
    GLuint mCutoutVbo = 0;
    GLint mMaxTextureSize = 0;

    int mWidth = 0, mHeight = 0;
    Target mOpaqueScene; // color + depth copy at the opaque stage
    Target mWorldScene;  // color + depth copy at the world stage
    // Half resolution MRT: lightning, sun and depth, bounce and AO, point light shadows, and window light while any
    Target mLighting;
    Target mLit;              // The lit opaque world, and the share of its light that reflections leave on top
    bool mKeptValid = false;  // mLit's share is from this frame
    bool mFloatLight = false; // The game framebuffer holds this frame's lit world, unclipped
    Target mFog;              // Half resolution: rgb = light scattered by the air, a = transmittance
    Target mPingA, mPingB;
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
    int mPointShadowSlot[POSTFX_MAX_POINT_LIGHTS] = {};    // Atlas row per light, -1 without a shadow
    float mPointShadowBias[POSTFX_MAX_POINT_SHADOWS] = {}; // Depth bias per atlas row, for its near and far planes

    // Two orthographic depth views side by side: [0] straight down, for where rain reaches, and [1] from the
    // current lightning strike
    DepthAtlas mSkyAtlas;
    float mSkyViewProj[2][16] = {};
    bool mRainMapValid = false;
    bool mLightningMapValid = false;

    // The windows lit this frame, and what stands in each one's light, a column per window
    PostFxLitWindows mWindows;
    DepthAtlas mWindowAtlas;
    bool mWindowMapsValid = false;

    // The opaque world's G-buffer: [0] normal map tilt and AO, [1] material and [3] relief, from texture packs' LabPBR
    // maps, and [2] lit models' own normals. Multisampled textures stand in while drawing when the game framebuffer
    // uses MSAA.
    static constexpr int kGBufferTargets = 4;
    std::array<Texture, kGBufferTargets> mGBuffer;
    std::array<GLuint, kGBufferTargets> mGBufferMsaa{};
    uint32_t mGBufferSamples = 0;
    GLuint mGBufferResolveFbo = 0;
    GLuint mGBufferCheckedFbo = 0; // Game framebuffer the current G-buffer was last checked against
    bool mGBufferAttaches = false; // Whether it attaches to that framebuffer
    bool mGBufferActive = false;   // Attached to the game framebuffer
    bool mGBufferValid = false;
    bool mGBufferMaps = false;         // Its material map targets were drawn
    bool mMapsValid = false;           // This frame's material maps can be shaded with
    bool mSurfaceNormalsValid = false; // Likewise lit models' normals
    float mGBufferLastUsed = 0.0f;

    float mLightingLastRun = -1.0f; // Seconds; keeps the game framebuffer float a while after the lighting stops
    int mFloatRoundsDown = -1;      // Whether float writes round down: 1 or 0, -1 until measured

    uint32_t mFrame = 0;
    std::chrono::steady_clock::time_point mStartTime;
    float mTime = 0.0f; // Seconds, for animated effects

    // The ground around the camera from straight above, which grass grows from: [0] its grassy color and [1] its
    // height, grassiness and coverage
    Target mGroundMap;
    // The scene's grass floors from straight above: their height, under the ground map's center
    Target mGrassFloorMap;
    bool mGroundMapValid = false;
    uint32_t mGroundMapFloorsVersion = 0; // The grass floors the map was drawn with
    float mGroundMapCenter[3] = {};
    float mGroundMapHalfSize = 0.0f;
    // The map's grid of tiles, marking those with ground, and the ground's height range
    struct GroundTiles {
        int first[2] = {};
        int count = 0;
        std::vector<uint8_t> hasGround;
        float minY = 0.0f, maxY = 0.0f;
    } mGroundTiles;
    GLuint mGroundVao = 0;
    GLuint mGroundVbo = 0;
    GLuint mGrassFloorVao = 0;
    GLuint mGrassFloorVbo = 0;
    std::vector<float> mGrassTiles; // World x and z of each tile of cells grass may grow in this frame

    std::unique_ptr<PostFxDevTools> mDevTools;
};

} // namespace Fast
#endif
