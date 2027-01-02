#include "fast/postfx_interpreter.h"

#include "fast/interpreter.h"
#include "fast/postfx_backend.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

namespace Fast {

namespace {

enum class CasterKind { None, Solid, Cutout };

// Depth-writing, unblended geometry casts shadows. Alpha-tested (cutout) geometry needs its texture to do so.
CasterKind ClassifyCaster(uint32_t geometryMode, uint32_t otherModeL) {
    bool depthWrite = (geometryMode & G_ZBUFFER) && (otherModeL & Z_CMP) && (otherModeL & Z_UPD);
    bool decal = (otherModeL & ZMODE_DEC) == ZMODE_DEC;
    bool blended = ((otherModeL & (3 << 20)) == (G_BL_CLR_MEM << 20) && (otherModeL & (3 << 16)) == (G_BL_1MA << 16)) ||
                   ((otherModeL & (3 << 22)) == (G_BL_CLR_MEM << 22) && (otherModeL & (3 << 18)) == (G_BL_1MA << 18));
    bool cutout =
        (otherModeL & CVG_X_ALPHA) == CVG_X_ALPHA || (otherModeL & (3U << G_MDSFT_ALPHACOMPARE)) == G_AC_THRESHOLD;
    if (!depthWrite || decal || blended) {
        return CasterKind::None;
    }
    return cutout ? CasterKind::Cutout : CasterKind::Solid;
}

// Only the default shader template writes the G-buffer. A shader pushed with gSPPushShader (Flat Shading) leaves
// it as cleared, which reads as no material map.
bool DrawsWithDefaultShader(const ColorCombiner* comb) {
    return ShaderIdUnmask(comb->shader_id1) == -1;
}

// Ground this steep or steeper is a slope grass doesn't take to
constexpr float kMinGroundUp = 0.5f;

// A triangle's normal from its winding: the game's front faces turn counter-clockwise. Not unit length.
void FaceNormal(const LoadedVertex* v1, const LoadedVertex* v2, const LoadedVertex* v3, float n[3]) {
    float a[3], b[3];
    for (int j = 0; j < 3; j++) {
        a[j] = v2->world[j] - v1->world[j];
        b[j] = v3->world[j] - v1->world[j];
    }
    n[0] = a[1] * b[2] - a[2] * b[1];
    n[1] = a[2] * b[0] - a[0] * b[2];
    n[2] = a[0] * b[1] - a[1] * b[0];
}

// How far a triangle faces up, from its shape: the game lights some walls as if they faced up, so its vertices'
// normals only say which side is its front, where they're lit
float UpFacing(const LoadedVertex* v1, const LoadedVertex* v2, const LoadedVertex* v3) {
    float n[3];
    FaceNormal(v1, v2, v3, n);
    float lit = 0.0f;
    for (int j = 0; j < 3; j++) {
        lit += n[j] * (v1->normal[j] + v2->normal[j] + v3->normal[j]);
    }
    const float len = sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
    if (len == 0.0f) {
        return 0.0f;
    }
    return lit < 0.0f ? -n[1] / len : n[1] / len;
}

// How the game's combiner mixes and tints the ground's textures, for the forms rooms draw their ground with: one
// texture, perhaps tinted by the primitive color, or two, blended by the primitive LOD fraction or multiplied, perhaps
// with the primitive color taken off texture 1 first or by texture 0's alpha alone
PostFxGroundMaterial GroundMaterial(const RDP& rdp, uint32_t textures[2], bool overlay) {
    uint32_t rgb = (uint32_t)(rdp.combine_mode & 0xFFFF);
    uint32_t a = rgb & 0xF, b = (rgb >> 4) & 0xF, c = (rgb >> 8) & 0x1F, d = (rgb >> 13) & 7;
    const float prim[3] = { rdp.prim_color.r / 255.0f, rdp.prim_color.g / 255.0f, rdp.prim_color.b / 255.0f };
    const bool addsNothing = d == (G_CCMUX_0 & 7);
    const bool product = b == (G_CCMUX_0 & 0xF) &&
                         ((a == G_CCMUX_TEXEL0 && c == G_CCMUX_TEXEL1) || (a == G_CCMUX_TEXEL1 && c == G_CCMUX_TEXEL0));
    const bool productLessPrim = a == G_CCMUX_TEXEL1 && b == G_CCMUX_PRIMITIVE && c == G_CCMUX_TEXEL0;
    const bool productByAlpha = a == G_CCMUX_TEXEL1 && b == (G_CCMUX_0 & 0xF) && c == G_CCMUX_TEXEL0_ALPHA;
    PostFxGroundMaterial m = { { textures[0], 0 }, 0.0f, false, false, {}, { 1.0f, 1.0f, 1.0f }, overlay };
    if (a == G_CCMUX_TEXEL1 && b == G_CCMUX_TEXEL0 && c == G_CCMUX_PRIM_LOD_FRAC && d == G_CCMUX_TEXEL0) {
        m.textures[1] = textures[1];
        m.texture1Share = rdp.prim_lod_fraction / 255.0f;
    } else if (textures[1] != 0 && addsNothing && (product || productLessPrim || productByAlpha)) {
        m.textures[1] = textures[1];
        m.texture1Share = 0.5f;
        m.multiplied = true;
        m.texture0Alpha = productByAlpha;
        if (productLessPrim) {
            std::copy(prim, prim + 3, m.texture1Less);
        }
    } else if (a == G_CCMUX_TEXEL0 && c == G_CCMUX_PRIMITIVE) {
        std::copy(prim, prim + 3, m.tint);
    }
    return m;
}

// The camera's world position, which the view matrix moves to the origin while only rotating around it
void ViewMatrixEye(const float viewing[4][4], float eye[3]) {
    for (int j = 0; j < 3; j++) {
        eye[j] = -(viewing[3][0] * viewing[j][0] + viewing[3][1] * viewing[j][1] + viewing[3][2] * viewing[j][2]);
    }
}

// At the default depth, a normal map's height of 0 lies 25% of its texture's width deep, as LabPBR defines it
constexpr float kParallaxDepthScale = 0.25f;
// Map textures no world has drawn with for this many worlds (30 s at 120 fps) are freed, and every so often checked
constexpr uint32_t kMapTextureIdleWorlds = 3600;
constexpr uint32_t kMapTextureSweepWorlds = 256;
// Frames without a world, from post-fx being turned off or a long stretch out of play, before all maps are freed
constexpr uint32_t kFramesWithoutWorldBeforeRelease = 3600;
// A map's mip chain is uploaded in one go, so a room full of new maps comes in over a few frames instead of one
constexpr uint32_t kMapUploadsPerWorld = 2;

// TAA's sub-pixel offsets cycle through this many points of the Halton (2, 3) sequence, which cover a pixel evenly
constexpr uint32_t kJitterPhases = 8;

float Halton(uint32_t index, uint32_t base) {
    float result = 0.0f;
    float f = 1.0f;
    while (index > 0) {
        f /= (float)base;
        result += f * (float)(index % base);
        index /= base;
    }
    return result;
}

// The sides of the view a clip position lies beyond, as GfxSpVertex marks them for trivial rejection
uint8_t ClipRejection(float x, float y, float z, float w) {
    return (x < -w ? 1 : 0) | (x > w ? 2 : 0) | (y < -w ? 4 : 0) | (y > w ? 8 : 0) | (z > w ? 32 : 0);
}

} // namespace

void PostFxWorldNormal(const float modelview[4][4], const int8_t* n, float out[3]) {
    out[0] = out[1] = out[2] = 0.0f;
    if (n == nullptr) {
        return;
    }
    for (int j = 0; j < 3; j++) {
        out[j] = n[0] * modelview[0][j] + n[1] * modelview[1][j] + n[2] * modelview[2][j];
    }
    float len2 = out[0] * out[0] + out[1] * out[1] + out[2] * out[2];
    float scale = len2 > 1e-12f ? 1.0f / sqrtf(len2) : 0.0f;
    for (int j = 0; j < 3; j++) {
        out[j] *= scale;
    }
}

InterpreterPostFx::InterpreterPostFx(Interpreter& gfx) : mGfx(gfx) {
}

void InterpreterPostFx::ResetFrame() {
    // Its triangles were left out of the game's draws, so water nothing came after is drawn before it's forgotten
    DrawHeldWater();
    EndGBuffer();
    EndTranslucentDepth();
    if (++mFramesSinceWorld == kFramesWithoutWorldBeforeRelease) {
        ClearMaterialMaps();
    }
    mCapture.ResetFrame();
    mSway.EndWorld();
    mMotion.EndWorld();
    mPick.EndWorld();
    mWater.EndWorld();
    mFalls.EndWorld();
    mFalls.ClearRun();
    mFlames.EndWorld();
    mFlames.ClearRun();
    mWater.ClearRun();
    mWaterRun = false;
    mActorWater = false;
    mWorldParams = nullptr;
    mJitterOn = false;
    mOffOnly = false;
    mGameFog = true;
    // Something else may have drawn with their texture units since
    ForgetBoundMaps();
    mBackend = mGfx.mRapi->GetPostFx();
    mCaps = mBackend != nullptr ? mBackend->GetPostFxCaps() : PostFxCaps{};
}

void InterpreterPostFx::PrepareGameFramebuffers(int gameFb, int resolvedFb) {
    PostFxBackend* backend = mGfx.mRapi->GetPostFx();
    if (backend == nullptr) {
        mFloatGameFb = false;
        return;
    }
    PostFxCaps caps = backend->GetPostFxCaps();
    mFloatGameFb = caps.effects && caps.floatColor && backend->WantsFloatGameFramebuffer();
    backend->SetFramebufferFloat(gameFb, mFloatGameFb);
    backend->SetFramebufferFloat(resolvedFb, mFloatGameFb);
}

void InterpreterPostFx::Run(int stage, const void* data) {
    if (stage == POSTFX_STAGE_OFF_ONLY_BEGIN || stage == POSTFX_STAGE_OFF_ONLY_END) {
        mOffOnly = stage == POSTFX_STAGE_OFF_ONLY_BEGIN;
        return;
    }
    if (mOffPass) {
        return;
    }
    // Sway markers change only how vertices load, so the draws before them needn't be flushed
    if (stage == POSTFX_STAGE_SWAY_BEGIN) {
        mSway.BeginModel((const PostFxSway*)data);
        return;
    }
    if (stage == POSTFX_STAGE_SWAY_END) {
        mSway.EndModel();
        return;
    }
    if (stage == POSTFX_STAGE_ACTOR_BEGIN) {
        mMotion.BeginActor(data);
        return;
    }
    if (stage == POSTFX_STAGE_ACTOR_END) {
        mMotion.EndActor();
        return;
    }
    if (stage == POSTFX_STAGE_ACTOR_WATER_BEGIN || stage == POSTFX_STAGE_ACTOR_WATER_END) {
        DrawHeldWater();
        mActorWater = stage == POSTFX_STAGE_ACTOR_WATER_BEGIN;
        return;
    }
    if (stage == POSTFX_STAGE_BLAST) {
        DrawBlast(*(const PostFxBlast*)data);
        return;
    }
    mActorWater = false;
    const PostFxParams* params = (const PostFxParams*)data;
    if (!mCaps.effects || params == nullptr) {
        return;
    }
    mGfx.Flush();
    DrawHeldWater();
    switch (stage) {
        case POSTFX_STAGE_WORLD_BEGIN:
            BeginWorld(params);
            break;
        case POSTFX_STAGE_OPAQUE_END:
            EndOpaqueWorld(params);
            // Water drawn with the opaque world shows what lies behind it, all drawn by now
            DrawWaterRun();
            break;
        case POSTFX_STAGE_WORLD_END:
            EndWorld(params);
            break;
    }
}

int InterpreterPostFx::GameFb() const {
    return mGfx.mRendersToFb ? mGfx.mGameFb : 0;
}

// Grass is drawn as part of the opaque world, into its G-buffer, so it is drawn before the opaque world ends: its frame
// is the opaque world's, and the post-fx stage's frame follows from what the world's end leaves
void InterpreterPostFx::EndOpaqueWorld(const PostFxParams* params) {
    DrawGrass(params);
    EndOpaque();
    PostFxFrame frame{};
    if (BuildFrame(POSTFX_STAGE_OPAQUE_END, params, frame)) {
        mBackend->ApplyPostFx(GameFb(), frame);
        BeginTranslucentDepth(frame);
    }
    // Under water the lit opaque world was seen through the water just now; what the translucent world draws over it
    // takes the game's fog in its place, each draw by its own distance
    mGameFog = params->settings.gameFog != 0;
}

// Translucent surfaces that hide most of what is behind them may not write depth, so while the translucent world
// draws they write theirs into a target of the post-fx's own, which the fog and depth of field measure to
void InterpreterPostFx::BeginTranslucentDepth(const PostFxFrame& frame) {
    if (mGfx.mRendersToFb && !mGfx.mFbActive && mBackend->BeginPostFxTranslucentDepth(mGfx.mGameFb, frame)) {
        mTranslucentDepthFb = mGfx.mGameFb;
        mTranslucentDepthWrite = true;
    }
}

void InterpreterPostFx::EndTranslucentDepth() {
    if (mTranslucentDepthFb >= 0) {
        mBackend->EndPostFxTranslucentDepth(mTranslucentDepthFb);
        mTranslucentDepthFb = -1;
    }
}

void InterpreterPostFx::EndWorld(const PostFxParams* params) {
    EndTranslucentDepth();
    mPick.EndWorld();
    mCapture.EndWorld();
    mSway.EndWorld();
    mWater.EndWorld();
    mFalls.EndWorld();
    mFlames.EndWorld();
    mWorldParams = nullptr;
    mJitterOn = false;
    mGameFog = true;
    PostFxFrame frame{};
    bool built = BuildFrame(POSTFX_STAGE_WORLD_END, params, frame);
    if (built) {
        mBackend->ApplyPostFx(GameFb(), frame);
    }
    MapGround(built ? &frame : nullptr);
    RememberSplit(params, built ? &frame : nullptr);
}

// Where the next frame's view splits, from this world's viewport
void InterpreterPostFx::RememberSplit(const PostFxParams* params, const PostFxFrame* frame) {
    mSplitView = frame != nullptr && params->settings.splitView;
    if (mSplitView) {
        float share = std::clamp(params->settings.splitPosition, 0.0f, 1.0f);
        mSplitX = frame->viewport[0] + (int)lroundf(frame->viewport[2] * share);
    }
}

bool InterpreterPostFx::SplitsView() const {
    return mSplitView && mCaps.effects && mGfx.mRendersToFb;
}

void InterpreterPostFx::BeginPass(bool off) {
    mOffPass = off;
    if (!off) {
        mSplitView = false;
    }
}

void InterpreterPostFx::EndPass() {
    if (mBackend == nullptr || !mGfx.mRendersToFb) {
        mOffPass = mOffKept = false;
        return;
    }
    if (mOffPass) {
        mOffKept = mBackend->KeepSplitOff(mGfx.mGameFb);
        mOffPass = false;
        return;
    }
    if (mOffKept && mSplitView) {
        mBackend->DrawSplitOff(mGfx.mGameFb, mSplitX);
    }
    mOffKept = false;
}

// The ground this world drew, mapped for the next world's grass, which only grows from the world just before it
void InterpreterPostFx::MapGround(const PostFxFrame* frame) {
    UploadPendingGrowthMaps();
    mGroundMapped = frame != nullptr && PostFxWantsPlants(*frame->params);
    if (mGroundMapped) {
        mBackend->PreparePostFxGrass(*frame);
    }
}

void InterpreterPostFx::DrawGrass(const PostFxParams* params) {
    if (PostFxWantsFlowers(params->settings)) {
        mFlowers.Update(*params);
    }
    PostFxFrame frame{};
    if (mGroundMapped && PostFxWantsPlants(*params) && BuildFrame(POSTFX_STAGE_OPAQUE_END, params, frame)) {
        mBackend->DrawPostFxGrass(GameFb(), frame);
    }
    mGroundMapped = false;
}

// The game's own fog, which the water's own color stands in for over the opaque world under water
static bool GameFogShows(const PostFxParams& params) {
    return params.settings.gameFog && !PostFxWantsUnderwater(params);
}

// Among the lights every frame of this world has, in the order BuildFrame gives them
void InterpreterPostFx::ChoosePointShadows(const PostFxParams& params, const float eye[3]) {
    PostFxPointLight lights[POSTFX_MAX_POINT_LIGHTS];
    int count = std::clamp(params.numPointLights, 0, POSTFX_MAX_POINT_LIGHTS);
    std::copy(params.pointLights, params.pointLights + count, lights);
    mBlasts.AddLights(lights, count);
    mFlames.AddLights(lights, count);
    mPointShadows.BeginWorld(lights, count, eye, params.playerPos, mFlames.Step());
}

void InterpreterPostFx::BeginWorld(const PostFxParams* params) {
    EndGBuffer();
    EndTranslucentDepth();
    float eye[3] = {};
    if (params->viewingMtx != nullptr) {
        float viewing[4][4];
        mGfx.LoadMatrix((const int32_t*)params->viewingMtx, viewing);
        ViewMatrixEye(viewing, eye);
    }
    mCapture.BeginWorld(*params, mCaps, eye);
    mPick.BeginWorld();
    mSway.BeginWorld(*params, mBackend->PostFxCurrentWind());
    mWater.BeginWorld(*params, eye, mCaps.effects && mBackend->CanDrawPostFxWater());
    mFalls.BeginWorld(*params, eye, mCaps.effects && PostFxWantsFalls(*params) && mBackend->CanDrawPostFxFalls());
    mFlames.BeginWorld(*params, eye, mCaps.effects && PostFxWantsFlames(*params) && mBackend->CanDrawPostFxFlames());
    mBlasts.BeginWorld(mFlames.Step());
    ChoosePointShadows(*params, eye);
    mWorldParams = params;
    mGameFog = GameFogShows(*params);
    mSceneFogMul = mGfx.mRsp->fog_mul;
    mSceneFogOffset = mGfx.mRsp->fog_offset;
    mWorldCount++;
    BeginJitter(params);
    mFramesSinceWorld = 0;
    mMapUploadsThisWorld = 0;
    if (!mCapture.MaterialMapsOn() && !mCapture.CapturingGround()) {
        ClearMaterialMaps();
    } else if (mWorldCount % kMapTextureSweepWorlds == 0) {
        ReleaseIdleMapTextures();
    }

    // TAA follows actors back by how far they moved, which their opaque surfaces draw into the G-buffer
    float parallaxDepth = mCapture.ParallaxOn() ? params->settings.parallaxDepth * kParallaxDepthScale : 0.0f;
    if ((mCapture.WantsGBuffer() || mJitterOn) && mGfx.mRendersToFb && !mGfx.mFbActive &&
        mBackend->BeginPostFxGBuffer(mGfx.mGameFb, parallaxDepth, mCapture.WantsMaterialMapTargets(), mJitterOn)) {
        mGBufferFb = mGfx.mGameFb;
        mGBufferWrite = true;
    }
    mMotion.BeginWorld(mJitterOn && mGBufferFb >= 0);
}

// A new sub-pixel offset each world, centered on the pixel. Worlds drawn offscreen aren't shown through TAA.
void InterpreterPostFx::BeginJitter(const PostFxParams* params) {
    mJitterOn = PostFxWantsJitter(*params) && !mGfx.mFbActive;
    uint32_t phase = mWorldCount % kJitterPhases + 1;
    mJitter[0] = mJitterOn ? Halton(phase, 2) - 0.5f : 0.0f;
    mJitter[1] = mJitterOn ? Halton(phase, 3) - 0.5f : 0.0f;
}

// The jitter in clip units per unit of w, for a viewport this many framebuffer pixels wide and high
void InterpreterPostFx::JitterClip(int width, int height, float out[2]) const {
    out[0] = width > 0 ? mJitter[0] * 2.0f / (float)width : 0.0f;
    out[1] = height > 0 ? mJitter[1] * 2.0f / (float)height : 0.0f;
}

// The world's jitter at the current viewport; none while drawing offscreen
PostFxJitter InterpreterPostFx::ViewportJitter() const {
    if (mGfx.mFbActive) {
        return {};
    }
    const RDP* rdp = mGfx.mRdp;
    float clip[2];
    JitterClip((int)rdp->viewport.width, (int)rdp->viewport.height, clip);
    return { true, clip[0], clip[1] };
}

void InterpreterPostFx::EndOpaque() {
    EndGBuffer();
    mCapture.EndOpaque();
    mMotion.EndWorld();
}

void InterpreterPostFx::EndGBuffer() {
    if (mGBufferFb >= 0) {
        mBackend->EndPostFxGBuffer(mGBufferFb);
        mGBufferFb = -1;
    }
}

PostFxDrawState InterpreterPostFx::CurrentDrawState() const {
    const RSP* rsp = mGfx.mRsp;
    const RDP* rdp = mGfx.mRdp;
    PostFxDrawState state;
    state.fogMul = rsp->fog_mul;
    state.fogOffset = rsp->fog_offset;
    state.fogColor[0] = rdp->fog_color.r / 255.0f;
    state.fogColor[1] = rdp->fog_color.g / 255.0f;
    state.fogColor[2] = rdp->fog_color.b / 255.0f;
    // The RDP viewport, since rectangles drawn just before a marker leave a full-screen GL viewport behind
    state.viewport[0] = rdp->viewport.x;
    state.viewport[1] = rdp->viewport.y;
    state.viewport[2] = rdp->viewport.width;
    state.viewport[3] = rdp->viewport.height;
    return state;
}

// Gathers what a post-fx stage reads: the camera, the fog the world was drawn with and the captured casters
bool InterpreterPostFx::BuildFrame(int stage, const PostFxParams* params, PostFxFrame& frame) const {
    return BuildFrame(stage, params, CurrentDrawState(), frame);
}

bool InterpreterPostFx::BuildFrame(int stage, const PostFxParams* params, const PostFxDrawState& state,
                                   PostFxFrame& frame) const {
    if (mGfx.mFbActive || params->projectionMtx == nullptr || params->viewingMtx == nullptr) {
        return false;
    }
    frame.stage = stage;
    frame.params = params;
    frame.world = mWorldCount;

    float projection[4][4], viewing[4][4], viewProj[4][4];
    mGfx.LoadMatrix((const int32_t*)params->projectionMtx, projection);
    mGfx.LoadMatrix((const int32_t*)params->viewingMtx, viewing);
    Interpreter::MatrixMul(viewProj, viewing, projection);

    // Fold in the same clip-space adjustments GfxSpTri1 makes, so depth unprojects to the drawn geometry
    GfxClipParameters clipParameters = mGfx.mRapi->GetClipParameters();
    float xScale = mGfx.AdjXForAspectRatio(1.0f);
    float yScale = clipParameters.invertY ? -1.0f : 1.0f;
    for (int i = 0; i < 4; i++) {
        viewProj[i][0] *= xScale;
        viewProj[i][1] *= yScale;
        if (clipParameters.z_is_from_0_to_1) {
            viewProj[i][2] = (viewProj[i][2] + viewProj[i][3]) * 0.5f;
        }
    }
    std::copy(state.viewport, state.viewport + 4, frame.viewport);
    // The world's jitter, which its geometry was drawn with, folded in the same way
    JitterClip(frame.viewport[2], frame.viewport[3], frame.jitter);
    PostFxShiftClip(viewProj, frame.jitter[0], frame.jitter[1]);
    if (!PostFxSetView(frame, viewProj)) {
        return false;
    }

    // Without the game's fog nothing the post-fx draw or relight is fogged either
    bool gameFog = GameFogShows(*params);
    frame.fogMul = gameFog ? state.fogMul : 0.0f;
    frame.fogOffset = gameFog ? state.fogOffset : 0.0f;
    std::copy(state.fogColor, state.fogColor + 3, frame.fogColor);
    frame.sceneFogMul = mSceneFogMul;
    frame.sceneFogOffset = mSceneFogOffset;
    mCapture.FillFrame(frame);
    frame.fallImpacts = mFalls.Impacts().data();
    frame.fallImpactCount = mFalls.Impacts().size();
    frame.flames = mFlames.Seen();
    frame.flowers = mFlowers.Atlas();
    PostFxInterpolatePointLights(frame, *params, mGfx.mInterpolationT);
    mBlasts.AddLights(frame.pointLights, frame.numPointLights);
    mFlames.AddLights(frame.pointLights, frame.numPointLights);
    mPointShadows.Mark(frame.pointLights, frame.numPointLights);
    PostFxInterpolateBeams(frame, *params, mGfx.mInterpolationT);
    return true;
}

// The LOD fraction the combiner reads, as GfxSpTri1 gives a triangle it (G_CCMUX_LOD_FRACTION): by its first
// corner's w with texture LOD on, else full
static float WaterLodFraction(uint32_t otherModeL, float w) {
    if (!(otherModeL & G_TL_LOD)) {
        return 1.0f;
    }
    return std::clamp((w - 3000.0f) / 3000.0f, 0.0f, 1.0f);
}

PostFxTriangle InterpreterPostFx::ClassifyTriangle(const LoadedVertex* v1, const LoadedVertex* v2,
                                                   const LoadedVertex* v3) {
    CasterKind caster = ClassifyCaster(mGfx.mRsp->geometry_mode, mGfx.mRdp->other_mode_l);
    PostFxTriangle tri;
    tri.flame = TakeFlame(v1, v2, v3);
    if (tri.flame) {
        return tri;
    }
    DrawFlames();
    tri.fall = InsideFountain(v1, v2, v3) || TakeFall(v1, v2, v3);
    if (tri.fall) {
        BreakWaterRun();
        return tri;
    }
    // Falls are held back until the room has drawn, so its water, which hides what lies behind it, is drawn first
    if (!(v1->ground && v2->ground && v3->ground)) {
        DrawFalls();
    }
    tri.water = IsWaterSurface(v1, v2, v3, tri.waveScale);
    tri.lodFrac = tri.water ? WaterLodFraction(mGfx.mRdp->other_mode_l, v1->w) : 0.0f;
    TrackWaterRun(tri.water);
    // Water drawn opaque neither casts shadows nor lies in the G-buffer: the surface drawn in its place has its own
    tri.opaqueSurface = caster != CasterKind::None && !tri.water;
    if (mCapture.CapturingCasters() && !tri.water) {
        if (caster == CasterKind::Solid) {
            mCapture.AddCaster(v1->world, v2->world, v3->world, v1->billboard);
        }
        tri.captureCutout = caster == CasterKind::Cutout;
    }
    tri.captureGround = !tri.water && mCapture.CapturingGround() && IsPlantSurface(v1, v2, v3, tri);
    return tri;
}

void InterpreterPostFx::PickTriangle(const LoadedVertex* v1, const LoadedVertex* v2, const LoadedVertex* v3) {
    mPick.Test(*v1, *v2, *v3, (mGfx.mRsp->geometry_mode & F3DEX2_G_CULL_BACK) != 0);
}

// The game's water: translucent room triangles lying flat on a water box's surface, or any an actor marks as its
// water lying so. Room triangles that aren't translucent, or drawn with the opaque world, are the ground.
bool InterpreterPostFx::IsWaterSurface(const LoadedVertex* v1, const LoadedVertex* v2, const LoadedVertex* v3,
                                       float& waveScale) {
    if (!mWater.On()) {
        return false;
    }
    if (!mActorWater && !IsRoomWater(v1, v2, v3)) {
        return false;
    }
    // Rapids show the game's own white water unless they are drawn with the falls
    if (!mFalls.On() && DrawsFallTexture()) {
        return false;
    }
    const void* texture = mGfx.mRdp->loaded_texture[0].addr;
    return mWater.Matches(v1->world, v2->world, v3->world, texture, waveScale);
}

bool InterpreterPostFx::IsRoomWater(const LoadedVertex* v1, const LoadedVertex* v2, const LoadedVertex* v3) const {
    uint32_t mode = mGfx.mRdp->other_mode_l;
    bool translucent = (mGfx.mRsp->geometry_mode & G_ZBUFFER) && (mode & Z_CMP) && !(mode & Z_UPD);
    bool room = v1->ground && v2->ground && v3->ground;
    return translucent && room && !mCapture.InOpaqueWorld();
}

// A run of water triangles is held back until something else draws, then drawn as one surface in their place. What
// the game drew before it is drawn first.
void InterpreterPostFx::TrackWaterRun(bool water) {
    if (water && !mWaterRun) {
        mGfx.Flush();
        mWaterRun = true;
        // Drawn once something else draws, which may have set fog or a viewport of its own by then
        mWaterRunState = CurrentDrawState();
    } else if (!water) {
        BreakWaterRun();
    }
}

// Ends a run of water triangles. One drawn with the opaque world waits for it to end, to show what lies behind it.
void InterpreterPostFx::BreakWaterRun() {
    if (!mWaterRun) {
        return;
    }
    mWaterRun = false;
    if (!mCapture.InOpaqueWorld()) {
        DrawWaterRun();
    }
}

void InterpreterPostFx::DrawWaterRun() {
    if (!mWater.Pending()) {
        return;
    }
    mGfx.Flush();
    PostFxFrame frame{};
    if (mWorldParams != nullptr && BuildFrame(POSTFX_STAGE_WORLD_END, mWorldParams, mWaterRunState, frame)) {
        mBackend->DrawPostFxWater(GameFb(), frame, mWater.Run());
    }
    mWater.ClearRun();
}

// A corner's place on texture 0 in texels, before the texture scrolls
void InterpreterPostFx::TexelsOf(const LoadedVertex& v, float out[2]) const {
    const auto& t = mGfx.mRdp->texture_tile[mGfx.mRdp->first_tile_index];
    const int shifts[2] = { t.shifts, t.shiftt };
    out[0] = v.u / 32.0f;
    out[1] = v.v / 32.0f;
    for (int i = 0; i < 2; i++) {
        out[i] *= shifts[i] <= 10 ? 1.0f / (1 << shifts[i]) : (float)(1 << (16 - shifts[i]));
    }
}

bool InterpreterPostFx::DrawsFallTexture() const {
    const RDP& rdp = *mGfx.mRdp;
    return rdp.loaded_texture[rdp.texture_tile[rdp.first_tile_index].tmem_index].fall;
}

// Takes a triangle of the translucent world drawn with a waterfall's texture, unless the capture leaves it to the game
bool InterpreterPostFx::TakeFall(const LoadedVertex* v1, const LoadedVertex* v2, const LoadedVertex* v3) {
    if (!mFalls.On() || mCapture.InOpaqueWorld() || !DrawsFallTexture()) {
        return false;
    }
    // Fogged vertices hold their fog in place of the shade's alpha
    const bool fogged = (mGfx.mRsp->geometry_mode & G_FOG) != 0;
    const LoadedVertex* v[3] = { v1, v2, v3 };
    PostFxFallCorner tri[3];
    for (int i = 0; i < 3; i++) {
        std::copy(v[i]->world, v[i]->world + 3, tri[i].world);
        TexelsOf(*v[i], tri[i].texel);
        tri[i].shown = fogged ? 1.0f : v[i]->color.a / 255.0f;
    }
    if (!mFalls.Pending()) {
        mFallState = CurrentDrawState();
    }
    return mFalls.Add(tri, v1->ground && v2->ground && v3->ground);
}

// A room's triangle that stands in a fountain's water, which has a jet of its own
bool InterpreterPostFx::InsideFountain(const LoadedVertex* v1, const LoadedVertex* v2, const LoadedVertex* v3) const {
    const float* const world[3] = { v1->world, v2->world, v3->world };
    return mFalls.On() && v1->ground && v2->ground && v3->ground && !DrawsFallTexture() && mFalls.InsideFountain(world);
}

// Draws the waterfalls held back, over what the game has drawn so far
void InterpreterPostFx::DrawFalls() {
    if (!mFalls.Pending()) {
        return;
    }
    BreakWaterRun();
    mGfx.Flush();
    const PostFxFallRun run = mFalls.BuildRun();
    PostFxFrame frame{};
    if (mWorldParams != nullptr && BuildFrame(POSTFX_STAGE_WORLD_END, mWorldParams, mFallState, frame)) {
        mBackend->DrawPostFxFalls(GameFb(), frame, run);
    }
    mFalls.ClearRun();
}

// Takes a triangle of the card the game draws a flame on
bool InterpreterPostFx::TakeFlame(const LoadedVertex* v1, const LoadedVertex* v2, const LoadedVertex* v3) {
    const RDP& rdp = *mGfx.mRdp;
    if (!mFlames.On() || mCapture.InOpaqueWorld() ||
        !rdp.loaded_texture[rdp.texture_tile[rdp.first_tile_index].tmem_index].flame) {
        return false;
    }
    if (!mFlames.Pending()) {
        BreakWaterRun();
        DrawFalls();
        mFlameState = CurrentDrawState();
    }
    const LoadedVertex* v[3] = { v1, v2, v3 };
    PostFxFlameCorner tri[3];
    for (int i = 0; i < 3; i++) {
        std::copy(v[i]->world, v[i]->world + 3, tri[i].world);
        TexelsOf(*v[i], tri[i].texel);
    }
    const RGBA &core = rdp.prim_color, &edge = rdp.env_color;
    mFlames.Add(tri, { .core = { core.r / 255.0f, core.g / 255.0f, core.b / 255.0f },
                       .edge = { edge.r / 255.0f, edge.g / 255.0f, edge.b / 255.0f },
                       .alpha = core.a / 255.0f });
    return true;
}

// Draws the flames held back, over what the game has drawn so far
void InterpreterPostFx::DrawFlames() {
    if (!mFlames.Pending()) {
        return;
    }
    mGfx.Flush();
    PostFxFrame frame{};
    if (mWorldParams != nullptr && BuildFrame(POSTFX_STAGE_WORLD_END, mWorldParams, mFlameState, frame)) {
        mBackend->DrawPostFxFlames(GameFb(), frame, mFlames.Run());
    }
    mFlames.ClearRun();
}

void InterpreterPostFx::DrawBlast(const PostFxBlast& blast) {
    if (mWorldParams == nullptr) {
        return;
    }
    mGfx.Flush();
    DrawHeldWater();
    PostFxFrame frame{};
    if (BuildFrame(POSTFX_STAGE_WORLD_END, mWorldParams, CurrentDrawState(), frame)) {
        mBackend->DrawPostFxBlast(GameFb(), frame, mBlasts.Follow(blast));
    }
}

void InterpreterPostFx::AddWater(const PostFxTriangle& tri, const bool usedTextures[2],
                                 const PostFxGroundVertex verts[3]) {
    const RenderingState& state = mGfx.mRenderingState;
    const RDP& rdp = *mGfx.mRdp;
    PostFxWaterMaterial m{};
    for (int i = 0; i < 2; i++) {
        m.textures[i] = usedTextures[i] && state.mTextures[i] != nullptr ? state.mTextures[i]->second.texture_id : 0;
    }
    m.combineMode = rdp.combine_mode;
    m.twoCycle = (rdp.other_mode_h & (3U << G_MDSFT_CYCLETYPE)) == G_CYC_2CYCLE;
    const RGBA* colors[2] = { &rdp.prim_color, &rdp.env_color };
    float* out[2] = { m.prim, m.env };
    for (int i = 0; i < 2; i++) {
        out[i][0] = colors[i]->r / 255.0f;
        out[i][1] = colors[i]->g / 255.0f;
        out[i][2] = colors[i]->b / 255.0f;
        out[i][3] = colors[i]->a / 255.0f;
    }
    m.primLodFrac = rdp.prim_lod_fraction / 255.0f;
    m.waveScale = tri.waveScale;
    m.rapids = DrawsFallTexture();
    PostFxWaterVertex water[3];
    for (int i = 0; i < 3; i++) {
        std::copy(verts[i].world, verts[i].world + 3, water[i].world);
        std::copy(&verts[i].uv[0][0], &verts[i].uv[0][0] + 4, &water[i].uv[0][0]);
        std::copy(verts[i].shade, verts[i].shade + 4, water[i].shade);
        water[i].lodFrac = tri.lodFrac;
    }
    mWater.Add(m, water);
}

// Surfaces near enough to the camera for plants to reach: the rooms' upward-facing ground, their walls whose growth
// maps grow moss, vines, grass or ice crystals, and actors whose maps grow ice crystals. Actors move, so they are never
// ground, whose map is kept between frames.
bool InterpreterPostFx::IsPlantSurface(const LoadedVertex* v1, const LoadedVertex* v2, const LoadedVertex* v3,
                                       PostFxTriangle& tri) const {
    tri.onActor = !(v1->ground && v2->ground && v3->ground);
    if (tri.onActor) {
        tri.wall = true;
        return mCapture.ActorPlants() != 0 && LoadedTexturesGrow(mCapture.ActorPlants()) &&
               mCapture.WallInReach(v1->world, v2->world, v3->world);
    }
    tri.wall = UpFacing(v1, v2, v3) < kMinGroundUp;
    if (tri.wall) {
        return mCapture.WallInReach(v1->world, v2->world, v3->world) && LoadedTexturesGrow(kPostFxWallPlants);
    }
    return mCapture.GroundInReach(v1->world, v2->world, v3->world) ||
           (mCapture.IceGroundInReach(v1->world, v2->world, v3->world) && LoadedTexturesGrow(kPostFxIceCrystals));
}

// Whether their growth maps grow any of these placed plants (kPostFxWallMoss, ...), of those that are on
bool InterpreterPostFx::LoadedTexturesGrow(uint8_t plants) const {
    const RDP& rdp = *mGfx.mRdp;
    return ((mMaterialMaps.PlacedPlants(rdp.loaded_texture[0].growth_map) |
             mMaterialMaps.PlacedPlants(rdp.loaded_texture[1].growth_map)) &
            mCapture.PlacedPlants() & plants) != 0;
}

// How far a world-space offset moves a vertex in clip space, before the aspect ratio's adjustment
void InterpreterPostFx::ClipOffset(const float offset[3], float out[4]) const {
    const auto& p = mGfx.mRsp->P_matrix;
    for (int j = 0; j < 4; j++) {
        out[j] = offset[0] * p[0][j] + offset[1] * p[1][j] + offset[2] * p[2][j];
    }
}

void InterpreterPostFx::SwayVertex(const float model[4][4], float world[3], float& x, float& y, float& z,
                                   float& w) const {
    float offset[3], clip[4];
    mSway.ModelOffset(model, world, offset);
    ClipOffset(offset, clip);
    x += clip[0];
    y += clip[1];
    z += clip[2];
    w += clip[3];
    for (int j = 0; j < 3; j++) {
        world[j] += offset[j];
    }
}

// A room's triangle drawn with a texture the game names as a plant's
bool InterpreterPostFx::SwaysCardTriangle(LoadedVertex* const v[3]) const {
    const RDP& rdp = *mGfx.mRdp;
    return mSway.SwaysCards() && rdp.loaded_texture[rdp.texture_tile[rdp.first_tile_index].tmem_index].sway &&
           v[0]->ground && v[1]->ground && v[2]->ground;
}

// Where each corner lies down the tile's texture, as the triangle's texture coordinates are found for drawing
void InterpreterPostFx::CardTextureDown(LoadedVertex* const v[3], float down[3]) const {
    const auto& t = mGfx.mRdp->texture_tile[mGfx.mRdp->first_tile_index];
    const float rows = std::max((t.lrt - t.ult) / 4.0f + 1.0f, 1.0f);
    for (int i = 0; i < 3; i++) {
        float texelV = v[i]->v / 32.0f;
        if (t.shiftt != 0) {
            texelV = t.shiftt <= 10 ? texelV / (1 << t.shiftt) : texelV * (1 << (16 - t.shiftt));
        }
        down[i] = (texelV - t.ult / 4.0f) / rows;
    }
}

bool InterpreterPostFx::SwayCard(LoadedVertex* const v[3], LoadedVertex out[3]) const {
    if (!SwaysCardTriangle(v)) {
        return false;
    }
    float world[3][3], down[3], offsets[3][3];
    for (int i = 0; i < 3; i++) {
        memcpy(world[i], v[i]->world, sizeof(world[i]));
    }
    CardTextureDown(v, down);
    if (!mSway.CardOffsets(world, down, offsets)) {
        return false;
    }
    for (int i = 0; i < 3; i++) {
        LoadedVertex& o = out[i];
        o = *v[i];
        float clip[4];
        ClipOffset(offsets[i], clip);
        o.x += mGfx.AdjXForAspectRatio(clip[0]);
        o.y += clip[1];
        o.z += clip[2];
        o.w += clip[3];
        o.clip_rej = ClipRejection(o.x, o.y, o.z, o.w);
        for (int j = 0; j < 3; j++) {
            o.world[j] += offsets[i][j];
        }
    }
    return true;
}

// The combiner reads texture 0, texture 1 or both. The one it reads alone is captured as texture 0.
void InterpreterPostFx::AddGround(const PostFxTriangle& tri, const bool usedTextures[2], PostFxGroundVertex verts[3]) {
    const RenderingState& state = mGfx.mRenderingState;
    uint32_t textures[2] = {};
    uint32_t growth[2] = {};
    const Fast::Texture* growthMaps[2] = {};
    const MaterialMaps* materialMaps[2] = {};
    uint8_t placedPlants[2] = {};
    uint8_t wrap[2][2] = {};
    for (int i = 0; i < 2; i++) {
        if (usedTextures[i] && state.mTextures[i] != nullptr) {
            const TextureCacheValue& texture = state.mTextures[i]->second;
            const Fast::Texture* growthMap = mGfx.mRdp->loaded_texture[i].growth_map;
            textures[i] = texture.texture_id;
            growth[i] = GrowthTexture(growthMap);
            growthMaps[i] = growth[i] != 0 ? growthMap : nullptr;
            placedPlants[i] = growth[i] != 0 ? mMaterialMaps.PlacedPlants(growthMap) : 0;
            materialMaps[i] = mGfx.mRdp->loaded_texture[i].material_maps;
            wrap[i][0] = texture.cms;
            wrap[i][1] = texture.cmt;
        }
    }
    if (textures[0] == 0) {
        std::swap(textures[0], textures[1]);
        std::swap(growth[0], growth[1]);
        std::swap(growthMaps[0], growthMaps[1]);
        std::swap(placedPlants[0], placedPlants[1]);
        std::swap(materialMaps[0], materialMaps[1]);
        std::swap(wrap[0], wrap[1]);
        for (int i = 0; i < 3; i++) {
            std::swap(verts[i].uv[0], verts[i].uv[1]);
        }
    }
    if (textures[0] == 0) {
        return;
    }
    PostFxGroundMaterial material = GroundMaterial(*mGfx.mRdp, textures, !tri.opaqueSurface);
    material.lit = (mGfx.mRsp->geometry_mode & G_LIGHTING) != 0;
    material.onActor = tri.onActor;
    const uint8_t plants = tri.onActor ? mCapture.ActorPlants() : mCapture.PlacedPlants();
    // Texture 1 counts only where the combiner mixes it in
    for (int i = 0; i < 2; i++) {
        material.growth[i] = material.textures[i] != 0 ? growth[i] : 0;
        material.growthMaps[i] = material.textures[i] != 0 ? growthMaps[i] : nullptr;
        material.placedPlants |= material.textures[i] != 0 ? placedPlants[i] & plants : 0;
        std::copy(wrap[i], wrap[i] + 2, material.wrap[i]);
    }
    if ((material.placedPlants & kPostFxIceCrystals) != 0) {
        for (int i = 0; i < 2; i++) {
            material.iceCells[i] = mMaterialMaps.IceCells(material.growthMaps[i]);
        }
        FindHeightMaps(material, materialMaps);
    }
    if (!tri.wall) {
        mCapture.AddGround(material, verts);
    } else if ((material.placedPlants & kPostFxWallPlants) != 0) {
        mCapture.AddWall(material, verts);
    }
}

// The normal maps whose heights parallax carves the surface to, once they are uploaded, so ice crystals can stand as
// deep as it looks. Each counts as it does where the surface is drawn: layers by their shares of the mix, and of two
// textures multiplied together only the first one's maps.
void InterpreterPostFx::FindHeightMaps(PostFxGroundMaterial& material, const MaterialMaps* const maps[2]) {
    if (!mCapture.NormalMapsOn() || !mCapture.ParallaxOn()) {
        return;
    }
    const float shares[2] = { 1.0f - material.texture1Share, material.texture1Share };
    bool normal[2];
    for (int i = 0; i < 2; i++) {
        normal[i] = material.textures[i] != 0 && maps[i] != nullptr && maps[i]->normal != nullptr;
    }
    if (material.multiplied && maps[0] != nullptr) {
        normal[1] = false;
    }
    const bool layered = normal[0] && normal[1];
    for (int i = 0; i < 2; i++) {
        if (normal[i] && maps[i]->heights.range > 0.0f) {
            material.heightMaps[i] = MapTexture(*maps[i], false, false);
            material.heightDepths[i] =
                maps[i]->heights.range * (layered ? shares[i] / std::max(shares[0], shares[1]) : 1.0f);
        }
    }
}

// A growth map's GL texture. One not uploaded yet waits for the world's end, since uploading flushes the draws, which
// would take the triangle being captured with them.
uint32_t InterpreterPostFx::GrowthTexture(const Fast::Texture* map) {
    if (map == nullptr) {
        return 0;
    }
    auto it = mMapTextures.find(map->ImageData);
    if (it == mMapTextures.end()) {
        if (std::find(mPendingGrowthMaps.begin(), mPendingGrowthMaps.end(), map) == mPendingGrowthMaps.end()) {
            mPendingGrowthMaps.push_back(map);
        }
        return 0;
    }
    it->second.lastUsedWorld = mWorldCount;
    return it->second.id;
}

// Uploaded whole, without mip levels: grass reads single texels of them, at the ground's own scale
void InterpreterPostFx::UploadPendingGrowthMaps() {
    for (const Fast::Texture* map : mPendingGrowthMaps) {
        if (mMapUploadsThisWorld == kMapUploadsPerWorld) {
            break;
        }
        mGfx.Flush();
        uint32_t id = mGfx.mRapi->NewTexture();
        mGfx.mRapi->SelectTexture(SHADER_NORMAL_TEXTURE(0), id);
        const TextureMipLevel level = { map->ImageData, map->Width, map->Height };
        mBackend->UploadGrowthMap(level);
        mBoundMaps[0] = {};
        mMapUploadsThisWorld++;
        mMapTextures.emplace(map->ImageData, MapTextureEntry{ id, mWorldCount });
    }
    mPendingGrowthMaps.clear();
}

const MaterialMaps* InterpreterPostFx::FindMaterialMaps(std::string_view texPath) {
    return mCapture.MaterialMapsOn() ? mMaterialMaps.Find(texPath) : nullptr;
}

// Only the ground grass grows from reads them
const Fast::Texture* InterpreterPostFx::FindGrowthMap(std::string_view texPath) {
    return mCapture.CapturingGround() ? mMaterialMaps.FindGrowthMap(texPath) : nullptr;
}

// Loaded textures point into the cache, and the maps' GL textures are keyed by its pixels
void InterpreterPostFx::ClearMaterialMaps() {
    ReleaseMapTextures();
    mMaterialMaps.Clear();
    mPendingGrowthMaps.clear();
    for (int i = 0; i < 2; i++) {
        mGfx.mRdp->loaded_texture[i].material_maps = nullptr;
        mGfx.mRdp->loaded_texture[i].growth_map = nullptr;
    }
}

// Opaque world surfaces fill the post-fx G-buffer while one is attached. Lit ones write their models' normals, and
// those with LabPBR maps write them.
// A triangle that isn't drawn (captured for the post-fx only) keeps the program its neighbours draw with, but neither
// uploads maps nor counts as maps seen
MaterialDraw InterpreterPostFx::SelectMaterialDraw(const ColorCombiner* comb, const PostFxTriangle& tri, bool drawn,
                                                   bool depthTested) {
    MaterialDraw draw;
    draw.translucentDepth =
        !drawn ? mTranslucentDepthWrite
               : mTranslucentDepthFb >= 0 && tri.worldSurface && DrawsWithDefaultShader(comb) && depthTested;
    if (!tri.opaqueSurface || !mCapture.InOpaqueWorld()) {
        return draw;
    }
    draw.gbufferWrite = mGBufferFb >= 0 && DrawsWithDefaultShader(comb);
    if (draw.gbufferWrite && mCapture.SurfaceNormalsOn() && (mGfx.mRsp->geometry_mode & G_LIGHTING)) {
        draw.surfaceNormal = true;
        draw.shaderOpts |= SHADER_OPT(SURFACE_NORMAL);
    }
    if (draw.gbufferWrite && mMotion.InActor()) {
        draw.motion = true;
        draw.shaderOpts |= SHADER_OPT(MOTION);
    }
    if (mCapture.MaterialMapsOn()) {
        SelectMaterialMaps(comb, draw, drawn);
    }
    return draw;
}

// Each texture the combiner samples draws its maps. When both have maps, they layer by the combiner's mix of the two;
// without a mix the shader can read, texture 0's are drawn alone.
void InterpreterPostFx::SelectMaterialMaps(const ColorCombiner* comb, MaterialDraw& draw, bool drawn) {
    const MaterialMaps* maps[2] = { DrawnMaps(comb, 0), DrawnMaps(comb, 1) };
    if (maps[0] != nullptr && maps[1] != nullptr && gfx_cc_texture_blend(comb->shader_id0).cycle < 0) {
        maps[1] = nullptr;
    }
    if (maps[0] == nullptr && maps[1] == nullptr) {
        return;
    }
    // Seeing maps is what attaches the G-buffer, from the next frame on
    if (drawn) {
        bool specular = false;
        for (const MaterialMaps* m : maps) {
            specular |= m != nullptr && mCapture.SpecularMapsOn() && m->specular != nullptr;
        }
        mCapture.NoteMaterialMapDrawn(specular && draw.gbufferWrite);
    }
    if (!draw.gbufferWrite) {
        return;
    }
    for (int i = 0; i < 2; i++) {
        if (maps[i] != nullptr) {
            SelectMaterialLayer(*maps[i], i, draw, drawn);
        }
    }
}

// A texture's maps of the kinds turned on, or null without any. Only textures the combiner samples count, since a
// texture slot keeps whatever an earlier draw loaded into it.
const MaterialMaps* InterpreterPostFx::DrawnMaps(const ColorCombiner* comb, int tex) const {
    const MaterialMaps* maps = mGfx.mRdp->loaded_texture[tex].material_maps;
    if (maps == nullptr || !comb->usedTextures[tex]) {
        return nullptr;
    }
    bool normal = mCapture.NormalMapsOn() && maps->normal != nullptr;
    bool specular = mCapture.SpecularMapsOn() && maps->specular != nullptr;
    return normal || specular ? maps : nullptr;
}

void InterpreterPostFx::SelectMaterialLayer(const MaterialMaps& maps, int tex, MaterialDraw& draw, bool drawn) {
    MaterialLayer& layer = draw.layers[tex];
    layer.normalMap = mCapture.NormalMapsOn() && maps.normal != nullptr ? MapTexture(maps, false, drawn) : 0;
    layer.specularMap = mCapture.SpecularMapsOn() && maps.specular != nullptr ? MapTexture(maps, true, drawn) : 0;
    layer.heights = maps.heights;
    if (layer.normalMap != 0) {
        draw.shaderOpts |= SHADER_OPT(MATERIAL_NORMAL0) << tex;
        if (maps.heights.range > 0.0f && mCapture.ParallaxOn()) {
            draw.shaderOpts |= SHADER_OPT(MATERIAL_PARALLAX);
        }
    }
    if (layer.specularMap != 0) {
        draw.shaderOpts |= SHADER_OPT(MATERIAL_SPECULAR0) << tex;
    }
}

// The maps of texture `tex`, if the draw has them, wrapping like that texture
void InterpreterPostFx::BindMaterialMaps(const MaterialDraw& material, int tex, uint8_t cms, uint8_t cmt) {
    const MaterialLayer& layer = material.layers[tex];
    if (layer.normalMap != 0) {
        // The map changes only with its texture, whose binding flushes the draws before it
        BindMaterialMap(SHADER_NORMAL_TEXTURE(tex), layer.normalMap, cms, cmt);
        mBackend->SetNormalMapHeights(tex, layer.heights);
    }
    if (layer.specularMap != 0) {
        BindMaterialMap(SHADER_SPECULAR_TEXTURE(tex), layer.specularMap, cms, cmt);
    }
}

// Maps are always filtered smoothly: their detail is finer than the color texture's, which three-point filtering
// would turn into blocks
void InterpreterPostFx::BindMaterialMap(int slot, uint32_t texture, uint8_t cms, uint8_t cmt) {
    BoundMap& bound = mBoundMaps[slot - SHADER_NORMAL_TEXTURE(0)];
    if (bound.id != texture || bound.cms != cms || bound.cmt != cmt) {
        mGfx.Flush();
        mGfx.mRapi->SelectTexture(slot, texture);
        mBackend->SetMaterialMapWrap(slot, cms, cmt);
        bound = { texture, cms, cmt };
    }
}

void InterpreterPostFx::ForgetBoundMaps() {
    for (BoundMap& bound : mBoundMaps) {
        bound = {};
    }
}

// A map's GL texture, uploaded from the mip chain built for it in the background. 0 until that chain is ready, or
// while it isn't uploaded and mayUpload is false.
uint32_t InterpreterPostFx::MapTexture(const MaterialMaps& maps, bool specular, bool mayUpload) {
    const uint8_t* image = (specular ? maps.specular : maps.normal)->ImageData;
    auto it = mMapTextures.find(image);
    if (it == mMapTextures.end()) {
        if (!mayUpload || mMapUploadsThisWorld == kMapUploadsPerWorld) {
            return 0;
        }
        std::optional<MipChain> mips = mMaterialMaps.TakeMips(maps, specular);
        if (!mips.has_value()) {
            return 0;
        }
        mGfx.Flush();
        int slot = specular ? SHADER_SPECULAR_TEXTURE(0) : SHADER_NORMAL_TEXTURE(0);
        uint32_t id = mGfx.mRapi->NewTexture();
        mGfx.mRapi->SelectTexture(slot, id);
        mBackend->UploadMaterialMap(mips->levels.data(), mips->levels.size());
        mBoundMaps[slot - SHADER_NORMAL_TEXTURE(0)] = {};
        mMapUploadsThisWorld++;
        it = mMapTextures.emplace(image, MapTextureEntry{ id, 0 }).first;
    }
    it->second.lastUsedWorld = mWorldCount;
    return it->second.id;
}

void InterpreterPostFx::ReleaseIdleMapTextures() {
    for (auto it = mMapTextures.begin(); it != mMapTextures.end();) {
        if (mWorldCount - it->second.lastUsedWorld > kMapTextureIdleWorlds) {
            mGfx.mRapi->DeleteTexture(it->second.id);
            it = mMapTextures.erase(it);
        } else {
            ++it;
        }
    }
    ForgetBoundMaps();
}

void InterpreterPostFx::ReleaseMapTextures() {
    for (const auto& [image, entry] : mMapTextures) {
        mGfx.mRapi->DeleteTexture(entry.id);
    }
    mMapTextures.clear();
    ForgetBoundMaps();
}

// The variant of a combiner's shader that also draws material maps. Runs of triangles share one.
ShaderProgram* InterpreterPostFx::MaterialShaderProgram(const ColorCombiner* comb, uint32_t tm,
                                                        const MaterialDraw& material) {
    uint64_t opts = material.shaderOpts | tm * SHADER_OPT(TEXEL0_CLAMP_S);
    if (mPrevMaterialProgram.comb != comb || mPrevMaterialProgram.opts != opts) {
        mPrevMaterialProgram = { comb, opts,
                                 mGfx.LookupOrCreateShaderProgram(comb->shader_id0, comb->shader_id1 | opts) };
    }
    return mPrevMaterialProgram.prg;
}

// Opaque world surfaces fill the G-buffer, and translucent ones the translucent depth; everything else leaves them
// as they are
void InterpreterPostFx::SetTargetWrites(const MaterialDraw& material) {
    if (mGBufferFb >= 0 && material.gbufferWrite != mGBufferWrite) {
        mGfx.Flush();
        mBackend->SetPostFxGBufferWrite(material.gbufferWrite);
        mGBufferWrite = material.gbufferWrite;
    }
    if (mTranslucentDepthFb >= 0 && material.translucentDepth != mTranslucentDepthWrite) {
        mGfx.Flush();
        mBackend->SetPostFxTranslucentDepthWrite(material.translucentDepth);
        mTranslucentDepthWrite = material.translucentDepth;
    }
}

} // namespace Fast
