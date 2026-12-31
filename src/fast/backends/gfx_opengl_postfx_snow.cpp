#ifdef ENABLE_OPENGL

#include "fast/backends/gfx_opengl_postfx.h"
#include "gfx_opengl_postfx_internal.h"
#include "gfx_opengl_postfx_shaders.h"
#include "gfx_opengl_postfx_air_shaders.h"
#include "gfx_opengl_postfx_snow_shaders.h"

#include <algorithm>
#include <cmath>
#include <string>

// Falling snow, drawn in place of the game's

namespace Fast {

namespace {

// Cells along each side of each of the grids of flakes around the eye (kSnowVs), and how many grids there are
constexpr int kSnowGrid = 30;
constexpr int kSnowLayers = 3;
// World units a second snow falls at Snow Fall Speed 1, and the usual wind blows it along at Snow Wind 1. The gusts
// that bend the plants carry it this many times as far as they do the air on top of that.
constexpr float kSnowFall = 55.0f;
constexpr float kSnowSteadyWind = kPostFxWindSpeed * 0.7f;
constexpr float kSnowGusts = 0.5f;
// How far eddies turn flakes from the usual way down, as a share of how fast they fall, and gusts on top of that, of
// how fast the steady wind blows
constexpr float kSnowEddies = 0.4f;
constexpr float kSnowTurned = 1.3f;
constexpr float kGoldenAngle = 2.39996f;
// Seconds it moves on at most in a frame, so that after a hitch or a pause it picks up where it was
constexpr float kMaxSnowStep = 0.1f;

} // namespace

const char* SnowVs() {
    static const std::string source = std::string(PostFxShaders::kAirRead) + PostFxShaders::kSnowVs;
    return source.c_str();
}

const char* SnowFs() {
    static const std::string source = std::string(PostFxShaders::kThroughAir) + PostFxShaders::kSnowFs;
    return source.c_str();
}

const char* SnowShaderDefines() {
    static const std::string defines = std::string(WindShaderDefines()) + "#define SNOW_GRID " +
                                       std::to_string(kSnowGrid) + "\n#define SNOW_WAYS " +
                                       std::to_string(PostFxOGL::kSnowWays) + "\n";
    return defines.c_str();
}

// How fast it falls and the steady wind blows it along, world units a second
void PostFxOGL::SnowSpeed(const PostFxSettings& s, float speed[3]) const {
    float wind = kSnowSteadyWind * std::max(s.snowWind, 0.0f) * mWind.strength;
    speed[0] = mWind.dir[0] * wind;
    speed[1] = -kSnowFall * std::max(s.snowFallSpeed, 0.0f);
    speed[2] = mWind.dir[2] * wind;
}

// One of the ways flakes come down to where they are: first the way the steady wind blows them, then ways that gusts
// and eddies turn them, all around that one and farther from it the harder it blows
void PostFxOGL::SnowWay(const PostFxSettings& s, int way, float speed[3]) const {
    SnowSpeed(s, speed);
    if (way > 0) {
        float turned = -speed[1] * kSnowEddies + std::hypot(speed[0], speed[2]) * kSnowTurned;
        turned *= std::sqrt((float)way / (float)(kSnowWays - 1));
        float angle = (float)way * kGoldenAngle;
        speed[0] += std::cos(angle) * turned;
        speed[2] += std::sin(angle) * turned;
    }
}

// Snow falls and blows on from where it was, so that a change in the wind or the settings turns it without a jump
void PostFxOGL::StepSnow(const PostFxSettings& s) {
    float dt = std::clamp(mTime - mSnowTime, 0.0f, kMaxSnowStep);
    mSnowTime = mTime;
    SnowSpeed(s, mSnowSpeed);
    for (int i = 0; i < 3; i++) {
        mSnowMoved[i] += mSnowSpeed[i] * dt;
    }
}

// Lays the snow over an image and returns the texture that then holds both, which is always mPingA's: TAA goes on from
// its own image next frame, which must not have the snow in it. fog: the air it falls in, 0 for none.
GLuint PostFxOGL::DrawSnow(const PostFxFrame& frame, float amount, GLuint image, GLuint fog) {
    if (image != mPingA.Color().id) {
        glUseProgram(mCopyProgram.id);
        BindTexture(kUnitScene, image);
        DrawFullscreen(mPingA.fbo, mWidth, mHeight);
    }
    const PostFxSettings& s = frame.params->settings;
    StepSnow(s);
    Program& p = mSnowProgram;
    BindTexture(kUnitFrontDepth, FrontDepth());
    BindTexture(kUnitFog, fog);
    SetViewUniforms(p, frame);
    SetAirUniforms(p);
    SetShadowUniforms(p, frame);
    SetSnowWayUniforms(p);
    glUniform2fv(p.Loc("uJitter"), 1, frame.jitter);
    glUniform2f(p.Loc("uViewportSize"), (float)frame.viewport[2], (float)frame.viewport[3]);
    glUniform1f(p.Loc("uAirOn"), fog != 0 ? 1.0f : 0.0f);
    glUniform1f(p.Loc("uFogOn"), frame.fogMul != 0.0f ? 1.0f : 0.0f);
    glUniform1f(p.Loc("uSnow"), amount);
    glUniform1f(p.Loc("uSnowSize"), std::max(s.snowSize, 0.1f));
    glUniform1f(p.Loc("uSnowFlurry"), std::max(s.snowFlurry, 0.0f));
    glUniform1f(p.Loc("uSnowGusts"), kSnowGusts * std::max(s.snowWind, 0.0f));
    glUniform3fv(p.Loc("uSnowMoved"), 1, mSnowMoved);
    glUniform3fv(p.Loc("uSnowSpeed"), 1, mSnowSpeed);
    BindFullscreen(mPingA.fbo, mWidth, mHeight);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, kSnowGrid * kSnowGrid * kSnowGrid * kSnowLayers);
    glDisable(GL_BLEND);
    return mPingA.Color().id;
}

} // namespace Fast

#endif
