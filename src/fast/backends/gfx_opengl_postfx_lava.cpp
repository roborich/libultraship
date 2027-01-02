#ifdef ENABLE_OPENGL

#include "fast/backends/gfx_opengl_postfx.h"
#include "gfx_opengl_postfx_internal.h"
#include "gfx_opengl_postfx_shaders.h"
#include "gfx_opengl_postfx_fog_shaders.h"
#include "gfx_opengl_postfx_lava_shaders.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <string>
#include <vector>

// Lava, drawn in place of the game's over the lit opaque world, with the light it throws on everything around it, and
// the hot air and embers over it

namespace Fast {

namespace {

// The most embers in the air at once, over all the pools
constexpr int kEmbers = 260;
// World units over the lava that embers and hot air reach
constexpr float kAirHeight = 420.0f;
// What the lava lights the world with
constexpr float kLavaLightColor[3] = { 1.0f, 0.47f, 0.17f };
constexpr float kLavaLightStrength = 2.0f;
// Its light swells and fades by this share of itself, as the lava stirs
constexpr float kLavaFlicker = 0.06f;

GLuint MakeMapTexture(GLenum target) {
    GLuint id = 0;
    glGenTextures(1, &id);
    glBindTexture(target, id);
    glTexParameteri(target, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(target, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(target, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(target, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    if (target == GL_TEXTURE_3D) {
        glTexParameteri(target, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
    }
    return id;
}

// The air over the pools that embers and the shimmer of the heat show in
PostFxBounds AirBounds(const PostFxLavaMap& map) {
    const float top = map.y + kAirHeight * map.facing;
    return { { map.shoreRect[0], std::min(map.y, top), map.shoreRect[1] },
             { map.shoreRect[0] + 1.0f / map.shoreRect[2], std::max(map.y, top),
               map.shoreRect[1] + 1.0f / map.shoreRect[3] } };
}

PostFxBounds LightBounds(const PostFxLavaMap& map) {
    PostFxBounds b;
    std::copy(map.lightMin, map.lightMin + 3, b.min);
    std::copy(map.lightMax, map.lightMax + 3, b.max);
    return b;
}

} // namespace

const char* LavaFs() {
    static const std::string source = std::string(PostFxShaders::kLatticeNoise) + PostFxShaders::kLavaLight +
                                      PostFxShaders::kLavaShore + PostFxShaders::kLavaFs;
    return source.c_str();
}

const char* ShimmerFinalFs() {
    static const std::string source = std::string("#define HEAT_SHIMMER 1\n") + PostFxShaders::kLatticeNoise +
                                      PostFxShaders::kLavaShore + PostFxShaders::kLavaShimmer + FlameShimmer() +
                                      PostFxShaders::kFinalFs;
    return source.c_str();
}

const char* LavaEmbersVs() {
    static const std::string source = std::string(PostFxShaders::kNoise) + PostFxShaders::kPreludeCore +
                                      PostFxShaders::kLavaShore + PostFxShaders::kLavaEmbersVs;
    return source.c_str();
}

const char* LavaEmbersFs() {
    static const std::string source = std::string(PostFxShaders::kThroughAir) + PostFxShaders::kLavaEmbersFs;
    return source.c_str();
}

const char* LavaShaderDefines() {
    static const std::string defines = "#define LAVA_EMBERS " + std::to_string(kEmbers) + "\n#define LAVA_CELLS " +
                                       std::to_string(PostFxLavaPattern::kCells) + "\n#define LAVA_CHIPS " +
                                       std::to_string(PostFxLavaPattern::kChips) + "\n#define LAVA_CHIP_TEXELS " +
                                       std::to_string(PostFxLavaPattern::kChipTexels) + "\n";
    return defines.c_str();
}

const char* FogFs() {
    static const std::string source = std::string(PostFxShaders::kLavaLight) + PostFxShaders::kFogFs;
    return source.c_str();
}

// Made on a thread of its own when other rooms load or Lava Light Range changes, so that nothing waits on it
void PostFxOGL::UpdateLavaMap(const PostFxFrame& frame) {
    const PostFxParams& params = *frame.params;
    if (!PostFxWantsLava(params)) {
        mLavaShown = mLavaAirShown = false;
        return;
    }
    if (mLavaMaking.valid() && mLavaMaking.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        LavaMade made = mLavaMaking.get();
        UploadLavaMap(std::move(made.map), made.pattern);
    }
    const float range = params.settings.lavaRange;
    const bool current = mLavaMade && mLavaVersion == params.lavaVersion && mLavaRange == range;
    if (!current && !mLavaMaking.valid()) {
        mLavaMade = true;
        mLavaVersion = params.lavaVersion;
        mLavaRange = range;
        std::vector<float> tris(params.lavaTris, params.lavaTris + (size_t)params.numLavaTris * 9);
        mLavaMaking = std::async(std::launch::async,
                                 [tris = std::move(tris), facing = params.lavaFacing, range, first = mLavaCells == 0] {
                                     return LavaMade{ BuildPostFxLavaMap(tris, facing, range),
                                                      first ? BuildPostFxLavaPattern() : PostFxLavaPattern{} };
                                 });
    }
    // The map of another room's lava would show it where there is none
    const bool ready = mLavaShore != 0 && mLavaMapVersion == params.lavaVersion;
    mLavaShown = ready && PostFxBoxVisible(&frame.viewProj[0][0], LightBounds(mLavaMap), false);
    mLavaAirShown = mLavaShown && PostFxBoxVisible(&frame.viewProj[0][0], AirBounds(mLavaMap), false);
}

// With the first map, from the same thread's work
void PostFxOGL::UploadLavaPattern(const PostFxLavaPattern& pattern) {
    mLavaCells = MakeMapTexture(GL_TEXTURE_2D);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, PostFxLavaPattern::kCells, PostFxLavaPattern::kCells, 0, GL_RGBA,
                 GL_FLOAT, pattern.cells.data());
    mLavaChips = MakeMapTexture(GL_TEXTURE_2D);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, PostFxLavaPattern::kChipTexels, PostFxLavaPattern::kChipTexels, 0, GL_RED,
                 GL_UNSIGNED_BYTE, pattern.chips.data());
    glGenerateMipmap(GL_TEXTURE_2D);
}

void PostFxOGL::UploadLavaMap(PostFxLavaMap map, const PostFxLavaPattern& pattern) {
    SavedState saved = SaveState();
    glActiveTexture(GL_TEXTURE0 + kUnitLavaShore);
    if (mLavaShore == 0) {
        mLavaShore = MakeMapTexture(GL_TEXTURE_2D);
        mLavaLight = MakeMapTexture(GL_TEXTURE_3D);
        UploadLavaPattern(pattern);
    }
    glBindTexture(GL_TEXTURE_2D, mLavaShore);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R16F, map.shoreWidth, map.shoreHeight, 0, GL_RED, GL_FLOAT, map.shore.data());
    glBindTexture(GL_TEXTURE_3D, mLavaLight);
    glTexImage3D(GL_TEXTURE_3D, 0, GL_RGBA16F, PostFxLavaMap::kLightWidth, PostFxLavaMap::kLightHeight,
                 PostFxLavaMap::kLightWidth, 0, GL_RGBA, GL_FLOAT, map.light.data());
    glBindTexture(GL_TEXTURE_3D, 0);
    map.shore = {};
    map.light = {};
    mLavaMap = std::move(map);
    mLavaMapVersion = mLavaVersion;
    RestoreState(saved);
}

// The light the lava throws (kLavaLight). gain: how much it stands out where it lands.
void PostFxOGL::SetLavaLightUniforms(Program& p, const PostFxFrame& frame, float gain) {
    const float strength = mLavaShown ? std::max(frame.params->settings.lavaLight, 0.0f) * kLavaLightStrength : 0.0f;
    const float swell = 1.0f + kLavaFlicker * (std::sin(mLavaClock * 1.3f) + 0.6f * std::sin(mLavaClock * 2.9f + 1.0f));
    const float light = strength * swell * gain;
    glUniform3f(p.Loc("uLavaLight"), kLavaLightColor[0] * light, kLavaLightColor[1] * light,
                kLavaLightColor[2] * light);
    const PostFxBounds b = LightBounds(mLavaMap);
    glUniform3fv(p.Loc("uLavaLightMin"), 1, b.min);
    auto scale = [&](int axis) { return 1.0f / std::max(b.max[axis] - b.min[axis], 1.0f); };
    glUniform3f(p.Loc("uLavaLightSize"), scale(0), scale(1), scale(2));
    glActiveTexture(GL_TEXTURE0 + kUnitLavaLight);
    glBindTexture(GL_TEXTURE_3D, mLavaLight);
}

// Where the lava lies (kLavaShore)
void PostFxOGL::SetLavaShoreUniforms(Program& p, const PostFxFrame& frame) {
    BindTexture(kUnitLavaShore, mLavaShore);
    glUniform4fv(p.Loc("uLavaShoreRect"), 1, mLavaMap.shoreRect);
    glUniform1f(p.Loc("uLavaY"), mLavaMap.y);
    glUniform1f(p.Loc("uLavaFacing"), mLavaMap.facing);
    glUniform1f(p.Loc("uLavaTime"), mLavaClock);
    glUniform1f(p.Loc("uLavaGlow"), std::max(frame.params->settings.lavaGlow, 0.0f));
}

// Over the lit opaque world in fbo. terms: the smoothed lighting terms, for the ambient occlusion.
void PostFxOGL::DrawLava(GLuint fbo, int width, int height, const PostFxFrame& frame, const Target& terms) {
    const PostFxSettings& s = frame.params->settings;
    Program& p = mLavaProgram;
    BindTexture(kUnitScene, mOpaqueScene.Color().id);
    BindTexture(kUnitDepth, mOpaqueScene.depth.id);
    BindTexture(kUnitBounce, terms.colors[1].id);
    BindTexture(kUnitNoise, mNoise.id);
    BindTexture(kUnitLavaCells, mLavaCells);
    BindTexture(kUnitLavaChips, mLavaChips);
    SetViewUniforms(p, frame);
    SetGBufferUniforms(p, frame);
    SetLavaLightUniforms(p, frame, PointGain(*frame.params));
    SetLavaShoreUniforms(p, frame);
    glUniform1f(p.Loc("uAoStrength"), PostFxWantsAo(s) ? s.aoStrength : 0.0f);
    glUniform1f(p.Loc("uLavaCrust"), std::clamp(s.lavaCrust, 0.0f, 1.0f));
    BlendFullscreen(fbo, width, height, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
}

// Lays the embers over an image and returns the texture that then holds both, as DrawSnow does. fog: the air they
// float in, 0 for none.
GLuint PostFxOGL::DrawEmbers(const PostFxFrame& frame, GLuint image, GLuint fog) {
    CopyToPing(image);
    Program& p = mLavaEmbersProgram;
    BindTexture(kUnitFrontDepth, FrontDepth());
    BindTexture(kUnitFog, fog);
    SetViewUniforms(p, frame);
    SetLavaShoreUniforms(p, frame);
    glUniform2fv(p.Loc("uJitter"), 1, frame.jitter);
    glUniform2f(p.Loc("uViewportSize"), (float)frame.viewport[2], (float)frame.viewport[3]);
    glUniform1f(p.Loc("uAirOn"), fog != 0 ? 1.0f : 0.0f);
    glUniform1f(p.Loc("uLavaEmbers"), std::clamp(frame.params->settings.lavaEmbers, 0.0f, 1.0f));
    BindFullscreen(mPingA.fbo, mWidth, mHeight);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);
    glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, kEmbers);
    glDisable(GL_BLEND);
    return mPingA.Color().id;
}

// The shimmer of the hot air, which the final pass reads the image through: a pass of its own would cost far more in
// copying the screen than it does to work out
void PostFxOGL::SetShimmerUniforms(Program& p, const PostFxFrame& frame) {
    BindTexture(kUnitFrontDepth, FrontDepth());
    BindTexture(kUnitNoise, mNoise.id);
    SetLavaShoreUniforms(p, frame);
    glUniform1f(p.Loc("uLavaShimmer"), mLavaAirShown ? frame.params->settings.lavaShimmer : 0.0f);
    SetFlameHeatUniforms(p, frame);
}

} // namespace Fast

#endif
