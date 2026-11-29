#include "fast/postfx_interpreter.h"

#include "fast/interpreter.h"
#include "fast/postfx_backend.h"

#include <cmath>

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
    EndGBuffer();
    if (++mFramesSinceWorld == kFramesWithoutWorldBeforeRelease) {
        ClearMaterialMaps();
    }
    mCapture.ResetFrame();
    // Something else may have drawn with their texture units since
    mBoundMaps[0] = mBoundMaps[1] = {};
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

void InterpreterPostFx::Run(int stage, const PostFxParams* params) {
    if (!mCaps.effects || params == nullptr) {
        return;
    }
    mGfx.Flush();
    if (stage == POSTFX_STAGE_WORLD_BEGIN) {
        BeginWorld(params);
        return;
    }
    if (stage == POSTFX_STAGE_OPAQUE_END) {
        EndOpaque();
    }
    PostFxFrame frame{};
    if (BuildFrame(stage, params, frame)) {
        mBackend->ApplyPostFx(mGfx.mRendersToFb ? mGfx.mGameFb : 0, frame);
    }
}

void InterpreterPostFx::BeginWorld(const PostFxParams* params) {
    EndGBuffer();
    float eye[3] = {};
    if (params->viewingMtx != nullptr) {
        float viewing[4][4];
        mGfx.LoadMatrix((const int32_t*)params->viewingMtx, viewing);
        ViewMatrixEye(viewing, eye);
    }
    mCapture.BeginWorld(*params, mCaps, eye);
    mWorldCount++;
    mFramesSinceWorld = 0;
    mMapUploadsThisWorld = 0;
    if (!mCapture.MaterialMapsOn()) {
        ClearMaterialMaps();
    } else if (mWorldCount % kMapTextureSweepWorlds == 0) {
        ReleaseIdleMapTextures();
    }

    float parallaxDepth = mCapture.ParallaxOn() ? params->settings.parallaxDepth * kParallaxDepthScale : 0.0f;
    if (mCapture.WantsGBuffer() && mGfx.mRendersToFb && !mGfx.mFbActive &&
        mBackend->BeginPostFxGBuffer(mGfx.mGameFb, parallaxDepth, mCapture.WantsMaterialMapTargets())) {
        mGBufferFb = mGfx.mGameFb;
        mGBufferWrite = true;
    }
}

void InterpreterPostFx::EndOpaque() {
    EndGBuffer();
    mCapture.EndOpaque();
}

void InterpreterPostFx::EndGBuffer() {
    if (mGBufferFb >= 0) {
        mBackend->EndPostFxGBuffer(mGBufferFb);
        mGBufferFb = -1;
    }
}

// Gathers what a post-fx stage reads: the camera, the fog the world was drawn with and the captured casters
bool InterpreterPostFx::BuildFrame(int stage, const PostFxParams* params, PostFxFrame& frame) const {
    if (mGfx.mFbActive || params->projectionMtx == nullptr || params->viewingMtx == nullptr) {
        return false;
    }
    frame.stage = stage;
    frame.params = params;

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
    if (!PostFxSetView(frame, viewProj)) {
        return false;
    }

    // The RDP viewport, since rectangles drawn just before the marker leave a full-screen GL viewport behind
    const RDP* rdp = mGfx.mRdp;
    frame.viewport[0] = rdp->viewport.x;
    frame.viewport[1] = rdp->viewport.y;
    frame.viewport[2] = rdp->viewport.width;
    frame.viewport[3] = rdp->viewport.height;
    frame.fogMul = mGfx.mRsp->fog_mul;
    frame.fogOffset = mGfx.mRsp->fog_offset;
    frame.fogColor[0] = rdp->fog_color.r / 255.0f;
    frame.fogColor[1] = rdp->fog_color.g / 255.0f;
    frame.fogColor[2] = rdp->fog_color.b / 255.0f;
    mCapture.FillFrame(frame);
    PostFxInterpolatePointLights(frame, *params, mGfx.mInterpolationT);
    return true;
}

PostFxTriangle InterpreterPostFx::ClassifyTriangle(const LoadedVertex* v1, const LoadedVertex* v2,
                                                   const LoadedVertex* v3) {
    CasterKind caster = ClassifyCaster(mGfx.mRsp->geometry_mode, mGfx.mRdp->other_mode_l);
    PostFxTriangle tri;
    tri.opaqueSurface = caster != CasterKind::None;
    if (mCapture.CapturingCasters()) {
        if (caster == CasterKind::Solid) {
            mCapture.AddCaster(v1->world, v2->world, v3->world, v1->billboard);
        }
        tri.captureCutout = caster == CasterKind::Cutout;
    }
    return tri;
}

const MaterialMaps* InterpreterPostFx::FindMaterialMaps(std::string_view texPath) {
    return mCapture.MaterialMapsOn() ? mMaterialMaps.Find(texPath) : nullptr;
}

// Loaded textures point into the cache, and the maps' GL textures are keyed by its pixels
void InterpreterPostFx::ClearMaterialMaps() {
    ReleaseMapTextures();
    mMaterialMaps.Clear();
    mGfx.mRdp->loaded_texture[0].material_maps = nullptr;
    mGfx.mRdp->loaded_texture[1].material_maps = nullptr;
}

// Opaque world surfaces fill the post-fx G-buffer while one is attached. Lit ones write their models' normals, and
// those with LabPBR maps write them.
MaterialDraw InterpreterPostFx::SelectMaterialDraw(const ColorCombiner* comb, bool opaqueSurface) {
    MaterialDraw draw;
    if (!opaqueSurface || !mCapture.InOpaqueWorld()) {
        return draw;
    }
    draw.gbufferWrite = mGBufferFb >= 0 && DrawsWithDefaultShader(comb);
    if (draw.gbufferWrite && mCapture.SurfaceNormalsOn() && (mGfx.mRsp->geometry_mode & G_LIGHTING)) {
        draw.surfaceNormal = true;
        draw.shaderOpts |= SHADER_OPT(SURFACE_NORMAL);
    }
    if (mCapture.MaterialMapsOn()) {
        SelectMaterialMaps(comb, draw);
    }
    return draw;
}

// The maps are texture 0's, else texture 1's. Only textures the combiner samples count, since a texture slot keeps
// whatever an earlier draw loaded into it.
void InterpreterPostFx::SelectMaterialMaps(const ColorCombiner* comb, MaterialDraw& draw) {
    for (int i = 0; i < 2; i++) {
        const MaterialMaps* maps = mGfx.mRdp->loaded_texture[i].material_maps;
        if (maps == nullptr || !comb->usedTextures[i]) {
            continue;
        }
        bool normal = mCapture.NormalMapsOn() && maps->normal != nullptr;
        bool specular = mCapture.SpecularMapsOn() && maps->specular != nullptr;
        if (!normal && !specular) {
            continue;
        }
        // Seeing maps is what attaches the G-buffer, from the next frame on
        mCapture.NoteMaterialMapDrawn(specular && draw.gbufferWrite);
        if (draw.gbufferWrite) {
            draw.normalMap = normal ? MapTexture(*maps, false) : 0;
            draw.specularMap = specular ? MapTexture(*maps, true) : 0;
            draw.heightRange = maps->heightRange;
            bool parallax = maps->heightRange > 0.0f && mCapture.ParallaxOn();
            uint64_t mapOpts = (draw.normalMap != 0 ? SHADER_OPT(MATERIAL_NORMAL) : 0) |
                               (draw.specularMap != 0 ? SHADER_OPT(MATERIAL_SPECULAR) : 0) |
                               (draw.normalMap != 0 && parallax ? SHADER_OPT(MATERIAL_PARALLAX) : 0);
            if (mapOpts != 0) {
                draw.tex = i;
                draw.shaderOpts |= mapOpts | (i == 1 ? SHADER_OPT(MATERIAL_TEXEL1) : 0);
            }
        }
        return;
    }
}

// The maps of texture `tex`, if the draw has them, wrapping like that texture
void InterpreterPostFx::BindMaterialMaps(const MaterialDraw& material, int tex, uint8_t cms, uint8_t cmt) {
    if (tex != material.tex) {
        return;
    }
    if (material.normalMap != 0) {
        // The map changes only with its texture, whose binding flushes the draws before it
        BindMaterialMap(SHADER_NORMAL_TEXTURE, material.normalMap, cms, cmt);
        mBackend->SetNormalMapHeightRange(material.heightRange);
    }
    if (material.specularMap != 0) {
        BindMaterialMap(SHADER_SPECULAR_TEXTURE, material.specularMap, cms, cmt);
    }
}

// Maps are always filtered smoothly: their detail is finer than the color texture's, which three-point filtering
// would turn into blocks
void InterpreterPostFx::BindMaterialMap(int slot, uint32_t texture, uint8_t cms, uint8_t cmt) {
    BoundMap& bound = mBoundMaps[slot - SHADER_NORMAL_TEXTURE];
    if (bound.id != texture || bound.cms != cms || bound.cmt != cmt) {
        mGfx.Flush();
        mGfx.mRapi->SelectTexture(slot, texture);
        mBackend->SetMaterialMapWrap(slot, cms, cmt);
        bound = { texture, cms, cmt };
    }
}

// A map's GL texture, uploaded from the mip chain built for it in the background. 0 until that chain is ready.
uint32_t InterpreterPostFx::MapTexture(const MaterialMaps& maps, bool specular) {
    const uint8_t* image = (specular ? maps.specular : maps.normal)->ImageData;
    auto it = mMapTextures.find(image);
    if (it == mMapTextures.end()) {
        if (mMapUploadsThisWorld == kMapUploadsPerWorld) {
            return 0;
        }
        std::optional<MipChain> mips = mMaterialMaps.TakeMips(maps, specular);
        if (!mips.has_value()) {
            return 0;
        }
        mGfx.Flush();
        int slot = specular ? SHADER_SPECULAR_TEXTURE : SHADER_NORMAL_TEXTURE;
        uint32_t id = mGfx.mRapi->NewTexture();
        mGfx.mRapi->SelectTexture(slot, id);
        mBackend->UploadMaterialMap(mips->levels.data(), mips->levels.size());
        mBoundMaps[slot - SHADER_NORMAL_TEXTURE] = {};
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
    mBoundMaps[0] = mBoundMaps[1] = {};
}

void InterpreterPostFx::ReleaseMapTextures() {
    for (const auto& [image, entry] : mMapTextures) {
        mGfx.mRapi->DeleteTexture(entry.id);
    }
    mMapTextures.clear();
    mBoundMaps[0] = mBoundMaps[1] = {};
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

// Opaque world surfaces fill the G-buffer; everything else leaves it as it is
void InterpreterPostFx::SetGBufferWrite(bool enable) {
    if (mGBufferFb >= 0 && enable != mGBufferWrite) {
        mGfx.Flush();
        mBackend->SetPostFxGBufferWrite(enable);
        mGBufferWrite = enable;
    }
}

} // namespace Fast
