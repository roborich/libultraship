#ifdef ENABLE_OPENGL

#include "fast/backends/gfx_opengl_postfx.h"
#include "gfx_opengl_postfx_internal.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <string>

// The front depth: the game draws some surfaces that hide what is behind them (tree cards) in its translucent world,
// without writing depth, so the scene's depth holds what lies behind them. While the translucent world draws, the
// game shader writes each surface's view depth into a target of its own, keeping the nearest, and at the world's end
// that is merged with the scene's depth for the effects that measure through the air: the fog and depth of field.
// Beside it goes the share of what lies behind that still shows through post-fx's own waterfalls, so what the world
// stage adds to the opaque world (wet ground, reflections) doesn't show over them.

namespace Fast {

namespace {

// Where no mostly opaque surface was drawn; the half float's largest value, which the game shader writes too
constexpr GLfloat kNoFrontSurface = 65504.0f;

} // namespace

// Lets a shader drawn in the translucent world write its view depth there, as the game's does
const char* FrontDepthShaderDefines() {
#ifndef USE_OPENGLES
    static const std::string defines = "#define FRONT_DEPTH_OUT " + std::to_string(kTranslucentDepthBuffer) + "\n";
    return defines.c_str();
#else
    return "";
#endif
}

#ifndef USE_OPENGLES
// True when the target was rebuilt. Only the texture drawn into is made: the multisampled one with MSAA, which the
// merge reads directly.
bool PostFxOGL::EnsureTranslucentDepth(int width, int height, uint32_t samples, bool withShown) {
    const GLenum format = withShown ? GL_RG16F : GL_R16F;
    samples = std::max(samples, 1u);
    if (mTranslucentDepth.format == format && mTranslucentDepthSamples == samples && mTranslucentDepth.width == width &&
        mTranslucentDepth.height == height) {
        return false;
    }
    DestroyTranslucentDepth();
    if (samples > 1) {
        glGenTextures(1, &mTranslucentDepthMsaa);
        glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, mTranslucentDepthMsaa);
        glTexImage2DMultisample(GL_TEXTURE_2D_MULTISAMPLE, (GLsizei)samples, format, width, height, GL_TRUE);
        glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, 0);
    } else {
        GLint boundTexture;
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &boundTexture);
        glGenTextures(1, &mTranslucentDepth.id);
        glBindTexture(GL_TEXTURE_2D, mTranslucentDepth.id);
        glTexImage2D(GL_TEXTURE_2D, 0, format, width, height, 0, withShown ? GL_RG : GL_RED, GL_HALF_FLOAT, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glBindTexture(GL_TEXTURE_2D, (GLuint)boundTexture);
    }
    mTranslucentDepth.width = width;
    mTranslucentDepth.height = height;
    mTranslucentDepth.format = format;
    mTranslucentDepthSamples = samples;
    return true;
}

// To the framebuffer bound for drawing, with the draw buffers the game shader's outputs go to: color and view depth
void PostFxOGL::AttachTranslucentDepth(bool attach) {
    GLenum attachment = GL_COLOR_ATTACHMENT0 + kTranslucentDepthBuffer;
    if (mTranslucentDepthSamples > 1) {
        glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, attachment, GL_TEXTURE_2D_MULTISAMPLE,
                               attach ? mTranslucentDepthMsaa : 0, 0);
    } else {
        glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, attachment, GL_TEXTURE_2D, attach ? mTranslucentDepth.id : 0, 0);
    }
    GLenum buffers[kTranslucentDepthBuffer + 1] = {};
    buffers[0] = GL_COLOR_ATTACHMENT0;
    for (int i = 1; i < kTranslucentDepthBuffer; i++) {
        buffers[i] = GL_NONE;
    }
    buffers[kTranslucentDepthBuffer] = attachment;
    glDrawBuffers(attach ? kTranslucentDepthBuffer + 1 : 1, buffers);
}

// The target keeps the nearest depth whether or not the game blends its color, so turning blending off for every
// target leaves it on there
void PostFxOGL::KeepTranslucentDepthBlend() {
    if (mTranslucentDepthActive) {
        glEnablei(GL_BLEND, kTranslucentDepthBuffer);
        glBlendEquationi(kTranslucentDepthBuffer, GL_MIN);
    }
}

void PostFxOGL::OnBlendDisabled() {
    KeepTranslucentDepthBlend();
}

void PostFxOGL::SetPostFxTranslucentDepthWrite(bool enable) {
    if (mTranslucentDepthActive) {
        glColorMaski(kTranslucentDepthBuffer, enable, GL_FALSE, GL_FALSE, GL_FALSE);
    }
}

bool PostFxOGL::BeginPostFxTranslucentDepth(int fbId, const PostFxFrame& frame) {
    mTranslucentDepthDrawn = false;
    FramebufferOGL* target = fbId > 0 ? Framebuffer(fbId) : nullptr;
    if (target == nullptr || target->fbo == 0 || !GetPostFxCaps().gbuffer || !WorldStageReadsFrontDepth(frame)) {
        return false;
    }
    mTranslucentDepthLastUsed = Seconds();
    // Only waterfalls write the share that shows. Once a scene has any it stays, so turning to and from them rebuilds
    // nothing
    if (PostFxHasWaterfalls(frame)) {
        mFallsSeenVersion = frame.params->floorsVersion;
    }
    const bool falls = PostFxWantsFalls(*frame.params) && mFallsSeenVersion == frame.params->floorsVersion;
    bool rebuilt = EnsureTranslucentDepth((int)target->width, (int)target->height, target->msaa_level, falls);
    bool checked = !rebuilt && mTranslucentCheckedFbo == target->fbo;
    if (checked && !mTranslucentAttaches) {
        return false;
    }

    GLint drawFbo;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &drawFbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, target->fbo);
    AttachTranslucentDepth(true);
    if (!checked) {
        mTranslucentCheckedFbo = target->fbo;
        mTranslucentAttaches = glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    }
    if (mTranslucentAttaches) {
        GLboolean scissor = glIsEnabled(GL_SCISSOR_TEST);
        glDisable(GL_SCISSOR_TEST);
        glColorMaski(kTranslucentDepthBuffer, GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        const GLfloat none[4] = { kNoFrontSurface, 1.0f, 0.0f, 0.0f };
        glClearBufferfv(GL_COLOR, kTranslucentDepthBuffer, none);
        if (scissor) {
            glEnable(GL_SCISSOR_TEST);
        }
        mTranslucentDepthActive = true;
        KeepTranslucentDepthBlend();
    } else {
        SPDLOG_ERROR("PostFx: translucent depth could not be attached to the game framebuffer");
        AttachTranslucentDepth(false);
    }
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)drawFbo);
    return mTranslucentDepthActive;
}

// The draw state goes back even when the game framebuffer is gone, so blending and the write mask don't stay set
void PostFxOGL::EndPostFxTranslucentDepth(int fbId) {
    if (!mTranslucentDepthActive) {
        return;
    }
    mTranslucentDepthActive = false;
    glColorMaski(kTranslucentDepthBuffer, GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glBlendEquationi(kTranslucentDepthBuffer, GL_FUNC_ADD);
    glDisablei(GL_BLEND, kTranslucentDepthBuffer);
    FramebufferOGL* target = fbId > 0 ? Framebuffer(fbId) : nullptr;
    if (target == nullptr) {
        return;
    }
    mTranslucentDepthDrawn = true;

    GLint drawFbo;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &drawFbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, target->fbo);
    AttachTranslucentDepth(false);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)drawFbo);
}
#else
void PostFxOGL::OnBlendDisabled() {
}

void PostFxOGL::SetPostFxTranslucentDepthWrite(bool enable) {
}

bool PostFxOGL::BeginPostFxTranslucentDepth(int fbId, const PostFxFrame& frame) {
    return false;
}

void PostFxOGL::EndPostFxTranslucentDepth(int fbId) {
}

void PostFxOGL::KeepTranslucentDepthBlend() {
}
#endif

void PostFxOGL::DestroyTranslucentDepth() {
    DestroyTexture(mTranslucentDepth);
    if (mTranslucentDepthMsaa != 0) {
        glDeleteTextures(1, &mTranslucentDepthMsaa);
        mTranslucentDepthMsaa = 0;
    }
    mTranslucentDepthSamples = 0;
    mTranslucentCheckedFbo = 0;
    mTranslucentDepthDrawn = false;
}

// After the world's scene is captured: the nearer of its depth and the translucent world's, into mFrontDepth
void PostFxOGL::MergeFrontDepth(const PostFxFrame& frame) {
    mFrontDepthValid = mShownThroughFallsValid = false;
    if (!mTranslucentDepthDrawn) {
        return;
    }
    mTranslucentDepthDrawn = false;
    bool multisampled = mTranslucentDepthSamples > 1;
    Program& p = multisampled ? mFrontDepthMsProgram : mFrontDepthProgram;
    if (!Ready(p)) {
        return;
    }
    const bool withShown = mTranslucentDepth.format == GL_RG16F;
    EnsureTarget(mFrontDepth, mWidth, mHeight, { withShown ? GL_RG32F : GL_R32F }, false);
    if (!mFrontDepth.complete) {
        return;
    }
    BindTexture(kUnitDepth, mWorldScene.depth.id);
    SetViewUniforms(p, frame);
    if (multisampled) {
        glActiveTexture(GL_TEXTURE0 + kUnitFrontDepth);
        glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, mTranslucentDepthMsaa);
        glUniform1i(p.Loc("uSamples"), (GLint)mTranslucentDepthSamples);
    } else {
        BindTexture(kUnitFrontDepth, mTranslucentDepth.id);
    }
    DrawFullscreen(mFrontDepth.fbo, mWidth, mHeight);
    if (multisampled) {
        glActiveTexture(GL_TEXTURE0 + kUnitFrontDepth);
        glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, 0);
    }
    mFrontDepthValid = true;
    mShownThroughFallsValid = withShown;
}

// The depth the fog and depth of field measure to: the front depth when this world has one, else the scene's
GLuint PostFxOGL::FrontDepth() const {
    return mFrontDepthValid ? mFrontDepth.Color().id : mWorldScene.depth.id;
}

} // namespace Fast

#endif
