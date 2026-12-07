#ifdef ENABLE_OPENGL

#include "fast/backends/gfx_opengl_postfx.h"
#include "gfx_opengl_postfx_internal.h"

#include <algorithm>
#include <array>
#include <cmath>

// The stir map: the air around Link, which he pushes as he moves and sweeps with his blade, so that the mist, the
// ground cover and the plants around him follow it (see kStirAdvectFs)

namespace Fast {

namespace {

// Seconds it steps at most, so that after a hitch or a pause it picks up where it was
constexpr float kMaxStirStep = 1.0f / 20.0f;
// Passes of two Jacobi steps each, going on from the last frame's pressure. Passes cost the driver more than the GPU.
constexpr int kPressurePasses = 2;
static_assert(kPressurePasses % 2 == 0, "The pressure ends in mStirPressure[0], where the next frame goes on from");
// Slower than this, Link stirs nothing; this long after he last stirred it, the air has settled and stops stepping.
// Long enough for the slowest of it, the churn (CHURN_LIFE), to fade past showing in the cover, so stopping can't pop.
constexpr float kStillSpeed = 5.0f;
constexpr float kSettleSeconds = 20.0f;
// Link running, world units a second: his feet stir the cover all the way up
constexpr float kRunSpeed = 120.0f;
// Height of his feet over his floor at which he pushes the air at the ground by e less
constexpr float kBodyReach = 40.0f;

// Targets read their first color between texels and the rest at them; churn is read between them too. Changing how a
// texture is read can stall the driver, so it is only set on new textures.
void ReadSmoothly(GLuint texture) {
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
}

} // namespace

// Steps once a world, with the air map, on the air's clock. Off, with Link gone, or long after he last stirred it, the
// air around him is still.
void PostFxOGL::StepStir(const PostFxFrame& frame, bool wanted) {
    const PostFxParams& params = *frame.params;
    const PostFxStir& stir = params.stir;
    float dt = std::clamp(mAirTime - mStirTime, 0.0f, kMaxStirStep);
    mStirTime = mAirTime;
    // A new scene starts from still air, even where Link spawns near where he was in the last one
    if (params.floorsVersion != mStirFloorsVersion) {
        mStirFloorsVersion = params.floorsVersion;
        mStirValid = false;
    }
    if (stir.swinging || std::hypot(stir.vel[0], stir.vel[1], stir.vel[2]) > kStillSpeed) {
        mStirredAt = mAirTime;
    }
    bool settled = mAirTime - mStirredAt > kSettleSeconds;
    bool ready = Ready(mStirAdvectProgram) && Ready(mStirPressureProgram) && Ready(mStirProjectProgram);
    if (!wanted || !params.settings.stirAir || stir.radius <= 0.0f || settled || !ready || !EnsureStirTargets()) {
        mStirValid = false;
        return;
    }
    // With nothing from last frame, it starts from still air: last frame's map lies where nothing reads it
    float prevRect[4];
    std::copy(mStirRect, mStirRect + 4, prevRect);
    if (!mStirValid) {
        prevRect[0] = prevRect[1] = 1e9f;
    }
    MapRectAround(stir.pos, kStirRange, kStirMapSize, mStirRect);
    AdvectStir(frame, dt, prevRect);
    SolveStirPressure(prevRect);
    ProjectStir();
    mStirValid = true;
}

bool PostFxOGL::EnsureStirTargets() {
    std::array<Target*, 3> withChurn = { &mStir[0], &mStir[1], &mStirWork };
    bool created = std::any_of(withChurn.begin(), withChurn.end(), [](const Target* t) { return t->fbo == 0; });
    for (Target* t : withChurn) {
        EnsureTarget(*t, kStirMapSize, kStirMapSize, { GL_RGBA16F, GL_R16F }, false);
    }
    for (Target& t : mStirPressure) {
        EnsureTarget(t, kStirMapSize, kStirMapSize, { GL_R16F }, false);
    }
    for (const Target* t : { &mStir[0], &mStir[1], &mStirWork, &mStirPressure[0], &mStirPressure[1] }) {
        if (!t->complete) {
            return false;
        }
    }
    // New targets hold nothing from last frame, even if the air was stirred when they were last released
    if (created) {
        for (const Target* t : withChurn) {
            ReadSmoothly(t->colors[1].id);
        }
        mStirValid = false;
    }
    return true;
}

// Into mStirWork: last frame's air carried along and settled, and pushed by Link
void PostFxOGL::AdvectStir(const PostFxFrame& frame, float dt, const float prevRect[4]) {
    const PostFxStir& stir = frame.params->stir;
    const Target& prev = mStir[mStirCurrent];
    Program& p = mStirAdvectProgram;
    glUseProgram(p.id);
    BindTexture(kUnitStirIn, prev.colors[0].id);
    BindTexture(kUnitStirInChurn, prev.colors[1].id);
    glUniform4fv(p.Loc("uStirRect"), 1, mStirRect);
    glUniform4fv(p.Loc("uStirPrevRect"), 1, prevRect);
    glUniform1f(p.Loc("uStirDt"), dt);
    glUniform1f(p.Loc("uStirStrength"), std::max(frame.params->settings.stirStrength, 0.0f));
    // Up in the air, he hardly stirs the air at the ground
    float reach = std::exp(-std::max(stir.pos[1] - stir.floorY, 0.0f) / kBodyReach);
    glUniform4f(p.Loc("uBody"), stir.pos[0], stir.pos[2], stir.radius, reach);
    glUniform2f(p.Loc("uBodyVel"), stir.vel[0], stir.vel[2]);
    glUniform1f(p.Loc("uBodyChurn"), std::min(std::hypot(stir.vel[0], stir.vel[2]) / kRunSpeed, 1.0f));
    glUniform1f(p.Loc("uBlade"), stir.swinging ? 1.0f : 0.0f);
    glUniform3fv(p.Loc("uBladeFrom"), 2, &stir.bladeFrom[0][0]);
    glUniform3fv(p.Loc("uBladeTo"), 2, &stir.bladeTo[0][0]);
    glUniform1f(p.Loc("uFloorY"), stir.floorY);
    // What he stirs drifts off with the cover
    const PostFxSettings& s = frame.params->settings;
    BindTexture(kUnitAirMap, mAirMap.Color().id);
    glUniform4fv(p.Loc("uAirRect"), 1, mAirMapRect);
    glUniform1f(p.Loc("uAirCarry"), kPostFxWindSpeed * MistSway(s) * kCoverShare);
    float steady = kMistSteadyWind * std::max(s.mistDrift, 0.0f) * kCoverShare;
    glUniform2f(p.Loc("uAirSteady"), kPostFxWindDir[0] * steady, kPostFxWindDir[2] * steady);
    DrawFullscreen(mStirWork.fbo, kStirMapSize, kStirMapSize);
}

// Into mStirPressure[0]: the pressure that keeps the air in mStirWork from piling up or thinning out, going on from
// last frame's, which lay on prevRect
void PostFxOGL::SolveStirPressure(const float prevRect[4]) {
    Program& p = mStirPressureProgram;
    glUseProgram(p.id);
    BindTexture(kUnitStirIn, mStirWork.colors[0].id);
    glUniform4fv(p.Loc("uStirRect"), 1, mStirRect);
    for (int i = 0; i < kPressurePasses; i++) {
        bool fromLastFrame = i == 0;
        int shift[2] = { 0, 0 };
        if (fromLastFrame && mStirValid) {
            shift[0] = (int)std::lround((mStirRect[0] - prevRect[0]) / mStirRect[2]);
            shift[1] = (int)std::lround((mStirRect[1] - prevRect[1]) / mStirRect[2]);
        }
        glUniform2i(p.Loc("uStirPressureShift"), shift[0], shift[1]);
        glUniform1f(p.Loc("uStirFirst"), fromLastFrame && !mStirValid ? 1.0f : 0.0f);
        BindTexture(kUnitStirPressure, mStirPressure[i % 2].Color().id);
        DrawFullscreen(mStirPressure[(i + 1) % 2].fbo, kStirMapSize, kStirMapSize);
    }
}

// Into the other of mStir, which then holds the latest: mStirWork's air pushed back by the pressure
void PostFxOGL::ProjectStir() {
    int next = 1 - mStirCurrent;
    Program& p = mStirProjectProgram;
    glUseProgram(p.id);
    BindTexture(kUnitStirIn, mStirWork.colors[0].id);
    BindTexture(kUnitStirInChurn, mStirWork.colors[1].id);
    BindTexture(kUnitStirPressure, mStirPressure[0].Color().id);
    glUniform4fv(p.Loc("uStirRect"), 1, mStirRect);
    DrawFullscreen(mStir[next].fbo, kStirMapSize, kStirMapSize);
    mStirCurrent = next;
}

// For a program that reads the air (kAirRead)
void PostFxOGL::SetStirUniforms(Program& p) {
    const Target& stir = mStir[mStirCurrent];
    BindTexture(kUnitStirMap, mStirValid ? stir.colors[0].id : 0);
    BindTexture(kUnitStirChurn, mStirValid ? stir.colors[1].id : 0);
    glUniform4fv(p.Loc("uStirRect"), 1, mStirRect);
    glUniform1f(p.Loc("uStirOn"), mStirValid ? 1.0f : 0.0f);
}

} // namespace Fast

#endif
