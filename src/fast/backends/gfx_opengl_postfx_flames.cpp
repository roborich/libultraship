#ifdef ENABLE_OPENGL

#include "fast/backends/gfx_opengl_postfx.h"
#include "gfx_opengl_postfx_devtools.h"
#include "gfx_opengl_postfx_flames_shaders.h"
#include "gfx_opengl_postfx_fog_shaders.h"
#include "gfx_opengl_postfx_internal.h"
#include "gfx_opengl_postfx_shaders.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

// The game's flames, drawn by post-fx in their place, with their embers and the hot air over them: see
// gfx_opengl_postfx_flames_shaders.h

namespace Fast {

namespace {

constexpr int kEmbers = 14;            // Over each flame, at most
constexpr int kHeats = 8;              // Flames whose hot air shows at once
constexpr float kHeatReach = 1400.0f;  // World units from the eye it shows within
constexpr float kSmallestHeat = 20.0f; // World units high

Vec3 Foot(const PostFxFlame& flame) {
    return ToVec3(flame.base);
}

float Size(const float v[3]) {
    return std::sqrt(Dot(ToVec3(v), ToVec3(v)));
}

float DistanceTo(const PostFxFlame& flame, const float eye[3]) {
    const Vec3 off = Sub(Foot(flame), ToVec3(eye));
    return std::sqrt(Dot(off, off));
}

bool HeatsAir(const PostFxFlame& flame, const PostFxFrame& frame) {
    return Size(flame.up) >= kSmallestHeat && flame.alpha > 0.2f && DistanceTo(flame, frame.eye) < kHeatReach;
}

// A point on the screen, in framebuffer pixels, and its view depth; negative behind the eye
Vec3 OnScreen(const PostFxFrame& frame, Vec3 p) {
    const float at[4] = { p.x, p.y, p.z, 1.0f };
    float clip[4] = {};
    for (int j = 0; j < 4; j++) {
        for (int i = 0; i < 4; i++) {
            clip[j] += at[i] * frame.viewProj[i][j];
        }
    }
    const float w = std::max(clip[3], 1e-3f);
    return { frame.viewport[0] + (clip[0] / w * 0.5f + 0.5f) * frame.viewport[2],
             frame.viewport[1] + (clip[1] / w * 0.5f + 0.5f) * frame.viewport[3], clip[3] };
}

} // namespace

const char* FlameVs() {
    static const std::string source =
        std::string(PostFxShaders::kNoise) + PostFxShaders::kPreludeCore + PostFxShaders::kFlameVs;
    return source.c_str();
}

const char* FlameFs() {
    static const std::string source = std::string(PostFxShaders::kLatticeNoise) + PostFxShaders::kFlameFs;
    return source.c_str();
}

const char* FlameShimmer() {
    static const std::string source =
        "#define FLAME_HEATS " + std::to_string(kHeats) + "\n" + PostFxShaders::kFlameShimmer;
    return source.c_str();
}

const char* FlameShaderDefines() {
    static const std::string defines = "#define FLAME_EMBERS " + std::to_string(kEmbers) + "\n";
    return defines.c_str();
}

void PostFxOGL::EnsureFlameBuffers() {
    if (mFlameVao != 0) {
        return;
    }
    glGenVertexArrays(1, &mFlameVao);
    glGenBuffers(1, &mFlameVbo);
    glBindVertexArray(mFlameVao);
    glBindBuffer(GL_ARRAY_BUFFER, mFlameVbo);
    constexpr int kAttributes = sizeof(PostFxFlame) / (4 * sizeof(float));
    for (int i = 0; i < kAttributes; i++) {
        glEnableVertexAttribArray(i);
        glVertexAttribPointer(i, 4, GL_FLOAT, GL_FALSE, sizeof(PostFxFlame), (void*)(i * 4 * sizeof(float)));
        glVertexAttribDivisor(i, 1);
    }
}

// Compiles the program and makes the buffers the first time, putting back the game's GL state they bind over
bool PostFxOGL::CanDrawPostFxFlames() {
    if (!mFlameProgram.compiled || mFlameVao == 0) {
        SavedState saved = SaveState();
        Ready(mFlameProgram);
        EnsureFlameBuffers();
        RestoreState(saved);
    }
    return mFlameProgram.id != 0 && mNoise.id != 0;
}

// Blended over what the game drew so far, depth tested but writing none, as the game draws its own
void PostFxOGL::DrawPostFxFlames(int fbId, const PostFxFrame& frame, const PostFxFlameRun& run) {
    FramebufferOGL* target = Framebuffer(fbId);
    if (target == nullptr || frame.params == nullptr || run.count == 0 || !CanDrawPostFxFlames()) {
        return;
    }
    const PostFxSettings& s = frame.params->settings;
    SavedState saved = SaveState();
    mDevTools->BeginPass(PostFxDevTools::kFlamePass);
    SetPassState();
    glBindFramebuffer(GL_FRAMEBUFFER, target->fbo);
    glViewport(frame.viewport[0], frame.viewport[1], frame.viewport[2], frame.viewport[3]);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glDepthMask(GL_FALSE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    ColorMasks masks = SaveColorMasks();
    glColorMaski(0, GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE);
    glColorMaski(kTranslucentDepthBuffer, GL_TRUE, GL_FALSE, GL_FALSE, GL_FALSE);

    Program& p = mFlameProgram;
    BindTexture(kUnitNoise, mNoise.id);
    BindTexture(kUnitOpaqueDepth, mKeptValid ? mOpaqueScene.depth.id : 0);
    SetViewUniforms(p, frame);
    glUniform1f(p.Loc("uSoftOn"), mKeptValid ? 1.0f : 0.0f);
    glUniform1f(p.Loc("uFlameTime"), mFlameClock);
    glUniform1f(p.Loc("uFlameGlow"), std::max(s.flameGlow, 0.0f));
    glUniform1f(p.Loc("uFlameEmbers"), std::clamp(s.flameEmbers, 0.0f, 1.0f));
    glUniform1f(p.Loc("uFogOn"), frame.fogMul != 0.0f ? 1.0f : 0.0f);
    glBindVertexArray(mFlameVao);
    glBindBuffer(GL_ARRAY_BUFFER, mFlameVbo);
    glBufferData(GL_ARRAY_BUFFER, run.count * sizeof(PostFxFlame), run.flames, GL_STREAM_DRAW);
    glDrawArraysInstanced(GL_TRIANGLES, 0, 6 * (1 + (s.flameEmbers > 0.0f ? kEmbers : 0)), (GLsizei)run.count);

    RestoreColorMasks(masks);
    mDevTools->EndPass(PostFxDevTools::kFlamePass);
    RestoreState(saved);
    KeepTranslucentDepthBlend(); // As after the water
}

// Whether any flame this world has drawn wavers the air over it
bool PostFxOGL::FlamesHeatAir(const PostFxFrame& frame) {
    const PostFxParams& params = *frame.params;
    return PostFxWantsFlames(params) && params.settings.flameShimmer > 0.0f &&
           std::any_of(frame.flames.flames, frame.flames.flames + frame.flames.count,
                       [&](const PostFxFlame& flame) { return HeatsAir(flame, frame); });
}

// The hot air over the nearest flames (kFlameShimmer)
void PostFxOGL::SetFlameHeatUniforms(Program& p, const PostFxFrame& frame) {
    std::vector<const PostFxFlame*> nearest;
    for (size_t i = 0; i < frame.flames.count; i++) {
        const PostFxFlame& flame = frame.flames.flames[i];
        if (HeatsAir(flame, frame)) {
            nearest.push_back(&flame);
        }
    }
    std::sort(nearest.begin(), nearest.end(), [&](const PostFxFlame* a, const PostFxFlame* b) {
        return DistanceTo(*a, frame.eye) < DistanceTo(*b, frame.eye);
    });
    float feet[kHeats * 4], ups[kHeats * 2], seeds[kHeats * 2];
    int count = 0;
    for (size_t i = 0; i < nearest.size() && count < kHeats; i++) {
        const PostFxFlame& flame = *nearest[i];
        const Vec3 foot = OnScreen(frame, Foot(flame));
        const Vec3 tip = OnScreen(frame, Add(Foot(flame), ToVec3(flame.up)));
        const float up[2] = { tip.x - foot.x, tip.y - foot.y };
        const float height = std::hypot(up[0], up[1]);
        // One too close to lie flat on the screen, or too small to tell
        if (foot.z < 10.0f || tip.z < 10.0f || height < 6.0f) {
            continue;
        }
        const float distance = DistanceTo(flame, frame.eye);
        feet[count * 4 + 0] = foot.x;
        feet[count * 4 + 1] = foot.y;
        feet[count * 4 + 2] = height * Size(flame.right) / Size(flame.up);
        feet[count * 4 + 3] = foot.z;
        std::copy(up, up + 2, ups + count * 2);
        seeds[count * 2 + 0] = flame.seed;
        seeds[count * 2 + 1] = flame.alpha * std::clamp((kHeatReach - distance) / (kHeatReach * 0.3f), 0.0f, 1.0f);
        count++;
    }
    glUniform1i(p.Loc("uHeatCount"), count);
    glUniform4fv(p.Loc("uHeatFoot"), count, feet);
    glUniform2fv(p.Loc("uHeatUp"), count, ups);
    glUniform2fv(p.Loc("uHeatSeed"), count, seeds);
    glUniform1f(p.Loc("uFlameShimmer"), frame.params->settings.flameShimmer);
    glUniform1f(p.Loc("uFlameTime"), mFlameClock);
}

} // namespace Fast

#endif
