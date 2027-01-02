#ifdef ENABLE_OPENGL

#include "fast/backends/gfx_opengl_postfx.h"
#include "fast/lus_gbi.h"
#include "gfx_opengl_postfx_devtools.h"
#include "gfx_opengl_postfx_internal.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

// The game's water surfaces, drawn by post-fx in their place: see gfx_opengl_postfx_water_shaders.h

namespace Fast {

namespace {

// The water shader's combiner inputs (its CC_ codes)
enum CombinerInput : int {
    kInZero,
    kInOne,
    kInCombined,
    kInTex0,
    kInTex1,
    kInPrim,
    kInShade,
    kInEnv,
    kInCombinedAlpha,
    kInTex0Alpha,
    kInTex1Alpha,
    kInPrimAlpha,
    kInShadeAlpha,
    kInEnvAlpha,
    kInLod,
    kInPrimLod,
    kInNoise,
};

// The game's combine mode as the water shader reads it: each cycle's a, b, c and d for color, then for alpha
struct WaterCombiner {
    int color[2][4];
    int alpha[2][4];
};

// What a color input selects, by its slot (a, b, c, d), as on the RDP. The chroma key and convert inputs some slots
// hold read as zero, which no water uses.
int ColorInput(int slot, uint32_t value) {
    switch (value) {
        case G_CCMUX_COMBINED:
            return kInCombined;
        case G_CCMUX_TEXEL0:
            return kInTex0;
        case G_CCMUX_TEXEL1:
            return kInTex1;
        case G_CCMUX_PRIMITIVE:
            return kInPrim;
        case G_CCMUX_SHADE:
            return kInShade;
        case G_CCMUX_ENVIRONMENT:
            return kInEnv;
    }
    if (slot == 0) {
        return value == G_CCMUX_1 ? kInOne : value == G_CCMUX_NOISE ? kInNoise : kInZero;
    }
    if (slot == 3) {
        return value == G_CCMUX_1 ? kInOne : kInZero;
    }
    if (slot == 1) {
        return kInZero;
    }
    switch (value) {
        case G_CCMUX_COMBINED_ALPHA:
            return kInCombinedAlpha;
        case G_CCMUX_TEXEL0_ALPHA:
            return kInTex0Alpha;
        case G_CCMUX_TEXEL1_ALPHA:
            return kInTex1Alpha;
        case G_CCMUX_PRIMITIVE_ALPHA:
            return kInPrimAlpha;
        case G_CCMUX_SHADE_ALPHA:
            return kInShadeAlpha;
        case G_CCMUX_ENV_ALPHA:
            return kInEnvAlpha;
        case G_CCMUX_LOD_FRACTION:
            return kInLod;
        case G_CCMUX_PRIM_LOD_FRAC:
            return kInPrimLod;
    }
    return kInZero;
}

int AlphaInput(int slot, uint32_t value) {
    switch (value) {
        case G_ACMUX_TEXEL0:
            return kInTex0;
        case G_ACMUX_TEXEL1:
            return kInTex1;
        case G_ACMUX_PRIMITIVE:
            return kInPrim;
        case G_ACMUX_SHADE:
            return kInShade;
        case G_ACMUX_ENVIRONMENT:
            return kInEnv;
        case G_ACMUX_0:
            return kInZero;
    }
    // 0 and 6 mean combined and 1 in slots a, b and d, but the LOD fractions in slot c
    if (slot == 2) {
        return value == G_ACMUX_LOD_FRACTION ? kInLod : kInPrimLod;
    }
    return value == G_ACMUX_COMBINED ? kInCombined : kInOne;
}

// Unpacks the interpreter's combine mode as GenerateCC does, with its clamping of out of range inputs, its dropping of
// (a - a) and (x * 0) terms, and its reading of texture 1 as texture 0 in one-cycle mode
WaterCombiner DecodeWaterCombiner(uint64_t mode, bool twoCycle) {
    WaterCombiner wc{};
    for (int i = 0; i < 2; i++) {
        uint32_t rgb[4] = { (uint32_t)(mode >> (i * 28)) & 0xf, (uint32_t)(mode >> (i * 28 + 4)) & 0xf,
                            (uint32_t)(mode >> (i * 28 + 8)) & 0x1f, (uint32_t)(mode >> (i * 28 + 13)) & 7 };
        uint32_t alpha[4];
        for (int j = 0; j < 4; j++) {
            alpha[j] = (uint32_t)(mode >> (i * 28 + 16 + j * 3)) & 7;
        }
        if (rgb[0] >= 8) {
            rgb[0] = G_CCMUX_0;
        }
        if (rgb[1] >= 8) {
            rgb[1] = G_CCMUX_0;
        }
        if (rgb[2] >= 16) {
            rgb[2] = G_CCMUX_0;
        }
        if (rgb[3] == 7) {
            rgb[3] = G_CCMUX_0;
        }
        bool rgbDropped = rgb[0] == rgb[1] || rgb[2] == G_CCMUX_0;
        bool alphaDropped = alpha[0] == alpha[1] || alpha[2] == G_ACMUX_0;
        for (int j = 0; j < 4; j++) {
            wc.color[i][j] = rgbDropped && j < 3 ? kInZero : ColorInput(j, rgb[j]);
            wc.alpha[i][j] = alphaDropped && j < 3 ? kInZero : AlphaInput(j, alpha[j]);
        }
    }
    if (!twoCycle) {
        for (int j = 0; j < 4; j++) {
            int* c = &wc.color[0][j];
            *c = *c == kInTex1 ? kInTex0 : *c == kInTex1Alpha ? kInTex0Alpha : *c;
            int* a = &wc.alpha[0][j];
            *a = *a == kInTex1 ? kInTex0 : *a;
        }
    }
    return wc;
}

// The waves' directions, how many times the longest one's wavenumber each has, and how fast each runs for a wavenumber
// of 1, in radians a second (kWaterFs's uWaveOctaves). The longest runs with the wind, the shorter ones every which
// way, each kOctaveLength as long as the one before.
constexpr int kWaveOctaves = kPostFxWaveOctaves;
constexpr float kWindAngle = 0.6f;     // Radians
constexpr float kWaveGravity = 400.0f; // World units per second squared, which sets how fast waves of each length run
constexpr float kOctaveLength = 0.847f;
constexpr float kPi = 3.14159265f;

std::array<float, kWaveOctaves * 4> WaveOctaves() {
    std::array<float, kWaveOctaves * 4> octaves{};
    float f = 1.0f;
    for (int i = 0; i < kWaveOctaves; i++) {
        float golden = (float)i * 0.618034f;
        float spread = ((golden - std::floor(golden)) * 2.0f - 1.0f) * (0.5f + (kPi - 0.5f) * std::min(i / 8.0f, 1.0f));
        octaves[i * 4 + 0] = std::cos(kWindAngle + spread);
        octaves[i * 4 + 1] = std::sin(kWindAngle + spread);
        octaves[i * 4 + 2] = f;
        octaves[i * 4 + 3] = std::sqrt(kWaveGravity * f);
        f /= kOctaveLength;
    }
    return octaves;
}

// World units of the shortest wave shown in full, from Wave Detail: at 0 only the long swells, at 1 every wave a pixel
// can show
constexpr float kSmoothestWave = 40.0f;
float ShortestWave(float detail) {
    return kSmoothestWave * (1.0f - std::clamp(detail, 0.0f, 1.0f));
}

// The octaves for waves whose longest has wavenumber k: each runs sqrt(k) times as fast
std::array<float, kWaveOctaves * 4> WaveOctavesFor(float k) {
    static const std::array<float, kWaveOctaves* 4> kOctaves = WaveOctaves();
    std::array<float, kWaveOctaves* 4> octaves = kOctaves;
    float speed = std::sqrt(k);
    for (int i = 0; i < kWaveOctaves; i++) {
        octaves[i * 4 + 3] *= speed;
    }
    return octaves;
}

// Seen from below, the circle the world above shows through ends where the view leaves the water at a right angle to
// the surface: at the Underwater Window setting's angle from straight up, from nature's own up to nearly edge-on.
// Bending the view less widens it.
constexpr float kNaturalWindow = 0.8481f; // Radians: asin(1 / 1.33)
constexpr float kWidestWindow = 1.5533f;  // 89 degrees
float WindowIor(float window) {
    return 1.0f / std::sin(kNaturalWindow + (kWidestWindow - kNaturalWindow) * std::clamp(window, 0.0f, 1.0f));
}

// World units of the longest wave on open water. Smaller water has shorter waves, and lower still, so calmer.
constexpr float kLongestWave = 250.0f;
// Of the waves' normalized sum (see kWaterFs), measured over many of them: how far it rises above the water's rest at
// the highest, and the span of nearly all waves from trough to crest, which the Wave Height setting gives
constexpr float kWaveCrest = 0.46f;
constexpr float kWaveSpan = 0.62f;
constexpr float kTwoPi = 6.2831853f;
// Longest step the waves take at once, so a hitch or a pause doesn't jump them
constexpr float kMaxWaveStep = 0.1f;

// Whether any of a run's water lies on one side of the eye. The capture only keeps water above it, which the eye sees
// from the water beneath, while the view under water is drawn.
bool AnyOnSide(const PostFxWaterRun& run, bool aboveEye) {
    return std::any_of(run.batches, run.batches + run.batchCount,
                       [&](const PostFxWaterBatch& b) { return b.aboveEye == aboveEye; });
}

bool HasRapids(const PostFxWaterRun& run) {
    return std::any_of(run.batches, run.batches + run.batchCount,
                       [](const PostFxWaterBatch& b) { return b.material.rapids; });
}

// The height of the water's surface over the eye, if it is under water (as kPreludeWater's EyeWater finds it)
bool EyeWaterY(const PostFxFrame& frame, float& y) {
    const PostFxParams& params = *frame.params;
    for (int i = 0; i < std::clamp(params.numWaterPlanes, 0, POSTFX_MAX_WATER_PLANES); i++) {
        if (PostFxUnderPlane(params.waterPlanes[i], frame.eye)) {
            y = params.waterPlanes[i].y;
            return true;
        }
    }
    return false;
}

// The light the water holds around the specks, which they catch: its own glow, and the sun from above
void SpeckLight(const PostFxParams& params, float out[3]) {
    constexpr float kBrightness = 0.7f;
    constexpr float kSunShare = 0.5f;
    float sun = params.hasSun ? std::max(params.lightDir[1], 0.0f) * kSunShare : 0.0f;
    for (int i = 0; i < 3; i++) {
        out[i] = (params.underwater.color[i] + params.lightColor[i] * sun) * kBrightness;
    }
}

} // namespace

PostFxOGL::ColorMasks PostFxOGL::SaveColorMasks() {
    ColorMasks m{};
    glGetBooleani_v(GL_COLOR_WRITEMASK, 0, m.color);
    glGetBooleani_v(GL_COLOR_WRITEMASK, kTranslucentDepthBuffer, m.translucentDepth);
    return m;
}

void PostFxOGL::RestoreColorMasks(const ColorMasks& m) {
    glColorMaski(0, m.color[0], m.color[1], m.color[2], m.color[3]);
    glColorMaski(kTranslucentDepthBuffer, m.translucentDepth[0], m.translucentDepth[1], m.translucentDepth[2],
                 m.translucentDepth[3]);
}

// Blends over what the game drew so far, tested against its depth but writing none. writesShown: also to the
// translucent depth target's g, how much of what lies behind still shows. Returns the masks to put back.
PostFxOGL::ColorMasks PostFxOGL::BeginBlendedDraw(const FramebufferOGL& target, const PostFxFrame& frame,
                                                  GLenum sourceFactor, bool writesShown) {
    SetPassState();
    glBindFramebuffer(GL_FRAMEBUFFER, target.fbo);
    glViewport(frame.viewport[0], frame.viewport[1], frame.viewport[2], frame.viewport[3]);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glDepthMask(GL_FALSE);
    glEnable(GL_BLEND);
    glBlendFunc(sourceFactor, GL_ONE_MINUS_SRC_ALPHA);
    ColorMasks masks = SaveColorMasks();
    glColorMaski(0, GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE);
    glColorMaski(kTranslucentDepthBuffer, GL_TRUE, writesShown ? GL_TRUE : GL_FALSE, GL_FALSE, GL_FALSE);
    return masks;
}

// Whether all of a run's triangles lie to one side of the view: past one of the clip volume's sides, or behind the eye
// (w <= 0, which holds whatever the depth range). Corners lie stride floats apart.
bool PostFxOutOfView(const PostFxFrame& frame, const float* firstWorld, size_t stride, size_t vertCount) {
    constexpr int kPlanes = 5;
    bool allOutside[kPlanes] = { true, true, true, true, true };
    for (size_t v = 0; v < vertCount; v++) {
        const float* p = firstWorld + v * stride;
        float pos[4] = { p[0], p[1], p[2], 1.0f };
        float clip[4] = {};
        for (int j = 0; j < 4; j++) {
            for (int i = 0; i < 4; i++) {
                clip[j] += pos[i] * frame.viewProj[i][j];
            }
        }
        const bool outside[kPlanes] = { clip[0]<-clip[3], clip[0]> clip[3], clip[1]<-clip[3], clip[1]> clip[3],
                                        clip[3] <= 0.0f };
        for (int i = 0; i < kPlanes; i++) {
            allOutside[i] = allOutside[i] && outside[i];
        }
    }
    return std::any_of(allOutside, allOutside + kPlanes, [](bool b) { return b; });
}

// The waves and the falls run on clocks of their own, which Wave Speed and Fall Speed wind, so changing those changes
// their pace without a jump
void PostFxOGL::AdvanceWaves(const PostFxFrame& frame) {
    float step = mWavesMovedAt < 0.0f ? 0.0f : std::clamp(mTime - mWavesMovedAt, 0.0f, kMaxWaveStep);
    mWavesMovedAt = mTime;
    mWaveClock += step * std::max(frame.params->settings.waveSpeed, 0.0f);
    mLavaClock += step * std::max(frame.params->settings.lavaSpeed, 0.0f);
    mFlameClock += step * std::max(frame.params->settings.flameSpeed, 0.0f);
    mFallClock += step * std::max(frame.params->settings.fallSpeed, 0.0f);
}

PostFxWaves PostFxWavesFor(float waveHeight, float waveScale) {
    return { std::max(waveHeight, 0.0f) * waveScale * waveScale / kWaveSpan, kTwoPi / (kLongestWave * waveScale) };
}

bool PostFxOGL::EnsureWaterBuffers() {
    if (mWaterVao != 0) {
        return true;
    }
    glGenSamplers(1, &mWaterSampler);
    glSamplerParameteri(mWaterSampler, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glSamplerParameteri(mWaterSampler, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glSamplerParameteri(mWaterSampler, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glSamplerParameteri(mWaterSampler, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glGenVertexArrays(1, &mWaterVao);
    glGenBuffers(1, &mWaterVbo);
    glBindVertexArray(mWaterVao);
    glBindBuffer(GL_ARRAY_BUFFER, mWaterVbo);
    // aPos, aUv, aUv1, aShade and aLod
    const std::pair<int, size_t> attributes[] = {
        { 3, offsetof(PostFxWaterVertex, world) },   { 2, offsetof(PostFxWaterVertex, uv[0]) },
        { 2, offsetof(PostFxWaterVertex, uv[1]) },   { 4, offsetof(PostFxWaterVertex, shade) },
        { 1, offsetof(PostFxWaterVertex, lodFrac) },
    };
    for (int i = 0; i < 5; i++) {
        glEnableVertexAttribArray(i);
        glVertexAttribPointer(i, attributes[i].first, GL_FLOAT, GL_FALSE, sizeof(PostFxWaterVertex),
                              (void*)attributes[i].second);
    }
    return true;
}

// What the game drew so far, and its depth, which the surface shows through it and reflects. The depth is the game's
// own as it was about to draw its water, not the opaque stage's: some scenes draw their shores with the translucent
// world, before the water.
bool PostFxOGL::CopyWaterBehind(const FramebufferOGL& target) {
    EnsureTarget(mWaterBehind, (int)target.width, (int)target.height, { target.color_format }, true);
    if (!mWaterBehind.complete) {
        return false;
    }
    CaptureScene(target, mWaterBehind, true, true);
    return true;
}

void PostFxOGL::UploadWaterRun(const PostFxWaterRun& run) {
    glBindVertexArray(mWaterVao);
    glBindBuffer(GL_ARRAY_BUFFER, mWaterVbo);
    glBufferData(GL_ARRAY_BUFFER, run.vertCount * sizeof(PostFxWaterVertex), run.verts, GL_STREAM_DRAW);
}

void PostFxOGL::SetWaterSurfaceUniforms(Program& p, const PostFxFrame& frame) {
    const PostFxParams& params = *frame.params;
    const PostFxSettings& s = params.settings;
    SetViewUniforms(p, frame);
    SetShadowUniforms(p, frame);
    SetPointLightUniforms(p, frame);
    SetPointShadowUniforms(p);
    BindTexture(kUnitScene, mWaterBehind.Color().id);
    BindTexture(kUnitOpaqueDepth, mWaterBehind.depth.id);
    BindTexture(kUnitKept, mCausticsHanded ? mLit.colors[1].id : 0);
    glUniform1f(p.Loc("uRain"), params.rain);
    SetWaterUniforms(p, frame);
    glUniform1f(p.Loc("uGameTexture"), s.waterGameTexture);
    glUniform1f(p.Loc("uReflectivity"), s.waterReflectivity);
    glUniform1f(p.Loc("uMaxOpacity"), s.waterMaxOpacity);
    glUniform1f(p.Loc("uFogOn"), frame.fogMul != 0.0f ? 1.0f : 0.0f);
    glUniform1f(p.Loc("uWindowIor"), WindowIor(s.underwaterWindow));
}

void PostFxOGL::DrawWaterBatch(Program& p, const PostFxParams& params, const PostFxWaterBatch& batch) {
    const PostFxSettings& s = params.settings;
    const PostFxWaterMaterial& m = batch.material;
    WaterCombiner wc = DecodeWaterCombiner(m.combineMode, m.twoCycle);
    glUniform4iv(p.Loc("uCombColor"), 2, &wc.color[0][0]);
    glUniform4iv(p.Loc("uCombAlpha"), 2, &wc.alpha[0][0]);
    glUniform1i(p.Loc("uTwoCycle"), m.twoCycle ? 1 : 0);
    glUniform4fv(p.Loc("uPrim"), 1, m.prim);
    glUniform4fv(p.Loc("uEnv"), 1, m.env);
    glUniform1f(p.Loc("uPrimLod"), m.primLodFrac);
    glUniform1f(p.Loc("uRapids"), m.rapids ? 1.0f : 0.0f);
    glUniform1f(p.Loc("uWhiteWater"), PostFxFallChurn(params, m.rapids));
    glUniform1f(p.Loc("uFallStrength"), s.fallStrength);
    PostFxWaves waves = PostFxWavesFor(s.waveHeight, m.waveScale);
    std::array<float, kWaveOctaves* 4> octaves = WaveOctavesFor(waves.k);
    glUniform4fv(p.Loc("uWaveOctaves"), kWaveOctaves, octaves.data());
    glUniform1f(p.Loc("uWaveAmp"), waves.amp);
    glUniform1f(p.Loc("uWaveK"), waves.k);
    glUniform1f(p.Loc("uShortestWave"), ShortestWave(s.waveDetail) * m.waveScale);
    glUniform1f(p.Loc("uCrest"), waves.amp * kWaveCrest);
    BindTexture(kUnitWaterTex0, m.textures[0]);
    BindTexture(kUnitWaterTex1, m.textures[1] != 0 ? m.textures[1] : m.textures[0]);
    glDrawArrays(GL_TRIANGLES, (GLint)batch.firstVert, (GLsizei)batch.vertCount);
}

// Compiles the programs and makes the buffers the first time, putting back the game's GL state they bind over
bool PostFxOGL::CanDrawPostFxWater() {
    if (!mWaterProgram.compiled || !mWaterBelowProgram.compiled || mWaterVao == 0) {
        SavedState saved = SaveState();
        Ready(mWaterProgram);
        Ready(mWaterBelowProgram);
        EnsureWaterBuffers();
        RestoreState(saved);
    }
    return mWaterProgram.id != 0 && mWaterVao != 0;
}

// The run's triangles on one side of the eye, with the program that draws that side
void PostFxOGL::DrawWaterSide(Program& p, const PostFxFrame& frame, const PostFxWaterRun& run, bool aboveEye) {
    SetWaterSurfaceUniforms(p, frame);
    for (size_t i = 0; i < run.batchCount; i++) {
        if (run.batches[i].aboveEye == aboveEye) {
            DrawWaterBatch(p, *frame.params, run.batches[i]);
        }
    }
}

// Drawn depth tested into the game framebuffer, where the game would have drawn its water, writing its depth so what
// the game draws over the water afterwards sorts against it
void PostFxOGL::DrawPostFxWater(int fbId, const PostFxFrame& frame, const PostFxWaterRun& run) {
    FramebufferOGL* target = Framebuffer(fbId);
    if (target == nullptr || frame.params == nullptr || run.vertCount == 0 ||
        PostFxOutOfView(frame, run.verts->world, sizeof(PostFxWaterVertex) / sizeof(float), run.vertCount)) {
        return;
    }
    SavedState saved = SaveState();
    mDevTools->BeginPass(PostFxDevTools::kWaterPass);
    const bool rapids = HasRapids(run);
    const FallImpacts impacts = ChurningImpacts(frame, run, rapids);
    Program& p = (impacts.count > 0 || rapids) && Ready(mWaterChurnProgram) ? mWaterChurnProgram : mWaterProgram;
    if (Ready(p) && EnsureWaterBuffers() && CopyWaterBehind(*target)) {
        UploadWaterRun(run);
        SetPassState();
        glBindFramebuffer(GL_FRAMEBUFFER, target->fbo);
        glViewport(frame.viewport[0], frame.viewport[1], frame.viewport[2], frame.viewport[3]);
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LEQUAL);
        glDepthMask(GL_TRUE);
        // Only the color: the translucent world's view depth, where it is attached, keeps the game's own
        ColorMasks masks = SaveColorMasks();
        glColorMaski(0, GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glColorMaski(kTranslucentDepthBuffer, GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
        glBindVertexArray(mWaterVao);
        glBindSampler(kUnitWaterTex0, mWaterSampler);
        glBindSampler(kUnitWaterTex1, mWaterSampler);
        if (AnyOnSide(run, false)) {
            glUseProgram(p.id);
            SetImpactUniforms(p, impacts);
            BindTexture(kUnitRunningWater, mRunningWater);
            DrawWaterSide(p, frame, run, false);
        }
        if (AnyOnSide(run, true) && Ready(mWaterBelowProgram)) {
            DrawWaterSide(mWaterBelowProgram, frame, run, true);
        }
        glBindSampler(kUnitWaterTex0, 0);
        glBindSampler(kUnitWaterTex1, 0);
        RestoreColorMasks(masks);
    }
    mDevTools->EndPass(PostFxDevTools::kWaterPass);
    RestoreState(saved);
    // Turning blending off turned it off for the translucent world's view depth too, which the game's cached blend
    // state won't turn back on
    KeepTranslucentDepthBlend();
}

// Specks drifting in the water around the eye, added to dest: kSpeckGrid^3 soft dots, of which the vertex shader keeps
// those in the water near the eye
void PostFxOGL::DrawSpecks(const PostFxFrame& frame, float amount, const Target& dest) {
    float surfaceY;
    if (!EyeWaterY(frame, surfaceY)) {
        return;
    }
    Program& p = mSpecksProgram;
    BindTexture(kUnitFrontDepth, FrontDepth());
    SetViewUniforms(p, frame);
    SetWaterUniforms(p, frame);
    float light[3];
    SpeckLight(*frame.params, light);
    glUniform1f(p.Loc("uSpecks"), amount);
    glUniform1f(p.Loc("uSurfaceY"), surfaceY);
    glUniform2f(p.Loc("uViewportSize"), (float)frame.viewport[2], (float)frame.viewport[3]);
    glUniform3fv(p.Loc("uSpeckLight"), 1, light);
    BindFullscreen(dest.fbo, mWidth, mHeight);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);
    glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, kSpeckGrid * kSpeckGrid * kSpeckGrid);
    glDisable(GL_BLEND);
}

} // namespace Fast

#endif
