#ifdef ENABLE_OPENGL

#include "fast/backends/gfx_opengl_postfx.h"
#include "gfx_opengl_postfx_blasts_shaders.h"
#include "gfx_opengl_postfx_devtools.h"
#include "gfx_opengl_postfx_fog_shaders.h"
#include "gfx_opengl_postfx_internal.h"
#include "gfx_opengl_postfx_shaders.h"

#include <algorithm>
#include <string>

// Explosions: a fireball that turns to smoke, and the sparks it throws. See gfx_opengl_postfx_blasts_shaders.h.

namespace Fast {

namespace {

constexpr int kSparks = 60;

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

// BLAST_REACH: how many times the fire's radius its billows stray at most
const char* BlastShaderDefines() {
    return "#define BLAST_REACH 1.7\n";
}

// Blended over what the game drew so far. It measures what hides it itself, as it has depth of its own.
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
    mDevTools->BeginPass(PostFxDevTools::kFlamePass);
    SetPassState();
    glBindFramebuffer(GL_FRAMEBUFFER, target->fbo);
    glViewport(frame.viewport[0], frame.viewport[1], frame.viewport[2], frame.viewport[3]);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    ColorMasks masks = SaveColorMasks();
    glColorMaski(0, GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE);
    glColorMaski(kTranslucentDepthBuffer, GL_TRUE, GL_FALSE, GL_FALSE, GL_FALSE);

    Program& p = mBlastProgram;
    BindTexture(kUnitNoise, mNoise.id);
    BindTexture(kUnitOpaqueDepth, mKeptValid ? mOpaqueScene.depth.id : 0);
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
    glBindVertexArray(mVao);
    glDrawArrays(GL_TRIANGLES, 0, 6 * (1 + (int)(kSparks * std::clamp(blast.sparks, 0.0f, 1.0f))));

    RestoreColorMasks(masks);
    mDevTools->EndPass(PostFxDevTools::kFlamePass);
    RestoreState(saved);
    KeepTranslucentDepthBlend(); // As after the water
}

} // namespace Fast

#endif
