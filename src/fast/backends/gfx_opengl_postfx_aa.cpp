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

// Keeps this frame's camera, without its jitter, for the next frame to follow pixels back through
void PostFxOGL::RememberView(const PostFxFrame& frame) {
    mPrevView = mView;
    mView.frame = mFrame;
    mView.valid = true;
    std::copy(frame.viewport, frame.viewport + 4, mView.viewport);
    std::copy(&frame.viewProj[0][0], &frame.viewProj[0][0] + 16, &mView.viewProj[0][0]);
    PostFxShiftClip(mView.viewProj, -frame.jitter[0], -frame.jitter[1]);
}

// Last frame was drawn just before this one, through the same viewport
bool PostFxOGL::PrevViewMatches(const PostFxFrame& frame) const {
    return mPrevView.valid && mPrevView.frame + 1 == mFrame &&
           std::equal(frame.viewport, frame.viewport + 4, mPrevView.viewport);
}

// The target this frame writes, and the other one if it holds last frame's
PostFxOGL::HistoryTargets PostFxOGL::BeginHistory(History& h, int width, int height,
                                                  std::initializer_list<GLenum> formats, const PostFxFrame& frame) {
    Target& write = h.targets[mFrame & 1];
    Target& read = h.targets[(mFrame & 1) ^ 1];
    EnsureTarget(write, width, height, formats, false);
    bool readValid = h.any && h.written + 1 == mFrame && read.complete && read.Color().width == width &&
                     read.Color().height == height && HasFormats(read, formats) && PrevViewMatches(frame);
    if (!write.complete) {
        return { nullptr, nullptr };
    }
    h.written = mFrame;
    h.any = true;
    if (!readValid) {
        return { &write, nullptr };
    }
    // Keeps it from being freed as idle while it is read
    read.lastUsed = write.lastUsed;
    return { &write, &read };
}

// history: last frame's targets, null if there are none to read
void PostFxOGL::SetTemporalUniforms(Program& p, const PostFxFrame& frame, const Target* history, float blend) {
    SetViewUniforms(p, frame);
    glUniformMatrix4fv(p.Loc("uPrevViewProj"), 1, GL_FALSE, &mPrevView.viewProj[0][0]);
    glUniform4f(p.Loc("uPrevViewport"), (float)mPrevView.viewport[0], (float)mPrevView.viewport[1],
                (float)mPrevView.viewport[2], (float)mPrevView.viewport[3]);
    glUniform2f(p.Loc("uJitterPixels"), frame.jitter[0] * 0.5f * (float)frame.viewport[2],
                frame.jitter[1] * 0.5f * (float)frame.viewport[3]);
    glUniform1f(p.Loc("uHistoryValid"), history != nullptr ? 1.0f : 0.0f);
    glUniform1f(p.Loc("uBlend"), blend);
}

// The lighting terms the composite reads: this frame's, blended with the last frames' when the effects are smoothed.
// Terms it doesn't use are left out.
const PostFxOGL::Target& PostFxOGL::SmoothLighting(const PostFxFrame& frame, LightingTermsUsed used) {
    if (!frame.params->settings.smoothEffects || !Ready(mSmoothLightingProgram)) {
        return mLighting;
    }
    int width = mLighting.Color().width, height = mLighting.Color().height;
    // In the terms' own formats. Blending a tenth of a step into 8 bits can leave a term a step or two off, which
    // doesn't show.
    bool windows = mLighting.colors[3].id != 0;
    HistoryTargets history =
        windows ? BeginHistory(mLightingHistory, width, height, { GL_RGBA16F, GL_RGBA8, GL_RGBA8, GL_RGBA8 }, frame)
                : BeginHistory(mLightingHistory, width, height, { GL_RGBA16F, GL_RGBA8, GL_RGBA8 }, frame);
    if (history.write == nullptr) {
        return mLighting;
    }
    Program& p = mSmoothLightingProgram;
    BindTexture(kUnitDepth, mOpaqueScene.depth.id);
    const int termUnits[] = { kUnitTerm0, kUnitTerm1, kUnitTerm2, kUnitTerm3 };
    const int historyUnits[] = { kUnitHistory0, kUnitHistory1, kUnitHistory2, kUnitHistory3 };
    for (int i = 0; i < 4; i++) {
        BindTexture(termUnits[i], mLighting.colors[i].id);
        BindTexture(historyUnits[i], history.ReadColor(i));
    }
    SetTemporalUniforms(p, frame, history.read, kSmoothBlend);
    glUniform3i(p.Loc("uTermUsed"), used.bounce, used.pointShadows, used.windows && windows);
    DrawFullscreen(history.write->fbo, width, height);
    return *history.write;
}

// The fog this frame, blended with the last frames' when the effects are smoothed
GLuint PostFxOGL::SmoothFog(const PostFxFrame& frame) {
    if (!frame.params->settings.smoothEffects || !Ready(mSmoothFogProgram)) {
        return mFog.Color().id;
    }
    int width = mFog.Color().width, height = mFog.Color().height;
    HistoryTargets history = BeginHistory(mFogHistory, width, height, { GL_RGBA16F, GL_R16F }, frame);
    if (history.write == nullptr) {
        return mFog.Color().id;
    }
    Program& p = mSmoothFogProgram;
    BindTexture(kUnitDepth, FrontDepth());
    BindTexture(kUnitTerm0, mFog.Color().id);
    BindTexture(kUnitHistory0, history.ReadColor(0));
    BindTexture(kUnitHistoryDepth, history.ReadColor(1));
    SetTemporalUniforms(p, frame, history.read, kSmoothBlend);
    DrawFullscreen(history.write->fbo, width, height);
    return history.write->Color().id;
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
    HistoryTargets history = BeginHistory(mTaaHistory, mWidth, mHeight, { GL_RGBA16F, GL_RG16F }, frame);
    if (history.write == nullptr) {
        return source;
    }
    Program& p = mTaaProgram;
    BindTexture(kUnitScene, source);
    BindTexture(kUnitDepth, mWorldScene.depth.id);
    BindTexture(kUnitHistory0, history.ReadColor(0));
    BindTexture(kUnitHistorySurface, history.ReadColor(1));
    BindTexture(kUnitOpaqueImage, mOpaqueImage);
    BindTexture(kUnitWorldImage, mWorldScene.Color().id);
    BindTexture(kUnitGBufferMotion, mMotionValid ? mGBuffer[4].id : 0);
    SetTemporalUniforms(p, frame, history.read, kTaaBlend);
    glUniform1f(p.Loc("uOpaqueImageValid"), mOpaqueImage != 0 ? 1.0f : 0.0f);
    glUniform1f(p.Loc("uMotionValid"), mMotionValid ? 1.0f : 0.0f);
    SetWaterUniforms(p, frame);
    DrawFullscreen(history.write->fbo, mWidth, mHeight);
    return history.write->Color().id;
}

void PostFxOGL::RunFxaa(const FramebufferOGL& target, const PostFxFrame& frame, GLuint source, GLuint fbo) {
    Program& p = mFxaaProgram;
    BindTexture(kUnitScene, source);
    SetViewUniforms(p, frame);
    SetOutputUniforms(p, target, fbo);
    DrawFullscreen(fbo, mWidth, mHeight);
}

void PostFxOGL::RunSharpen(const FramebufferOGL& target, const PostFxFrame& frame, GLuint source, GLuint fbo) {
    Program& p = mSharpenProgram;
    BindTexture(kUnitScene, source);
    SetViewUniforms(p, frame);
    SetOutputUniforms(p, target, fbo);
    glUniform1f(p.Loc("uSharpness"), std::clamp(frame.params->settings.sharpness, 0.0f, 1.0f));
    DrawFullscreen(fbo, mWidth, mHeight);
}

} // namespace Fast
#endif
