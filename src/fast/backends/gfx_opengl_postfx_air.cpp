#ifdef ENABLE_OPENGL

#include "fast/backends/gfx_opengl_postfx.h"
#include "gfx_opengl_postfx_devtools.h"
#include "gfx_opengl_postfx_internal.h"

#include <algorithm>
#include <cmath>
#include <string>

// The air map: how the air moves around the camera, which the plants bend with and the ground cover drifts in

namespace Fast {

namespace {

// Seconds the fog moves on at most in a frame, so that after a hitch or a pause it picks up where it was
constexpr float kMaxFogStep = 0.25f;

} // namespace

const char* WindShaderDefines() {
    static const std::string defines = "#define WIND_GUST " + GlslVec(kPostFxWindGust) + "\n#define WIND_FLUTTER " +
                                       GlslVec(kPostFxWindFlutter) + "\n#define WIND_SPEED " +
                                       std::to_string(kPostFxWindSpeed) + "\n";
    return defines.c_str();
}

// A map of size texels a side reaching range from the eye, on whole texels of the world so that what it holds stays put
// as the camera moves: world x and z of its corner, world units a texel, 1 / its size in world units
void MapRectAround(const float eye[3], float range, int size, float rect[4]) {
    const float texel = 2.0f * range / size;
    rect[0] = (std::floor(eye[0] / texel) - size / 2) * texel;
    rect[1] = (std::floor(eye[2] / texel) - size / 2) * texel;
    rect[2] = texel;
    rect[3] = 1.0f / (size * texel);
}

// The air steps once a world, at the end of it, for the next one: its plants, on the GPU and the CPU (PostFxTime), and
// its ground cover all move with the same air, and with Link's stirring of it
void PostFxOGL::StepAir(const PostFxFrame& frame, bool wanted) {
    float now = Seconds();
    float dt = std::clamp(now - mAirTime, 0.0f, kMaxFogStep);
    const PostFxParams& params = *frame.params;
    StepPostFxWind(mWind, params.windDir, params.windStrength, dt);
    StepFogMotion(params.settings, dt);
    mAirTime = now;
    if (!wanted) {
        StepStir(frame, false);
        return;
    }
    SavedState saved = SaveState();
    mDevTools->BeginPass(PostFxDevTools::kAirPass);
    EnsureQuad();
    SetPassState();
    if (Ready(mAirMapProgram)) {
        DrawAirMap(frame);
    }
    StepStir(frame, true);
    mDevTools->EndPass(PostFxDevTools::kAirPass);
    RestoreState(saved);
}

// The steady wind carries the fog on, and its shapes change, each as fast as its slider says. Both go on from where
// they were, so that moving a slider changes how fast they go without jumping.
void PostFxOGL::StepFogMotion(const PostFxSettings& s, float dt) {
    float drift = kFogSteadyWind * std::max(s.fogDrift, 0.0f) * mWind.strength * dt;
    mFogDrifted[0] += mWind.dir[0] * drift;
    mFogDrifted[1] += mWind.dir[2] * drift;
    mFogBoiled += std::max(s.fogSway, 0.0f) * dt;
}

void PostFxOGL::DrawAirMap(const PostFxFrame& frame) {
    EnsureTarget(mAirMap, kAirMapSize, kAirMapSize, { GL_RGBA16F }, false);
    if (!mAirMap.complete) {
        return;
    }
    MapRectAround(frame.eye, kAirRange, kAirMapSize, mAirMapRect);
    Program& p = mAirMapProgram;
    glUseProgram(p.id);
    glUniform4fv(p.Loc("uAirRect"), 1, mAirMapRect);
    SetWindUniforms(p);
    glUniform2f(p.Loc("uGustPhase"), mWind.gustPhase, mWind.flutterPhase);
    glUniform2fv(p.Loc("uFlutterDir"), 1, mWind.flutterDir);
    DrawFullscreen(mAirMap.fbo, kAirMapSize, kAirMapSize);
}

// For a program that reads the air (kAirRead). Without a map the air is still: nothing bends and nothing is carried.
void PostFxOGL::SetAirUniforms(Program& p) {
    BindTexture(kUnitAirMap, mAirMap.Color().id);
    glUniform4fv(p.Loc("uAirRect"), 1, mAirMapRect);
    SetWindUniforms(p);
    SetStirUniforms(p);
}

// The way the wind blows and how hard
void PostFxOGL::SetWindUniforms(Program& p) {
    glUniform3fv(p.Loc("uWindDir"), 1, mWind.dir);
    glUniform1f(p.Loc("uWindStrength"), mWind.strength);
}

} // namespace Fast

#endif
