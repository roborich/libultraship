#ifdef ENABLE_OPENGL

#include "fast/backends/gfx_opengl_postfx.h"
#include "gfx_opengl_postfx_internal.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numeric>
#include <vector>

namespace Fast {

namespace {

constexpr int kCloudTexSize = 512;
constexpr float kCloudAnisotropy = 8.0f;
// World units one repeat of the cloud shapes covers at the default cloud size
constexpr float kCloudTileSize = 12000.0f;
// How much faster the billows drift than the shapes, so the clouds change as they go
constexpr float kBillowDrift = 1.6f;
// Longest step the clouds take at once, so a hitch or a pause doesn't throw them across the sky
constexpr float kMaxCloudStep = 0.1f;
// The Sky Dome's rings, far to near: the elevation of each one's base line, in radians. A ring's clouds stand as far
// off as clouds at the cloud height would show at that elevation, which sets how fast they cross the sky as the wind
// carries them and the eye moves, and where they cast their shadows.
constexpr float kCloudRingElevation[] = { 0.052f, 0.175f, 0.349f };
// Least height of the clouds over the eye that the rings' distances follow from
constexpr float kMinCloudHeight = 500.0f;
// How far, in ring distances, the clouds of a ring move through one cycle of its two copies
constexpr float kCloudRingCycle = 0.35f;
// Share of its cycle a copy shows for, and of that, how long it takes to fade in or out
constexpr float kCloudCopyLife = 0.7f;
constexpr float kCloudCopyFade = 0.2f;
// Eye moves longer than this between frames are cuts, which the clouds don't follow
constexpr float kMaxEyeStep = 1000.0f;
constexpr float kGoldenRatio = 0.618034f;
// Lightning lights the clouds brighter than it lights the ground below them
constexpr float kCloudFlash = 1.4f;
constexpr float kLightningCloudColor[3] = { 0.8f, 0.87f, 1.0f };
// Tilt of the pole the stars turn around, from straight up
constexpr float kStarPoleTilt = 0.85f;

constexpr float kPi = 3.14159265f;

uint32_t Hash(uint32_t x, uint32_t y, uint32_t seed) {
    uint32_t h = x * 0x27d4eb2du + y * 0x165667b1u + seed * 0x9e3779b9u;
    h ^= h >> 15;
    h *= 0x85ebca6bu;
    h ^= h >> 13;
    h *= 0xc2b2ae35u;
    return h ^ (h >> 16);
}

uint32_t Wrap(int cell, int period) {
    return (uint32_t)(((cell % period) + period) % period);
}

float Fade(float t) {
    return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f);
}

// Gradient noise repeating every `period` lattice cells, about -0.7 to 0.7
float PeriodicNoise(float x, float y, int period, uint32_t seed) {
    int x0 = (int)std::floor(x), y0 = (int)std::floor(y);
    float fx = x - x0, fy = y - y0;
    auto corner = [&](int cx, int cy, float dx, float dy) {
        uint32_t h = Hash(Wrap(cx, period), Wrap(cy, period), seed);
        float angle = (h & 0xFFFF) / 65536.0f * 2.0f * kPi;
        return std::cos(angle) * dx + std::sin(angle) * dy;
    };
    float a = corner(x0, y0, fx, fy), b = corner(x0 + 1, y0, fx - 1.0f, fy);
    float c = corner(x0, y0 + 1, fx, fy - 1.0f), d = corner(x0 + 1, y0 + 1, fx - 1.0f, fy - 1.0f);
    float u = Fade(fx), v = Fade(fy);
    return (a + (b - a) * u) + ((c + (d - c) * u) - (a + (b - a) * u)) * v;
}

// Rounded bumps repeating every `period` cells: 1 at a random point in each cell, falling off with the distance to the
// nearest one
float PeriodicPuffs(float x, float y, int period, uint32_t seed) {
    int x0 = (int)std::floor(x), y0 = (int)std::floor(y);
    float nearest = 9.0f;
    for (int oy = -1; oy <= 1; oy++) {
        for (int ox = -1; ox <= 1; ox++) {
            int cx = x0 + ox, cy = y0 + oy;
            uint32_t h = Hash(Wrap(cx, period), Wrap(cy, period), seed);
            float dx = x - (cx + (h & 0xFFFF) / 65536.0f), dy = y - (cy + (h >> 16) / 65536.0f);
            nearest = std::min(nearest, dx * dx + dy * dy);
        }
    }
    return 1.0f - std::sqrt(nearest);
}

enum class NoiseKind { Smooth, Puffs };

// Octaves of noise over the texture, the first repeating `period` times across it
float Fbm(int px, int py, int period, int octaves, NoiseKind kind, uint32_t seed) {
    float sum = 0.0f, amplitude = 1.0f;
    for (int o = 0; o < octaves; o++) {
        float x = px * (float)period / kCloudTexSize, y = py * (float)period / kCloudTexSize;
        sum += amplitude * (kind == NoiseKind::Puffs ? PeriodicPuffs(x, y, period, seed + o)
                                                     : PeriodicNoise(x, y, period, seed + o));
        amplitude *= 0.5f;
        period *= 2;
    }
    return sum;
}

// Replaces values with their rank, so they spread evenly over 0 to 1
std::vector<uint8_t> Equalize(const std::vector<float>& values) {
    std::vector<uint32_t> order(values.size());
    std::iota(order.begin(), order.end(), 0u);
    std::sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) { return values[a] < values[b]; });
    std::vector<uint8_t> ranked(values.size());
    for (size_t i = 0; i < order.size(); i++) {
        ranked[order[i]] = (uint8_t)(i * 256 / order.size());
    }
    return ranked;
}

// A rotation of `angle` around a unit axis, column-major for glUniformMatrix3fv
void AxisRotation(const float axis[3], float angle, float m[9]) {
    float c = std::cos(angle), s = std::sin(angle), k = 1.0f - c;
    float x = axis[0], y = axis[1], z = axis[2];
    const float rows[3][3] = { { c + x * x * k, x * y * k - z * s, x * z * k + y * s },
                               { y * x * k + z * s, c + y * y * k, y * z * k - x * s },
                               { z * x * k - y * s, z * y * k + x * s, c + z * z * k } };
    for (int col = 0; col < 3; col++) {
        for (int row = 0; row < 3; row++) {
            m[col * 3 + row] = rows[row][col];
        }
    }
}

float CloudTileSize(const PostFxSettings& s) {
    return kCloudTileSize * std::max(s.cloudSize, 0.05f);
}

float CloudRingDistance(const PostFxFrame& frame, int ring) {
    float height = std::max(frame.params->sky.cloudBaseY - frame.eye[1], kMinCloudHeight);
    return height / std::tan(kCloudRingElevation[ring]);
}

float SmoothStep(float edge0, float edge1, float x) {
    float t = std::clamp((x - edge0) / (edge1 - edge0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// Share of a ring's clouds a copy shows, `age` through its own cycle. The two copies, half a cycle apart, always sum
// to 1.
float CloudCopyShare(float age) {
    return SmoothStep(0.0f, kCloudCopyFade, age) *
           (1.0f - SmoothStep(kCloudCopyLife - kCloudCopyFade, kCloudCopyLife, age));
}

} // namespace

// r = the clouds' shapes, g = the cauliflower billows they're built of, both repeating across the texture
void PostFxOGL::CreateCloudTexture() {
    std::vector<float> shapes(kCloudTexSize * kCloudTexSize), billows(shapes.size());
    for (int y = 0; y < kCloudTexSize; y++) {
        for (int x = 0; x < kCloudTexSize; x++) {
            shapes[y * kCloudTexSize + x] = Fbm(x, y, 4, 5, NoiseKind::Smooth, 11);
            billows[y * kCloudTexSize + x] = Fbm(x, y, 8, 3, NoiseKind::Puffs, 37);
        }
    }
    std::vector<uint8_t> r = Equalize(shapes), g = Equalize(billows);
    std::vector<uint8_t> texels(shapes.size() * 2);
    for (size_t i = 0; i < shapes.size(); i++) {
        texels[i * 2] = r[i];
        texels[i * 2 + 1] = g[i];
    }
    glGenTextures(1, &mCloudTex.id);
    glBindTexture(GL_TEXTURE_2D, mCloudTex.id);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RG8, kCloudTexSize, kCloudTexSize, 0, GL_RG, GL_UNSIGNED_BYTE, texels.data());
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glGenerateMipmap(GL_TEXTURE_2D);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    // Near the horizon the layer is seen almost edge on
    PostFxSetAnisotropy(kCloudAnisotropy);
    mCloudTex.width = mCloudTex.height = kCloudTexSize;
}

// The clouds drift on the renderer's clock, so they move smoothly between game ticks
void PostFxOGL::AdvanceClouds(const PostFxFrame& frame) {
    float step = mCloudMovedAt < 0.0f ? 0.0f : std::clamp(mTime - mCloudMovedAt, 0.0f, kMaxCloudStep);
    mCloudMovedAt = mTime;
    const PostFxSky& sky = frame.params->sky;
    float tile = CloudTileSize(frame.params->settings);
    float moved[2];
    for (int i = 0; i < 2; i++) {
        moved[i] = sky.cloudWind[i] * step;
        // Kept within a few repeats, where floats stay precise
        mCloudOffset[i] = std::fmod(mCloudOffset[i] - moved[i], tile * 4.0f);
        mCloudDetailOffset[i] = std::fmod(mCloudDetailOffset[i] - moved[i] * kBillowDrift, tile * 4.0f);
    }
    DriftCloudRings(frame, moved);
}

// The rings' clouds move with the wind and against the eye, so nearer rings cross the sky faster. Each copy starts
// over somewhere else along the shapes when its turn comes round again.
void PostFxOGL::DriftCloudRings(const PostFxFrame& frame, const float windMoved[2]) {
    float moved[2] = { windMoved[0], windMoved[1] };
    float eyeStep[2] = { frame.eye[0] - mCloudEye[0], frame.eye[2] - mCloudEye[2] };
    if (std::hypot(eyeStep[0], eyeStep[1]) < kMaxEyeStep) {
        moved[0] -= eyeStep[0];
        moved[1] -= eyeStep[1];
    }
    std::copy(frame.eye, frame.eye + 3, mCloudEye);
    float length = std::hypot(moved[0], moved[1]);
    for (int i = 0; i < kCloudRings; i++) {
        CloudRingDrift& ring = mCloudRings[i];
        // Never far enough at once to skip a copy's fade
        float age = ring.age + std::min(length / (kCloudRingCycle * CloudRingDistance(frame, i)), 0.1f);
        for (int k = 0; k < 2; k++) {
            if (std::floor(age + k * 0.5f) > std::floor(ring.age + k * 0.5f)) {
                ring.carried[k][0] = ring.carried[k][1] = 0.0f;
                ring.start[k] = std::fmod(ring.start[k] + kGoldenRatio, 1.0f);
            }
            ring.carried[k][0] += moved[0];
            ring.carried[k][1] += moved[1];
        }
        ring.age = std::fmod(age, 1.0f);
    }
}

void PostFxOGL::SetCloudUniforms(Program& p, const PostFxFrame& frame) {
    const PostFxParams& params = *frame.params;
    const PostFxSettings& s = params.settings;
    bool clouds = PostFxWantsClouds(params);
    glUniform1f(p.Loc("uCloudCover"), clouds ? std::min(params.sky.cloudCover, 1.0f) : 0.0f);
    if (!clouds) {
        return;
    }
    glUniform1f(p.Loc("uCloudBaseY"), params.sky.cloudBaseY);
    glUniform1f(p.Loc("uCloudTileSize"), CloudTileSize(s));
    glUniform2fv(p.Loc("uCloudOffset"), 1, mCloudOffset);
    glUniform2fv(p.Loc("uCloudDetailOffset"), 1, mCloudDetailOffset);
    glUniform1f(p.Loc("uCloudShadowStrength"), params.hasSun ? s.cloudShadowStrength : 0.0f);
    glUniform3fv(p.Loc("uCloudLitColor"), 1, params.sky.cloudLitColor);
    glUniform3fv(p.Loc("uCloudShadeColor"), 1, params.sky.cloudShadeColor);
    BindTexture(kUnitCloud, mCloudTex.id);
    SetCloudRingUniforms(p, frame);
}

// Each ring's elevation and distance, and its copies: how far each has carried its clouds, where along the shapes it
// started, and its share
void PostFxOGL::SetCloudRingUniforms(Program& p, const PostFxFrame& frame) {
    const PostFxSettings& s = frame.params->settings;
    bool dome = s.cloudStyle == POSTFX_CLOUDS_DOME;
    glUniform1i(p.Loc("uCloudDome"), dome);
    if (!dome) {
        return;
    }
    glUniform1f(p.Loc("uCloudTallness"), std::max(s.cloudTallness, 0.1f));
    float place[kCloudRings * 2], copies[kCloudRings * 2 * 4];
    for (int i = 0; i < kCloudRings; i++) {
        const CloudRingDrift& ring = mCloudRings[i];
        place[i * 2] = kCloudRingElevation[i];
        place[i * 2 + 1] = CloudRingDistance(frame, i);
        for (int k = 0; k < 2; k++) {
            float* copy = copies + (i * 2 + k) * 4;
            copy[0] = ring.carried[k][0];
            copy[1] = ring.carried[k][1];
            copy[2] = ring.start[k];
            copy[3] = CloudCopyShare(std::fmod(ring.age + k * 0.5f, 1.0f));
        }
    }
    glUniform2fv(p.Loc("uCloudRing"), kCloudRings, place);
    glUniform4fv(p.Loc("uCloudRingCopy"), kCloudRings * 2, copies);
}

void PostFxOGL::SetBeamUniforms(Program& p, const PostFxFrame& frame) {
    float origin[POSTFX_MAX_BEAMS * 3], dir[POSTFX_MAX_BEAMS * 3], color[POSTFX_MAX_BEAMS * 3];
    float shape[POSTFX_MAX_BEAMS * 3];
    float strength = frame.params->settings.beamStrength;
    for (int i = 0; i < frame.numBeams; i++) {
        const PostFxBeam& beam = frame.beams[i];
        for (int j = 0; j < 3; j++) {
            origin[i * 3 + j] = beam.origin[j];
            dir[i * 3 + j] = beam.dir[j];
            color[i * 3 + j] = beam.color[j] * strength;
        }
        shape[i * 3] = std::max(beam.length, 1.0f);
        shape[i * 3 + 1] = std::max(beam.radius[0], 1.0f);
        shape[i * 3 + 2] = std::max(beam.radius[1], 1.0f);
    }
    glUniform1i(p.Loc("uBeamCount"), frame.numBeams);
    glUniform3fv(p.Loc("uBeamOrigin"), frame.numBeams, origin);
    glUniform3fv(p.Loc("uBeamDir"), frame.numBeams, dir);
    glUniform3fv(p.Loc("uBeamColor"), frame.numBeams, color);
    glUniform3fv(p.Loc("uBeamShape"), frame.numBeams, shape);
}

// The star sphere turns once a day around a pole tilted toward +z. An upside-down sky also turns it over.
void PostFxOGL::SetStarUniforms(Program& p, const PostFxFrame& frame) {
    const PostFxParams& params = *frame.params;
    const PostFxSky& sky = params.sky;
    const PostFxSettings& s = params.settings;
    bool stars = PostFxWantsStars(params);
    glUniform1f(p.Loc("uStarAmount"), stars ? sky.starAmount * s.starBrightness : 0.0f);
    if (!stars) {
        return;
    }
    const float pole[3] = { 0.0f, std::cos(kStarPoleTilt), std::sin(kStarPoleTilt) };
    float rotation[9];
    AxisRotation(pole, -sky.starTurn, rotation);
    if (sky.upsideDown) {
        // Flips the world's y before the turn
        for (int col = 0; col < 3; col++) {
            rotation[3 + col] = -rotation[3 + col];
        }
    }
    glUniformMatrix3fv(p.Loc("uStarRotation"), 1, GL_FALSE, rotation);
    glUniform1f(p.Loc("uSkyUp"), sky.upsideDown ? -1.0f : 1.0f);
    glUniform1f(p.Loc("uStarDensity"), sky.starDensity);
    glUniform1f(p.Loc("uStarTwinkle"), s.starTwinkle);
    int count = std::clamp(sky.numStars, 0, POSTFX_MAX_SKY_STARS);
    float dirs[POSTFX_MAX_SKY_STARS * 3], colors[POSTFX_MAX_SKY_STARS * 3];
    for (int i = 0; i < count; i++) {
        std::copy(sky.stars[i].dir, sky.stars[i].dir + 3, dirs + i * 3);
        std::copy(sky.stars[i].color, sky.stars[i].color + 3, colors + i * 3);
    }
    glUniform1i(p.Loc("uNumStars"), count);
    if (count > 0) {
        glUniform3fv(p.Loc("uStarDir"), count, dirs);
        glUniform3fv(p.Loc("uStarColor"), count, colors);
    }
}

// Clouds and stars, blended over the opaque world before anything translucent draws in front of them
void PostFxOGL::RunSkyPass(const FramebufferOGL& target, const PostFxFrame& frame) {
    if (!Ready(mSkyProgram)) {
        return;
    }
    const PostFxParams& params = *frame.params;
    Program& p = mSkyProgram;
    BindTexture(kUnitDepth, mOpaqueScene.depth.id);
    SetViewUniforms(p, frame);
    SetCloudUniforms(p, frame);
    SetStarUniforms(p, frame);
    float flash =
        params.settings.lightning ? params.lightningFlash * params.settings.lightningStrength * kCloudFlash : 0.0f;
    glUniform3f(p.Loc("uCloudFlash"), kLightningCloudColor[0] * flash, kLightningCloudColor[1] * flash,
                kLightningCloudColor[2] * flash);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    DrawFullscreen(target.fbo, (int)target.width, (int)target.height);
    glDisable(GL_BLEND);
}

} // namespace Fast
#endif
