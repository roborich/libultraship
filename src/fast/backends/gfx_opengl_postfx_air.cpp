#ifdef ENABLE_OPENGL

#include "fast/backends/gfx_opengl_postfx.h"
#include "gfx_opengl_postfx_devtools.h"
#include "gfx_opengl_postfx_internal.h"

#include <cmath>
#include <string>

// The air map: how the air moves around the camera, which the plants bend with and the mist drifts in

namespace Fast {

const char* WindShaderDefines() {
    static const std::string defines = "#define WIND_DIR " + GlslVec(kPostFxWindDir) + "\n#define WIND_GUST " +
                                       GlslVec(kPostFxWindGust) + "\n#define WIND_FLUTTER " +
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
// its mist all move with the same air, and with Link's stirring of it
void PostFxOGL::StepAir(const PostFxFrame& frame, bool wanted) {
    mAirTime = Seconds();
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

void PostFxOGL::DrawAirMap(const PostFxFrame& frame) {
    EnsureTarget(mAirMap, kAirMapSize, kAirMapSize, { GL_RGBA16F }, false);
    if (!mAirMap.complete) {
        return;
    }
    glBindTexture(GL_TEXTURE_2D, mAirMap.Color().id);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    MapRectAround(frame.eye, kAirRange, kAirMapSize, mAirMapRect);
    Program& p = mAirMapProgram;
    glUseProgram(p.id);
    glUniform4fv(p.Loc("uAirRect"), 1, mAirMapRect);
    glUniform1f(p.Loc("uAirTime"), mAirTime);
    DrawFullscreen(mAirMap.fbo, kAirMapSize, kAirMapSize);
}

// For a program that reads the air (kAirRead). Without a map the air is still: nothing bends and nothing is carried
// on past the steady wind.
void PostFxOGL::SetAirUniforms(Program& p) {
    BindTexture(kUnitAirMap, mAirMap.Color().id);
    glUniform4fv(p.Loc("uAirRect"), 1, mAirMapRect);
    const float drift = kPostFxWindSpeed * mAirTime;
    glUniform2f(p.Loc("uAirDrift"), kPostFxWindDir[0] * drift, kPostFxWindDir[2] * drift);
    SetStirUniforms(p);
}

} // namespace Fast

#endif
