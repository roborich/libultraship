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
    ColorMasks masks = BeginBlendedDraw(*target, frame, GL_ONE, false);
    // The shader tells what hides the fire from the opaque world's depth, which it lies behind and before. Where the
    // lighting kept none, the fire is tested as a flat card.
    if (mKeptValid) {
        glDisable(GL_DEPTH_TEST);
    }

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
    mDevTools->EndPass(PostFxDevTools::kBlastPass);
    RestoreState(saved);
    KeepTranslucentDepthBlend(); // As after the water
}

} // namespace Fast

#endif
