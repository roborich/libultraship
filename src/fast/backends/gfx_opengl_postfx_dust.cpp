#ifdef ENABLE_OPENGL

#include "fast/backends/gfx_opengl_postfx.h"
#include "gfx_opengl_postfx_internal.h"
#include "gfx_opengl_postfx_shaders.h"
#include "gfx_opengl_postfx_dust_shaders.h"
#include "gfx_opengl_postfx_windows_shaders.h"

#include <algorithm>
#include <string>

// Dust floating indoors, which shows where windows and local lights light it

namespace Fast {

namespace {

// Cells along each side of the grid of motes around the eye (kDustVs)
constexpr int kDustGrid = 30;

} // namespace

// Its vertex shader lights it
const char* DustVs() {
    static const std::string source = std::string(PostFxShaders::kNoise) + PostFxShaders::kPreludeCore +
                                      PostFxShaders::kPreludeLights + PostFxShaders::kPreludeWindows +
                                      PostFxShaders::kDustVs;
    return source.c_str();
}

const char* DustFs() {
    static const std::string source = std::string(PostFxShaders::kThroughAir) + PostFxShaders::kDustFs;
    return source.c_str();
}

const char* DustShaderDefines() {
    static const std::string defines =
        std::string(WindowShaderDefines()) + "#define DUST_GRID " + std::to_string(kDustGrid) + "\n";
    return defines.c_str();
}

// Lays the dust over an image and returns the texture that then holds both, as DrawSnow does. fog: the air it
// floats in, 0 for none.
GLuint PostFxOGL::DrawDust(const PostFxFrame& frame, GLuint image, GLuint fog) {
    const PostFxSettings& s = frame.params->settings;
    CopyToPing(image);
    Program& p = mDustProgram;
    BindTexture(kUnitFrontDepth, FrontDepth());
    BindTexture(kUnitFog, fog);
    SetViewUniforms(p, frame);
    SetPointLightUniforms(p, frame);
    SetWindowUniforms(p, s.windowShaftStrength);
    glUniform2fv(p.Loc("uJitter"), 1, frame.jitter);
    glUniform2f(p.Loc("uViewportSize"), (float)frame.viewport[2], (float)frame.viewport[3]);
    glUniform1f(p.Loc("uAirOn"), fog != 0 ? 1.0f : 0.0f);
    glUniform1f(p.Loc("uDust"), std::clamp(s.dustAmount, 0.0f, 1.0f));
    glUniform1f(p.Loc("uDustSize"), std::max(s.dustSize, 0.1f));
    glUniform1f(p.Loc("uDustBrightness"), s.dustBrightness);
    BindFullscreen(mPingA.fbo, mWidth, mHeight);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);
    glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, kDustGrid * kDustGrid * kDustGrid);
    glDisable(GL_BLEND);
    return mPingA.Color().id;
}

} // namespace Fast

#endif
