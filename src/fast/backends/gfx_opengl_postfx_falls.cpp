#ifdef ENABLE_OPENGL

#include "fast/backends/gfx_opengl_postfx.h"
#include "gfx_opengl_postfx_devtools.h"
#include "gfx_opengl_postfx_internal.h"
#include "fast/postfx_falls.h"
#include "fast/postfx_running_water.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

// The game's waterfalls, drawn by post-fx in their place, the water churning where they land and the mist rising there:
// see gfx_opengl_postfx_falls_shaders.h

namespace Fast {

namespace {

constexpr float kMistWind = 26.0f;            // World units a second the wind carries the mist, at its usual strength
constexpr float kMistReach = 6000.0f;         // World units from the eye the mist is drawn within
constexpr float kFountainMistReach = 2500.0f; // ...and a fountain's
constexpr float kFullMistDrop = 260.0f;       // Falls this high raise as thick a mist as any
constexpr float kFullMistWidth = 450.0f;      // ...and this wide, whose puffs lie farther apart
constexpr float kSmallestPuff = 14.0f;
constexpr float kLargestPuff = 170.0f;
constexpr float kRingReach = 2.2f;        // As kChurnFs has it (RING_REACH)
constexpr int kSprayLayers = 2;           // Around the sheet of a tall fall
constexpr float kSprayPuffs = 5.5f;       // Puffs' sizes from where a fall lands that its spray wets
constexpr float kFountainStrength = 0.5f; // Of a waterfall's, as Fall Strength scales both

bool IsFountain(PostFxFallKind kind) {
    return kind == PostFxFallKind::Bell || kind == PostFxFallKind::Jet;
}

// How much of a fountain's water its nozzle has whitened
float StirredShare(PostFxFallKind kind) {
    return kind == PostFxFallKind::Jet ? 0.55f : kind == PostFxFallKind::Bell ? 0.2f : 0.0f;
}

float ImpactWidth(const PostFxFallImpact& impact) {
    constexpr float kAround = 6.2831853f;
    return std::hypot(impact.line[2] - impact.line[0], impact.line[3] - impact.line[1]) + impact.round * kAround;
}

float MistReach(const PostFxFallImpact& impact) {
    return impact.round > 0.0f ? kFountainMistReach : kMistReach;
}

// World units across half of a puff of its mist as it forms
float PuffSize(const PostFxFallImpact& impact) {
    return std::clamp(std::min(impact.drop * 0.13f, 30.0f + ImpactWidth(impact) * 0.3f), kSmallestPuff, kLargestPuff);
}

// The impacts nearest the eye that `wanted` picks, nearest first
template <typename Wanted> PostFxOGL::FallImpacts NearestImpacts(const PostFxFrame& frame, Wanted wanted) {
    PostFxOGL::FallImpacts out{};
    float distances[kPostFxMaxFallImpacts];
    for (size_t i = 0; i < frame.fallImpactCount; i++) {
        const PostFxFallImpact& impact = frame.fallImpacts[i];
        const float distance = PostFxDistanceToImpact(impact, frame.eye);
        if (!wanted(impact, distance)) {
            continue;
        }
        int at = out.count;
        while (at > 0 && distances[at - 1] > distance) {
            at--;
        }
        if (at == kPostFxMaxFallImpacts) {
            continue;
        }
        out.count = std::min(out.count + 1, kPostFxMaxFallImpacts);
        for (int j = out.count - 1; j > at; j--) {
            distances[j] = distances[j - 1];
            out.nearest[j] = out.nearest[j - 1];
        }
        distances[at] = distance;
        out.nearest[at] = &impact;
    }
    return out;
}

// Whether what an impact churns reaches any of a run's triangles, by their bounds
bool ChurnsRun(const PostFxFallImpact& impact, float reach, const PostFxWaterRun& run) {
    constexpr float kLevel = 2.0f; // As kChurnFs tells water at another height
    const auto [minX, maxX] = std::minmax(impact.line[0], impact.line[2]);
    const auto [minZ, maxZ] = std::minmax(impact.line[1], impact.line[3]);
    for (size_t v = 0; v + 2 < run.vertCount; v += 3) {
        const float *a = run.verts[v].world, *b = run.verts[v + 1].world, *c = run.verts[v + 2].world;
        const auto [lowX, highX] = std::minmax({ a[0], b[0], c[0] });
        const auto [lowY, highY] = std::minmax({ a[1], b[1], c[1] });
        const auto [lowZ, highZ] = std::minmax({ a[2], b[2], c[2] });
        if (impact.y >= lowY - kLevel && impact.y <= highY + kLevel && maxX + reach >= lowX && minX - reach <= highX &&
            maxZ + reach >= lowZ && minZ - reach <= highZ) {
            return true;
        }
    }
    return false;
}

// Each instance reads all three corners of one of a batch's triangles from the bound buffer
void PointAtTriangles(const PostFxFallBatch& batch) {
    // World position and distance fallen; the rest of its place on the fall; facing and how much shows
    const size_t attributes[] = { offsetof(PostFxFallVertex, world), offsetof(PostFxFallVertex, across),
                                  offsetof(PostFxFallVertex, out) };
    for (int i = 0; i < 3 * 3; i++) {
        glEnableVertexAttribArray(i);
        glVertexAttribPointer(i, 4, GL_FLOAT, GL_FALSE, 3 * sizeof(PostFxFallVertex),
                              (void*)(attributes[i / 3] + (batch.firstVert + i % 3) * sizeof(PostFxFallVertex)));
        glVertexAttribDivisor(i, 1);
    }
}

// The triangles kFallVs splits one of the game's into, between rows of vertices each one longer than the last
std::vector<uint16_t> FallMesh() {
    std::vector<uint16_t> indices;
    for (int row = 0; row < kFallMeshSplit; row++) {
        const int above = row * (row + 1) / 2, below = above + row + 1;
        for (int i = 0; i <= row; i++) {
            for (int v : { above + i, below + i, below + i + 1 }) {
                indices.push_back((uint16_t)v);
            }
            if (i < row) {
                for (int v : { above + i, below + i + 1, above + i + 1 }) {
                    indices.push_back((uint16_t)v);
                }
            }
        }
    }
    return indices;
}

// A texture made once, with smaller copies of itself down to 1 / 2^lastMip for seeing it from afar
GLuint MakeMippedTexture(GLenum internalFormat, GLenum format, int width, int height, GLint wrap, int lastMip,
                         const std::vector<uint8_t>& texels) {
    GLuint id = 0;
    glGenTextures(1, &id);
    glActiveTexture(GL_TEXTURE0 + kUnitRunningWater);
    glBindTexture(GL_TEXTURE_2D, id);
    glTexImage2D(GL_TEXTURE_2D, 0, internalFormat, width, height, 0, format, GL_UNSIGNED_BYTE, texels.data());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wrap);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wrap);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, lastMip);
#ifdef GL_TEXTURE_MAX_ANISOTROPY_EXT
    // The falls stretch theirs along the water's way
    glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, 4.0f);
#endif
    glGenerateMipmap(GL_TEXTURE_2D);
    return id;
}

} // namespace

// The impacts that churn a run of water, none for falls with no strength. Rapids run away from the nearest one however
// far off and weak it is.
PostFxOGL::FallImpacts PostFxOGL::ChurningImpacts(const PostFxFrame& frame, const PostFxWaterRun& run, bool rapids) {
    if (!PostFxWantsFalls(*frame.params) || (!rapids && frame.params->settings.fallStrength <= 0.0f)) {
        return {};
    }
    return NearestImpacts(frame, [&](const PostFxFallImpact& impact, float) {
        return impact.inWater && (rapids || ChurnsRun(impact, impact.reach * kRingReach, run));
    });
}

// ...and those that raise mist
PostFxOGL::FallImpacts PostFxOGL::MistyImpacts(const PostFxFrame& frame) {
    if (!PostFxWantsFalls(*frame.params) || PostFxWantsUnderwater(*frame.params) ||
        PostFxFallMist(*frame.params) <= 0.0f) {
        return {};
    }
    return NearestImpacts(frame, [](const PostFxFallImpact& impact, float distance) {
        return !impact.lip && distance < MistReach(impact);
    });
}

PostFxOGL::FallImpacts PostFxOGL::DampingImpacts(const PostFxFrame& frame) {
    if (!PostFxWantsFallDamp(*frame.params)) {
        return {};
    }
    return NearestImpacts(frame,
                          [](const PostFxFallImpact& impact, float) { return !impact.lip && impact.round <= 0.0f; });
}

void PostFxOGL::SetFallDampUniforms(Program& p, const PostFxFrame& frame) {
    const FallImpacts impacts = DampingImpacts(frame);
    float lines[kPostFxMaxFallImpacts * 4], outs[kPostFxMaxFallImpacts * 4], sprays[kPostFxMaxFallImpacts * 2];
    for (int i = 0; i < impacts.count; i++) {
        const PostFxFallImpact& impact = *impacts.nearest[i];
        const float out[4] = { impact.out[0], impact.out[1], impact.lean, impact.y };
        std::copy(impact.line, impact.line + 4, lines + i * 4);
        std::copy(out, out + 4, outs + i * 4);
        sprays[i * 2 + 0] = impact.drop;
        sprays[i * 2 + 1] = std::max(PuffSize(impact) * kSprayPuffs * PostFxFallDamp(*frame.params), 1.0f);
    }
    glUniform1i(p.Loc("uFallCount"), impacts.count);
    glUniform4fv(p.Loc("uFallLine"), impacts.count, lines);
    glUniform4fv(p.Loc("uFallOut"), impacts.count, outs);
    glUniform2fv(p.Loc("uFallSpray"), impacts.count, sprays);
}

void PostFxOGL::SetImpactUniforms(Program& p, const FallImpacts& impacts) {
    float lines[kPostFxMaxFallImpacts * 4], shapes[kPostFxMaxFallImpacts * 4];
    float heights[kPostFxMaxFallImpacts], leans[kPostFxMaxFallImpacts];
    for (int i = 0; i < impacts.count; i++) {
        const PostFxFallImpact& impact = *impacts.nearest[i];
        std::copy(impact.line, impact.line + 4, lines + i * 4);
        shapes[i * 4 + 0] = impact.out[0];
        shapes[i * 4 + 1] = impact.out[1];
        shapes[i * 4 + 2] = std::max(impact.reach, 1.0f) * (impact.lip ? -1.0f : 1.0f);
        shapes[i * 4 + 3] = impact.y;
        heights[i] = impact.drop;
        leans[i] = impact.round > 0.0f ? -impact.round : impact.lean; // As kFallMistVs has it
    }
    glUniform1f(p.Loc("uChurnTime"), mFallClock);
    glUniform1i(p.Loc("uImpactCount"), impacts.count);
    glUniform4fv(p.Loc("uImpactLine"), impacts.count, lines);
    glUniform4fv(p.Loc("uImpactShape"), impacts.count, shapes);
    glUniform1fv(p.Loc("uFallHeight"), impacts.count, heights);
    glUniform1fv(p.Loc("uFallLean"), impacts.count, leans);
}

// The falls' texture takes some 40 ms to make, so another thread does, and the game draws its own falls until then
void PostFxOGL::EnsureFallBuffers() {
    if (mFallVao != 0) {
        return;
    }
    if (!mRunningTexels.valid()) {
        mRunningTexels = std::async(std::launch::async, BuildPostFxRunningWater);
    }
    if (mRunningTexels.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
        return;
    }
    glGenVertexArrays(1, &mFallVao);
    glGenBuffers(1, &mFallVbo);
    glGenBuffers(1, &mFallIbo);
    const std::vector<uint16_t> mesh = FallMesh();
    glBindVertexArray(mFallVao);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, mFallIbo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, mesh.size() * sizeof(uint16_t), mesh.data(), GL_STATIC_DRAW);
    mRunningWater = MakeMippedTexture(GL_RGBA8, GL_RGBA, PostFxRunningWater::kSize, PostFxRunningWater::kSize,
                                      GL_REPEAT, 8, mRunningTexels.get().texels);
}

// Compiles the program and makes the buffers the first time, putting back the game's GL state they bind over
bool PostFxOGL::CanDrawPostFxFalls() {
    if (!mFallProgram.compiled || mFallVao == 0) {
        SavedState saved = SaveState();
        Ready(mFallProgram);
        EnsureFallBuffers();
        RestoreState(saved);
    }
    return mFallProgram.id != 0 && mFallVao != 0;
}

void PostFxOGL::DrawFallBatches(const PostFxFrame& frame, const PostFxFallRun& run) {
    Program& p = mFallProgram;
    const PostFxSettings& s = frame.params->settings;
    SetViewUniforms(p, frame);
    SetShadowUniforms(p, frame);
    SetPointLightUniforms(p, frame);
    BindTexture(kUnitRunningWater, mRunningWater);
    glUniform1f(p.Loc("uClarity"), std::max(s.waterClarity, 1.0f));
    glUniform1f(p.Loc("uReflectivity"), s.waterReflectivity);
    glUniform1f(p.Loc("uMaxOpacity"), s.waterMaxOpacity);
    glUniform1f(p.Loc("uSprayAmount"), PostFxFallMist(*frame.params));
    glUniform1f(p.Loc("uFogOn"), frame.fogMul != 0.0f ? 1.0f : 0.0f);
    glBindVertexArray(mFallVao);
    glBindBuffer(GL_ARRAY_BUFFER, mFallVbo);
    glBufferData(GL_ARRAY_BUFFER, run.vertCount * sizeof(PostFxFallVertex), run.verts, GL_STREAM_DRAW);
    for (size_t i = 0; i < run.batchCount; i++) {
        const PostFxFallBatch& batch = run.batches[i];
        const bool fountain = IsFountain(batch.kind);
        const int split = fountain ? kFountainMeshSplit : kFallMeshSplit;
        glDepthMask(batch.kind == PostFxFallKind::Spill ? GL_TRUE : GL_FALSE);
        glUniform1i(p.Loc("uMeshSplit"), split);
        glUniform1f(p.Loc("uFountain"), fountain ? 1.0f : 0.0f);
        glUniform1f(p.Loc("uWhiteWater"),
                    PostFxFallChurn(*frame.params, false) * (fountain ? kFountainStrength : 1.0f));
        glUniform1f(p.Loc("uStirred"), StirredShare(batch.kind));
        glUniform1f(p.Loc("uFallTime"), batch.kind == PostFxFallKind::Jet ? -mFallClock : mFallClock);
        PointAtTriangles(batch);
        // A tall fall's spray hangs around its sheet in layers, the outermost last
        const int layers =
            batch.kind != PostFxFallKind::Sheet || PostFxFallMist(*frame.params) <= 0.0f ? 0 : kSprayLayers;
        for (int layer = 0; layer <= layers; layer++) {
            glUniform1f(p.Loc("uSprayLayer"), (float)layer);
            // The mesh's first rows make up a coarser one
            glDrawElementsInstanced(GL_TRIANGLES, 3 * split * split, GL_UNSIGNED_SHORT, nullptr,
                                    (GLsizei)(batch.vertCount / 3));
        }
    }
}

// What stands behind the falls. Clear sheets bend all of it, so it is copied as drawn so far. Fountains blend with it
// instead and need only the opaque world, which the lighting leaves behind.
bool PostFxOGL::BindBehindFalls(const FramebufferOGL& target, const PostFxFallRun& run) {
    const bool onlyFountains = std::all_of(run.batches, run.batches + run.batchCount,
                                           [](const PostFxFallBatch& batch) { return IsFountain(batch.kind); });
    const bool lit = onlyFountains && mKeptValid;
    if (!lit && !CopyWaterBehind(target)) {
        return false;
    }
    BindTexture(kUnitScene, lit ? mLit.Color().id : mWaterBehind.Color().id);
    BindTexture(kUnitOpaqueDepth, lit ? mOpaqueScene.depth.id : mWaterBehind.depth.id);
    return true;
}

// Blended over what the game drew so far, depth tested but writing none, as the game draws its own, but for spills
void PostFxOGL::DrawPostFxFalls(int fbId, const PostFxFrame& frame, const PostFxFallRun& run) {
    FramebufferOGL* target = Framebuffer(fbId);
    if (target == nullptr || frame.params == nullptr || run.vertCount == 0 ||
        frame.params->settings.fallStrength <= 0.0f ||
        PostFxOutOfView(frame, run.verts->world, sizeof(PostFxFallVertex) / sizeof(float), run.vertCount)) {
        return;
    }
    SavedState saved = SaveState();
    mDevTools->BeginPass(PostFxDevTools::kFallPass);
    if (CanDrawPostFxFalls() && BindBehindFalls(*target, run)) {
        SetPassState();
        glBindFramebuffer(GL_FRAMEBUFFER, target->fbo);
        glViewport(frame.viewport[0], frame.viewport[1], frame.viewport[2], frame.viewport[3]);
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LEQUAL);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        ColorMasks masks = SaveColorMasks();
        glColorMaski(0, GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE);
        // The sheet writes no depth, so what is measured to the front of the world later finds it here, and what
        // is laid over the opaque world later finds how much of that still shows
        glColorMaski(kTranslucentDepthBuffer, GL_TRUE, GL_TRUE, GL_FALSE, GL_FALSE);
        DrawFallBatches(frame, run);
        RestoreColorMasks(masks);
    }
    mDevTools->EndPass(PostFxDevTools::kFallPass);
    RestoreState(saved);
    KeepTranslucentDepthBlend(); // As after the water
}

// Thickest under the tallest falls, at half resolution into mFallMist, which the world pass lays over its image
// fog: the half resolution fog the world is seen through, 0 for none
void PostFxOGL::DrawFallMist(const PostFxFrame& frame, const FallImpacts& impacts, GLuint fog) {
    Program& p = mFallMistProgram;
    float sizes[kPostFxMaxFallImpacts], shares[kPostFxMaxFallImpacts];
    for (int i = 0; i < impacts.count; i++) {
        const PostFxFallImpact& impact = *impacts.nearest[i];
        const float distance = PostFxDistanceToImpact(impact, frame.eye);
        sizes[i] = PuffSize(impact);
        const float reach = MistReach(impact);
        shares[i] = PostFxFallMist(*frame.params) * (impact.round > 0.0f ? kFountainStrength : 1.0f) *
                    std::sqrt(std::min(impact.drop / kFullMistDrop, 1.0f)) *
                    std::clamp(ImpactWidth(impact) / kFullMistWidth, 0.3f, 1.0f) *
                    std::clamp((reach - distance) / (reach * 0.25f), 0.0f, 1.0f);
    }
    BindTexture(kUnitDepth, mWorldScene.depth.id);
    BindTexture(kUnitFrontDepth, FrontDepth());
    BindTexture(kUnitFog, fog);
    SetViewUniforms(p, frame);
    SetShadowUniforms(p, frame);
    SetPointLightUniforms(p, frame);
    SetImpactUniforms(p, impacts);
    glUniform1f(p.Loc("uAirOn"), fog != 0 ? 1.0f : 0.0f);
    glUniform1fv(p.Loc("uPuffSize"), impacts.count, sizes);
    glUniform1fv(p.Loc("uImpactShare"), impacts.count, shares);
    glUniform1f(p.Loc("uFogOn"), frame.fogMul != 0.0f ? 1.0f : 0.0f);
    BindFullscreen(mFallMist.fbo, mFallMist.Color().width, mFallMist.Color().height);
    const GLfloat none[4] = {};
    glClearBufferfv(GL_COLOR, 0, none);
    glViewport(frame.viewport[0] / 2, frame.viewport[1] / 2, (frame.viewport[2] + 1) / 2, (frame.viewport[3] + 1) / 2);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glUniform2f(p.Loc("uMistWind"), mWind.dir[0] * mWind.strength * kMistWind,
                mWind.dir[2] * mWind.strength * kMistWind);
    glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, impacts.count * kFallAllPuffs);
    glDisable(GL_BLEND);
}

} // namespace Fast

#endif
