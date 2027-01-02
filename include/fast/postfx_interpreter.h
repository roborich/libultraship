#pragma once

#include <cstdint>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "fast/material_maps.h"
#include "fast/postfx_capture.h"
#include "fast/postfx_falls.h"
#include "fast/postfx_blasts.h"
#include "fast/postfx_flames.h"
#include "fast/postfx_point_shadows.h"
#include "fast/postfx_flowers.h"
#include "fast/postfx_motion.h"
#include "fast/postfx_pick.h"
#include "fast/postfx_sway.h"
#include "fast/postfx_water.h"

namespace Fast {

class Interpreter;
class PostFxBackend;
struct ColorCombiner;
struct LoadedVertex;
struct ShaderProgram;

// The RSP's fog and the RDP's viewport as a draw left them, which a post-fx frame's fog and view follow
struct PostFxDrawState {
    float fogMul = 0.0f;
    float fogOffset = 0.0f;
    float fogColor[3] = {};
    int viewport[4] = {};
};

// What post-fx does with a triangle
struct PostFxTriangle {
    bool opaqueSurface = false; // Depth-writing and unblended: it fills the G-buffer and casts shadows
    bool captureCutout = false; // An alpha-tested shadow caster, captured with its texture coordinates
    bool captureGround = false; // A surface plants may grow from, captured with its textures and color
    bool wall = false;          // ...that doesn't face up, so only growth maps' moss grows on it
    bool onActor = false;       // ...or an actor's, kept with the walls however it faces, for its ice crystals
    bool worldSurface = false;  // Not a rectangle or drawn offscreen, so it lies somewhere in the world
    bool water = false;         // A water surface the game draws, which post-fx draws in its place
    bool fall = false;          // A waterfall's, taken from the game's draws whole
    bool flame = false;         // A flame's, likewise
    float waveScale = 1.0f;     // ...its water box's (PostFxWaveScale)
    float lodFrac = 0.0f;       // ...and what the combiner's LOD fraction reads for it
};

// The LabPBR maps one texture of a triangle draws
struct MaterialLayer {
    uint32_t normalMap = 0; // GL textures of the maps drawn, 0 for a kind that is off or not ready
    uint32_t specularMap = 0;
    NormalMapHeights heights;
};

// What a triangle writes to the G-buffer, its model's own normal and its textures' LabPBR maps, and whether its depth
// goes to the translucent depth
struct MaterialDraw {
    bool gbufferWrite = false;     // The triangle is an opaque world surface, filling the G-buffer
    bool surfaceNormal = false;    // It is lit, so its vertices carry normals
    bool motion = false;           // It is an actor's, so its vertices carry how far they moved
    bool translucentDepth = false; // A translucent world surface, whose depth the translucent depth target takes
    MaterialLayer layers[2];       // Of texture 0 and 1
    uint64_t shaderOpts = 0;       // SHADER_OPT bits of the program that draws them

    // Its vertices carry their position for a normal map of a texture the shader samples
    bool NormalMapped(const bool usedTextures[2]) const {
        return (usedTextures[0] && layers[0].normalMap != 0) || (usedTextures[1] && layers[1].normalMap != 0);
    }
};

// A vertex's normal turned into world space by its model's matrix, as the game's own lighting turns the lights the
// other way. Zero for a vertex without one (n null) or whose normal is zero.
void PostFxWorldNormal(const float modelview[4][4], const int8_t* n, float out[3]);

// The interpreter's side of post-fx. At the game's G_POSTFX markers it opens and closes the world and hands each
// stage to the backend; in between it captures shadow casters and draws texture packs' material maps into the
// G-buffer.
// A shift of clip x and y per unit of w, which moves a vertex by the same share of a pixel at any depth
struct PostFxJitter {
    bool on = false;
    float x = 0.0f, y = 0.0f;

    void Apply(float& clipX, float& clipY, float w) const {
        if (on) {
            clipX += x * w;
            clipY += y * w;
        }
    }
};

class InterpreterPostFx {
  public:
    explicit InterpreterPostFx(Interpreter& gfx);

    // A frame's display list may hold no markers, or open a world without closing it
    void ResetFrame();
    // A G_POSTFX marker: a world stage with its PostFxParams, or a sway marker with its PostFxSway
    void Run(int stage, const void* data);
    // Picks the game framebuffers' color format for the coming frame
    void PrepareGameFramebuffers(int gameFb, int resolvedFb);
    // They hold floats this frame, which the window's framebuffer can't, so the game draws offscreen
    bool FloatGameFb() const {
        return mFloatGameFb;
    }
    // The Shaders Off | On debug view draws each frame twice: first as if post-fx weren't there, keeping the image for
    // the left of the view, then as usual. Whether the last world asked for it and the game draws to its own
    // framebuffer, where the off pass's image can be kept.
    bool SplitsView() const;
    // A pass over the frame's display list into the game framebuffer: the off pass, or the frame's own, which learns
    // again whether the view is split
    void BeginPass(bool off);
    // After the off pass, keeps its image; after the frame's own, puts that image left of the split
    void EndPass();
    // The draw is one the game only makes for the off pass
    bool SkipsDraws() const {
        return mOffOnly && !mOffPass;
    }

    bool IsBillboardMatrix(const void* addr) const {
        return mCapture.IsBillboardMatrix(addr);
    }
    bool IsGroundMatrix(const void* addr) const {
        return mCapture.IsGroundMatrix(addr, mSway.SwaysCards());
    }
    // Shadow casters, the ground, the G-buffer's surfaces and swaying plants need world positions and normals
    bool WantsWorldPositions() const {
        return mCapture.CapturingCasters() || mCapture.CapturingGround() || mGBufferFb >= 0 || mSway.On() ||
               mWater.On() || mFalls.On() || mFlames.On() || mPick.On();
    }
    // Finds the shading color of what the next world shows along a ray
    PostFxShadePick& ShadePick() {
        return mPick;
    }
    // Whether a draw with this fog position blends toward the fog color with distance. With the game's fog off, only
    // the scene's own fog is dropped: actors' fog effects, like the flash of a hit enemy, set positions of their own.
    bool DrawsFog(int16_t fogMul, int16_t fogOffset) const {
        return mGameFog || fogMul != mSceneFogMul || fogOffset != mSceneFogOffset;
    }
    // The game's own plants: the model being drawn sways, and so do the cards of the textures it names
    const PostFxPlantSway& Sway() const {
        return mSway;
    }
    // The model matrix vertices load with from now on, after the game loads or pops one
    void OnModelview(const float model[4][4]) {
        mMotion.SetModel(model);
    }
    // How far a vertex at object position ob, now at world, moves in clip x, y and w back to where it was last frame,
    // through this frame's camera, before the aspect ratio's adjustment
    template <typename T> void VertexMotion(const T ob[3], const float world[3], float out[3]) const {
        float offset[3], clip[4];
        if (!mMotion.VertexMotion(ob, world, offset)) {
            out[0] = out[1] = out[2] = 0.0f;
            return;
        }
        ClipOffset(offset, clip);
        out[0] = clip[0];
        out[1] = clip[1];
        out[2] = clip[3];
    }
    // Moves a vertex of the swaying model, drawn with this model matrix, by the wind: its world position and its clip
    // position, before the aspect ratio's adjustment
    void SwayVertex(const float model[4][4], float world[3], float& x, float& y, float& z, float& w) const;
    // The corners of a triangle of a swaying plant's card, moved by the wind into out. False where the triangle isn't
    // one, leaving out as it is.
    bool SwayCard(LoadedVertex* const v[3], LoadedVertex out[3]) const;
    bool IsFallTexture(std::string_view texPath) const {
        return mFalls.IsFallTexture(texPath);
    }
    bool IsFlameTexture(std::string_view texPath) const {
        return mFlames.IsFlameTexture(texPath);
    }
    const MaterialMaps* FindMaterialMaps(std::string_view texPath);
    const Fast::Texture* FindGrowthMap(std::string_view texPath);
    void ClearMaterialMaps();
    void OnShaderCacheClear() {
        mPrevMaterialProgram = {};
    }

    // Captures a solid shadow caster before view culling, since geometry outside the view still casts into it
    PostFxTriangle BeginTriangle(const LoadedVertex* v1, const LoadedVertex* v2, const LoadedVertex* v3,
                                 bool offscreenTarget) {
        PostFxTriangle tri;
        if (!offscreenTarget && (mCapture.CapturingCasters() || mCapture.InOpaqueWorld() ||
                                 mCapture.CapturingGround() || mWater.On() || mFalls.On() || mFlames.On())) {
            tri = ClassifyTriangle(v1, v2, v3);
            if (mPick.On() && tri.opaqueSurface) {
                PickTriangle(v1, v2, v3);
            }
        } else {
            DrawHeldWater();
        }
        tri.worldSurface = !offscreenTarget;
        return tri;
    }
    // Draws the water, waterfalls and flames held back from the game framebuffer before the game draws elsewhere or
    // copies it
    void DrawHeldWater() {
        BreakWaterRun();
        DrawFalls();
        DrawFlames();
    }
    void AddCutout(uint32_t textureId, bool billboard, const PostFxCutoutVertex tri[3]) {
        mCapture.AddCutout(textureId, billboard, tri);
    }
    // A ground triangle drawn with the current combiner, which reads the textures marked used
    void AddGround(const PostFxTriangle& tri, const bool usedTextures[2], PostFxGroundVertex verts[3]);
    // A water triangle drawn with the current combiner, which reads the textures marked used
    void AddWater(const PostFxTriangle& tri, const bool usedTextures[2], const PostFxGroundVertex verts[3]);
    // depthTested: compared with the depth buffer by its vertices' depth rather than the RDP's primitive depth
    MaterialDraw SelectMaterialDraw(const ColorCombiner* comb, const PostFxTriangle& tri, bool drawn, bool depthTested);
    void BindMaterialMaps(const MaterialDraw& material, int tex, uint8_t cms, uint8_t cmt);
    ShaderProgram* MaterialShaderProgram(const ColorCombiner* comb, uint32_t tm, const MaterialDraw& material);
    // Which of the post-fx targets the draw writes: the G-buffer or the translucent depth
    void SetTargetWrites(const MaterialDraw& material);
    const float* Eye() const {
        return mCapture.Eye();
    }
    // How TAA shifts a triangle's clip positions: by the world's sub-pixel jitter. Rectangles stay put.
    PostFxJitter TriangleJitter(bool rect) const {
        return mJitterOn && !rect ? ViewportJitter() : PostFxJitter{};
    }

  private:
    PostFxTriangle ClassifyTriangle(const LoadedVertex* v1, const LoadedVertex* v2, const LoadedVertex* v3);
    void PickTriangle(const LoadedVertex* v1, const LoadedVertex* v2, const LoadedVertex* v3);
    bool IsPlantSurface(const LoadedVertex* v1, const LoadedVertex* v2, const LoadedVertex* v3,
                        PostFxTriangle& tri) const;
    bool IsWaterSurface(const LoadedVertex* v1, const LoadedVertex* v2, const LoadedVertex* v3, float& waveScale);
    bool IsRoomWater(const LoadedVertex* v1, const LoadedVertex* v2, const LoadedVertex* v3) const;
    void TrackWaterRun(bool water);
    void BreakWaterRun();
    void DrawWaterRun();
    bool TakeFall(const LoadedVertex* v1, const LoadedVertex* v2, const LoadedVertex* v3);
    bool InsideFountain(const LoadedVertex* v1, const LoadedVertex* v2, const LoadedVertex* v3) const;
    void DrawFalls();
    bool TakeFlame(const LoadedVertex* v1, const LoadedVertex* v2, const LoadedVertex* v3);
    void DrawFlames();
    void DrawBlast(const PostFxBlast& blast);
    bool DrawsFallTexture() const;
    void TexelsOf(const LoadedVertex& v, float out[2]) const;
    bool LoadedTexturesGrow(uint8_t plants) const;
    void ClipOffset(const float offset[3], float out[4]) const;
    bool SwaysCardTriangle(LoadedVertex* const v[3]) const;
    void CardTextureDown(LoadedVertex* const v[3], float down[3]) const;
    void SelectMaterialMaps(const ColorCombiner* comb, MaterialDraw& draw, bool drawn);
    const MaterialMaps* DrawnMaps(const ColorCombiner* comb, int tex) const;
    void SelectMaterialLayer(const MaterialMaps& maps, int tex, MaterialDraw& draw, bool drawn);
    void BindMaterialMap(int slot, uint32_t texture, uint8_t cms, uint8_t cmt);
    void FindHeightMaps(PostFxGroundMaterial& material, const MaterialMaps* const maps[2]);
    void ForgetBoundMaps();
    uint32_t MapTexture(const MaterialMaps& maps, bool specular, bool mayUpload);
    uint32_t GrowthTexture(const Fast::Texture* map);
    void UploadPendingGrowthMaps();
    void ReleaseIdleMapTextures();
    void ReleaseMapTextures();
    int GameFb() const;
    void BeginWorld(const PostFxParams* params);
    void EndOpaqueWorld(const PostFxParams* params);
    void EndWorld(const PostFxParams* params);
    void MapGround(const PostFxFrame* frame);
    void DrawGrass(const PostFxParams* params);
    void EndOpaque();
    void EndGBuffer();
    void BeginTranslucentDepth(const PostFxFrame& frame);
    void EndTranslucentDepth();
    PostFxDrawState CurrentDrawState() const;
    bool BuildFrame(int stage, const PostFxParams* params, PostFxFrame& frame) const;
    bool BuildFrame(int stage, const PostFxParams* params, const PostFxDrawState& state, PostFxFrame& frame) const;
    void BeginJitter(const PostFxParams* params);
    void ChoosePointShadows(const PostFxParams& params, const float eye[3]);
    PostFxJitter ViewportJitter() const;
    void JitterClip(int width, int height, float out[2]) const;
    void RememberSplit(const PostFxParams* params, const PostFxFrame* frame);

    Interpreter& mGfx;
    PostFxBackend* mBackend = nullptr;
    PostFxCaps mCaps;
    PostFxCapture mCapture;
    PostFxWaterCapture mWater;
    bool mWaterRun = false;         // The triangles drawn since the last other one are water, held back from drawing
    PostFxDrawState mWaterRunState; // ...and the fog and viewport the run was drawn with
    PostFxFallCapture mFalls;
    PostFxFlameCapture mFlames;
    PostFxBlastTracker mBlasts;
    PostFxPointShadowPicker mPointShadows;
    PostFxDrawState mFlameState;                // ...and the flames held back
    PostFxDrawState mFallState;                 // The fog and viewport the falls held back were drawn with
    bool mActorWater = false;                   // Between an actor's water markers
    const PostFxParams* mWorldParams = nullptr; // The open world's, which water runs draw with
    PostFxPlantSway mSway;
    PostFxMotion mMotion;
    PostFxShadePick mPick;
    PostFxFlowerImages mFlowers;
    MaterialMapCache mMaterialMaps;
    int mGBufferFb = -1;                 // Framebuffer the opaque world writes its G-buffer into, or -1
    bool mGBufferWrite = false;          // The G-buffer takes the current draw's output
    int mTranslucentDepthFb = -1;        // Framebuffer the translucent world writes its surfaces' depth into, or -1
    bool mTranslucentDepthWrite = false; // ...which takes the current draw's
    bool mGroundMapped = false;          // The last world's end mapped its ground for grass
    // GL textures of the maps, by their pixels. They are kept apart from the game's texture cache, which would hand
    // a map's texture on to a game texture with its mip levels still attached.
    struct MapTextureEntry {
        uint32_t id;
        uint32_t lastUsedWorld;
    };
    std::unordered_map<const uint8_t*, MapTextureEntry> mMapTextures;
    std::vector<const Fast::Texture*> mPendingGrowthMaps; // The world's ground drew them before they were uploaded
    struct BoundMap {
        uint32_t id = 0;
        uint8_t cms = 0, cmt = 0;
    };
    BoundMap mBoundMaps[4]; // Normal map texture units of texture 0 and 1, then their material maps'
    uint32_t mWorldCount = 0;
    uint32_t mFramesSinceWorld = 0;
    bool mFloatGameFb = false;
    uint32_t mMapUploadsThisWorld = 0;
    bool mJitterOn = false;  // The world being drawn is jittered
    bool mGameFog = true;    // The world being drawn has the game's fog
    float mJitter[2] = {};   // Its offset in framebuffer pixels, kept for the stages that follow its end
    bool mOffPass = false;   // Drawing the frame as if post-fx weren't there, for the split view
    bool mOffOnly = false;   // Between the game's off-only markers
    bool mOffKept = false;   // The off pass's image is kept for this frame
    bool mSplitView = false; // The last world asked for the split view
    int mSplitX = 0;         // Where, in framebuffer pixels
    // The scene's fog position as the world began, which draws keep until an actor sets its own
    int16_t mSceneFogMul = 0;
    int16_t mSceneFogOffset = 0;
    // The material map variant of a shader program last drawn with
    struct {
        const ColorCombiner* comb = nullptr;
        uint64_t opts = 0;
        ShaderProgram* prg = nullptr;
    } mPrevMaterialProgram;
};

} // namespace Fast
