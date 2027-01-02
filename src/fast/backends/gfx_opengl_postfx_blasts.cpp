#ifdef ENABLE_OPENGL

#include "fast/backends/gfx_opengl_postfx.h"
#include "gfx_opengl_postfx_blasts_shaders.h"
#include "gfx_opengl_postfx_devtools.h"
#include "gfx_opengl_postfx_fog_shaders.h"
#include "gfx_opengl_postfx_internal.h"
#include "gfx_opengl_postfx_shaders.h"

#include <algorithm>
#include <cmath>
#include <string>

// Explosions: a fireball that turns to smoke, and the sparks it throws. See gfx_opengl_postfx_blasts_shaders.h.

namespace Fast {

namespace {

constexpr int kSparks = 60;
constexpr float kNoDepth = 65504.0f; // As the shader writes where there is no fire
// Explosions that take up more of the view than this have their fire drawn at half resolution
constexpr float kHalfResShare = 0.18f;

// About how much of the view the fire's card covers, were all of it in view
float ShareOfView(const PostFxFrame& frame, const PostFxBlast& blast) {
    const float reach = blast.radius * (0.92f + 0.16f * blast.age) * 1.5f * std::max(blast.tall, 1.0f);
    const float away =
        std::hypot(blast.pos[0] - frame.eye[0], blast.pos[1] - frame.eye[1], blast.pos[2] - frame.eye[2]);
    if (away <= reach * 1.15f || frame.viewport[2] <= 0) {
        return 1.0f;
    }
    const float zoom = std::hypot(frame.viewProj[0][1], frame.viewProj[1][1], frame.viewProj[2][1]);
    const float high = reach / away * zoom;
    return std::min(high * high * frame.viewport[3] / frame.viewport[2], 1.0f);
}

} // namespace

const char* BlastVs() {
    static const std::string source = std::string(PostFxShaders::kNoise) + PostFxShaders::kPreludeCore +
                                      PostFxShaders::kBlastCommon + PostFxShaders::kBlastVs;
    return source.c_str();
}

const char* BlastFs() {
    static const std::string source =
        std::string(PostFxShaders::kLatticeNoise) + PostFxShaders::kBlastCommon + PostFxShaders::kBlastFs;
    return source.c_str();
}

const char* BlastShaderDefines() {
#ifndef USE_OPENGLES
    static const std::string defines = "#define FRONT_DEPTH_OUT " + std::to_string(kTranslucentDepthBuffer) + "\n";
    return defines.c_str();
#else
    return "";
#endif
}

const char* BlastHalfShaderDefines() {
    return "#define HALF_FIRE 1\n#define FRONT_DEPTH_OUT 1\n";
}

void PostFxOGL::SetBlastUniforms(Program& p, const PostFxFrame& frame, const PostFxBlast& blast) {
    SetViewUniforms(p, frame);
    glUniform1f(p.Loc("uSoftOn"), mKeptValid ? 1.0f : 0.0f);
    glUniform1f(p.Loc("uFogOn"), frame.fogMul != 0.0f ? 1.0f : 0.0f);
    glUniform4f(p.Loc("uBlast"), blast.pos[0], blast.pos[1], blast.pos[2], blast.radius);
    glUniform4f(p.Loc("uBlastTime"), blast.age, blast.life, blast.seed, blast.rise);
    glUniform3fv(p.Loc("uBlastCore"), 1, blast.core);
    glUniform3fv(p.Loc("uBlastEdge"), 1, blast.edge);
    glUniform1f(p.Loc("uBlastSmoke"), std::clamp(blast.smoke, 0.0f, 1.0f));
    glUniform1f(p.Loc("uBlastTall"), std::max(blast.tall, 1.0f));
    glUniform1f(p.Loc("uBlastGlow"), std::max(frame.params->settings.flameGlow, 0.0f));
}

// The fire alone into mBlastHalf, which the blast's own draw then lays over the world. False when it can't.
bool PostFxOGL::DrawBlastHalf(const PostFxFrame& frame, const PostFxBlast& blast) {
    if (!Ready(mBlastHalfProgram)) {
        return false;
    }
    EnsureTarget(mBlastHalf, (mWidth + 1) / 2, (mHeight + 1) / 2, { GL_RGBA16F, GL_RG16F }, false);
    if (!mBlastHalf.complete) {
        return false;
    }
    SetPassState();
    BindFullscreen(mBlastHalf.fbo, mBlastHalf.Color().width, mBlastHalf.Color().height);
    const float noFire[4] = {}, noDepth[4] = { kNoDepth, kNoDepth };
    glClearBufferfv(GL_COLOR, 0, noFire);
    glClearBufferfv(GL_COLOR, 1, noDepth);
    glViewport(frame.viewport[0] / 2, frame.viewport[1] / 2, (frame.viewport[2] + 1) / 2, (frame.viewport[3] + 1) / 2);
    SetBlastUniforms(mBlastHalfProgram, frame, blast);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    return true;
}

// Blended over what the game drew so far
void PostFxOGL::DrawPostFxBlast(int fbId, const PostFxFrame& frame, const PostFxBlast& blast) {
    FramebufferOGL* target = Framebuffer(fbId);
    if (target == nullptr || frame.params == nullptr || blast.age >= blast.life) {
        return;
    }
    SavedState saved = SaveState();
    if (!Ready(mBlastProgram) || mNoise.id == 0) {
        RestoreState(saved);
        return;
    }
    mDevTools->BeginPass(PostFxDevTools::kBlastPass);
    ColorMasks masks = SaveColorMasks();
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    BindTexture(kUnitNoise, mNoise.id);
    BindTexture(kUnitOpaqueDepth, mKeptValid ? mOpaqueScene.depth.id : 0);
    const bool half = ShareOfView(frame, blast) > kHalfResShare && DrawBlastHalf(frame, blast);

    BeginBlendedDraw(*target, frame, GL_ONE, false);
    // The shader tells what hides the fire from the opaque world's depth, which it lies behind and before. Where the
    // lighting kept none, the fire is tested as a flat card.
    if (mKeptValid) {
        glDisable(GL_DEPTH_TEST);
    }
    SetBlastUniforms(mBlastProgram, frame, blast);
    BindTexture(kUnitBlastHalf, half ? mBlastHalf.Color().id : 0);
    BindTexture(kUnitBlastHalfDepth, half ? mBlastHalf.colors[1].id : 0);
    glUniform1f(mBlastProgram.Loc("uFireHalfOn"), half ? 1.0f : 0.0f);
    glBindVertexArray(mVao);
    glDrawArrays(GL_TRIANGLES, 0, 6 * (1 + (int)(kSparks * std::clamp(blast.sparks, 0.0f, 1.0f))));

    RestoreColorMasks(masks);
    mDevTools->EndPass(PostFxDevTools::kBlastPass);
    RestoreState(saved);
    KeepTranslucentDepthBlend(); // As after the water
}

} // namespace Fast

#endif
