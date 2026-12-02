#ifdef ENABLE_OPENGL

#include "fast/backends/gfx_opengl_postfx.h"
#include "gfx_opengl_postfx_internal.h"

#include <algorithm>

namespace Fast {

namespace {

// Weight of the newest frame. About the last ten frames show in the effects, and in TAA's image.
constexpr float kSmoothBlend = 0.1f;
constexpr float kTaaBlend = 0.1f;

} // namespace

const char* PostFxOGL::SmoothLightingDefines() {
    return "#define TERMS 4\n#define LIGHTING 1\n";
}

const char* PostFxOGL::SmoothFogDefines() {
    return "#define TERMS 1\n";
}

// Keeps this frame's camera, without its jitter, for the next frame to follow pixels back through
void PostFxOGL::RememberView(const PostFxFrame& frame) {
    mPrevView = mView;
    mView.frame = mFrame;
    mView.valid = true;
    std::copy(frame.viewport, frame.viewport + 4, mView.viewport);
    for (int i = 0; i < 4; i++) {
        mView.viewProj[i][0] = frame.viewProj[i][0] - frame.jitter[0] * frame.viewProj[i][3];
        mView.viewProj[i][1] = frame.viewProj[i][1] - frame.jitter[1] * frame.viewProj[i][3];
        mView.viewProj[i][2] = frame.viewProj[i][2];
        mView.viewProj[i][3] = frame.viewProj[i][3];
    }
}

// Last frame was drawn just before this one, through the same viewport
bool PostFxOGL::PrevViewMatches(const PostFxFrame& frame) const {
    return mPrevView.valid && mPrevView.frame + 1 == mFrame &&
           std::equal(frame.viewport, frame.viewport + 4, mPrevView.viewport);
}

// The target this frame writes, or null if it could not be made. readValid: the other one holds last frame's, at
// this size, in these formats and from the same view.
PostFxOGL::Target* PostFxOGL::BeginHistory(History& h, int width, int height, std::initializer_list<GLenum> formats,
                                           const PostFxFrame& frame, bool& readValid) {
    Target& write = h.targets[mFrame & 1];
    const Target& read = h.targets[(mFrame & 1) ^ 1];
    EnsureTarget(write, width, height, formats, false);
    readValid = h.any && h.written + 1 == mFrame && read.complete && read.Color().width == width &&
                read.Color().height == height && HasFormats(read, formats) && PrevViewMatches(frame);
    if (!write.complete) {
        return nullptr;
    }
    h.written = mFrame;
    h.any = true;
    if (readValid) {
        // Keeps it from being freed as idle while it is read
        h.targets[(mFrame & 1) ^ 1].lastUsed = write.lastUsed;
    }
    return &write;
}

void PostFxOGL::SetTemporalUniforms(Program& p, const PostFxFrame& frame, bool historyValid, float blend) {
    SetViewUniforms(p, frame);
    glUniformMatrix4fv(p.Loc("uPrevViewProj"), 1, GL_FALSE, &mPrevView.viewProj[0][0]);
    glUniform4f(p.Loc("uPrevViewport"), (float)mPrevView.viewport[0], (float)mPrevView.viewport[1],
                (float)mPrevView.viewport[2], (float)mPrevView.viewport[3]);
    glUniform2f(p.Loc("uJitterPixels"), frame.jitter[0] * 0.5f * (float)frame.viewport[2],
                frame.jitter[1] * 0.5f * (float)frame.viewport[3]);
    glUniform1f(p.Loc("uHistoryValid"), historyValid ? 1.0f : 0.0f);
    glUniform1f(p.Loc("uBlend"), blend);
}

// The lighting terms the composite reads: this frame's, blended with the last frames' when the effects are smoothed.
// Terms it doesn't use are left out.
const PostFxOGL::Target& PostFxOGL::SmoothLighting(const PostFxFrame& frame, LightingTermsUsed used) {
    if (!frame.params->settings.smoothEffects || !Ready(mSmoothLightingProgram)) {
        return mLighting;
    }
    int width = mLighting.Color().width, height = mLighting.Color().height;
    bool windows = mLighting.colors[3].id != 0;
    bool historyValid = false;
    Target* dest = windows ? BeginHistory(mLightingHistory, width, height,
                                          { GL_RGBA16F, GL_RGBA16F, GL_RGBA16F, GL_RGBA16F }, frame, historyValid)
                           : BeginHistory(mLightingHistory, width, height, { GL_RGBA16F, GL_RGBA16F, GL_RGBA16F },
                                          frame, historyValid);
    if (dest == nullptr) {
        return mLighting;
    }
    const Target& read = mLightingHistory.targets[(mFrame & 1) ^ 1];
    Program& p = mSmoothLightingProgram;
    BindTexture(kUnitDepth, mOpaqueScene.depth.id);
    const int termUnits[] = { kUnitLight, kUnitBounce, kUnitPointShadow, kUnitWindowLight };
    const int historyUnits[] = { kUnitGBufferNormal, kUnitGBufferMaterial, kUnitGBufferSurfaceNormal,
                                 kUnitGBufferRelief };
    for (int i = 0; i < 4; i++) {
        BindTexture(termUnits[i], mLighting.colors[i].id);
        BindTexture(historyUnits[i], historyValid ? read.colors[i].id : 0);
    }
    SetTemporalUniforms(p, frame, historyValid, kSmoothBlend);
    glUniform3i(p.Loc("uTermUsed"), used.bounce, used.pointShadows, used.windows && windows);
    DrawFullscreen(dest->fbo, width, height);
    return *dest;
}

// The fog this frame, blended with the last frames' when the effects are smoothed
GLuint PostFxOGL::SmoothFog(const PostFxFrame& frame) {
    if (!frame.params->settings.smoothEffects || !Ready(mSmoothFogProgram)) {
        return mFog.Color().id;
    }
    int width = mFog.Color().width, height = mFog.Color().height;
    bool historyValid = false;
    Target* dest = BeginHistory(mFogHistory, width, height, { GL_RGBA16F, GL_R16F }, frame, historyValid);
    if (dest == nullptr) {
        return mFog.Color().id;
    }
    const Target& read = mFogHistory.targets[(mFrame & 1) ^ 1];
    Program& p = mSmoothFogProgram;
    BindTexture(kUnitDepth, mWorldScene.depth.id);
    BindTexture(kUnitLight, mFog.Color().id);
    BindTexture(kUnitGBufferNormal, historyValid ? read.colors[0].id : 0);
    BindTexture(kUnitKept, historyValid ? read.colors[1].id : 0);
    SetTemporalUniforms(p, frame, historyValid, kSmoothBlend);
    DrawFullscreen(dest->fbo, width, height);
    return dest->Color().id;
}

// The lit opaque world, which TAA compares the world stage's image with to find what was drawn over it. The lighting's
// own image differs only by the sky pass, which draws over nothing but the sky, where TAA holds no pixel steady.
void PostFxOGL::KeepOpaqueImage(const FramebufferOGL& target) {
    if (mKeptValid) {
        mOpaqueImage = mLit.Color().id;
        return;
    }
    EnsureTarget(mOpaqueCopy, mWidth, mHeight, { target.color_format }, false);
    if (mOpaqueCopy.complete) {
        CaptureScene(target, mOpaqueCopy, true, false);
        mOpaqueImage = mOpaqueCopy.Color().id;
    }
}

// The image gathered over the last frames, or source itself if TAA can't run
GLuint PostFxOGL::RunTaa(const PostFxFrame& frame, GLuint source) {
    if (!Ready(mTaaProgram)) {
        return source;
    }
    bool historyValid = false;
    Target* dest = BeginHistory(mTaaHistory, mWidth, mHeight, { GL_RGBA16F, GL_RG16F }, frame, historyValid);
    if (dest == nullptr) {
        return source;
    }
    const Target& read = mTaaHistory.targets[(mFrame & 1) ^ 1];
    Program& p = mTaaProgram;
    BindTexture(kUnitScene, source);
    BindTexture(kUnitDepth, mWorldScene.depth.id);
    BindTexture(kUnitGBufferNormal, historyValid ? read.colors[0].id : 0);
    BindTexture(kUnitKept, historyValid ? read.colors[1].id : 0);
    BindTexture(kUnitGBufferMaterial, mOpaqueImage);
    BindTexture(kUnitGBufferSurfaceNormal, mWorldScene.Color().id);
    SetTemporalUniforms(p, frame, historyValid, kTaaBlend);
    glUniform1f(p.Loc("uOpaqueImageValid"), mOpaqueImage != 0 ? 1.0f : 0.0f);
    SetWaterUniforms(p, *frame.params);
    DrawFullscreen(dest->fbo, mWidth, mHeight);
    return dest->Color().id;
}

void PostFxOGL::RunFxaa(const PostFxFrame& frame, GLuint source, GLuint fbo) {
    Program& p = mFxaaProgram;
    BindTexture(kUnitScene, source);
    SetViewUniforms(p, frame);
    DrawFullscreen(fbo, mWidth, mHeight);
}

void PostFxOGL::RunSharpen(const PostFxFrame& frame, GLuint source, GLuint fbo) {
    Program& p = mSharpenProgram;
    BindTexture(kUnitScene, source);
    SetViewUniforms(p, frame);
    glUniform1f(p.Loc("uSharpness"), std::clamp(frame.params->settings.sharpness, 0.0f, 1.0f));
    DrawFullscreen(fbo, mWidth, mHeight);
}

} // namespace Fast
#endif
